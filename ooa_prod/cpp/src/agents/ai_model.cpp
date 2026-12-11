// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 11/27/2026
// Date Last Modified: 11/27/2026
// Copyright (c) 2001-2026 DataReel Software Development
// ----------------------------------------------------------- //
/*
This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version, with the additional terms in the
NOTICE file.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <https://www.gnu.org/licenses/>.

NOT FINANCIAL ADVICE: for data analysis only; see NOTICE.
*/
// SPDX-License-Identifier: GPL-3.0-or-later
// ----------------------------------------------------------- //
// The AI traders' model backends (see ai_model.h).
// ----------------------------------------------------------- //
#include "gxdlcode.h"

#include "ai_model.h"
#include "key_source.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "gxshttpc.h"
#include "rules_model.h"

namespace ooa {

using J = nlohmann::json;

namespace {

std::string read_file(const std::string &path) {
  std::ifstream in(path);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// The first {...} JSON object in a reply (a ``` fence or prose around it is dropped)
std::string json_in(const std::string &text) {
  std::size_t a = text.find('{'), b = text.rfind('}');
  if(a == std::string::npos || b == std::string::npos || b < a) return "";
  return text.substr(a, b - a + 1);
}

struct Child {
  bool timed_out = false;
  int rc = -1;
  std::string out, err;
};

// Run argv (no shell) in `cwd` with extra environment variables; capture stdout and stderr; kill the process group
// at the time limit
Child run_child(const std::vector<std::string> &argv, const std::string &cwd, const std::vector<std::pair<std::string, std::string>> &env,
                int timeout_sec) {
  Child r;
  if(argv.empty()) return r;
  // Everything the child needs is built before fork(): the host is multi-threaded, so the child may only call
  // async-signal-safe functions until it execs (no allocation, no setenv)
  std::vector<std::string> env_strings;
  for(char **e = environ; e && *e; e++) {
    std::string kv = *e;
    std::string name = kv.substr(0, kv.find('='));
    bool replaced = false;
    for(const auto &o : env) replaced = replaced || o.first == name;
    if(!replaced) env_strings.push_back(kv);
  }
  for(const auto &o : env) env_strings.push_back(o.first + "=" + o.second);
  std::vector<char *> envp, args;
  for(std::string &e : env_strings) envp.push_back(&e[0]);
  envp.push_back(nullptr);
  for(const std::string &a : argv) args.push_back(const_cast<char *>(a.c_str()));
  args.push_back(nullptr);
  int out_p[2], err_p[2];
  if(pipe2(out_p, O_CLOEXEC) != 0) return r;
  if(pipe2(err_p, O_CLOEXEC) != 0) {
    close(out_p[0]);
    close(out_p[1]);
    return r;
  }
  pid_t pid = fork();
  if(pid < 0) {
    for(int fd : {out_p[0], out_p[1], err_p[0], err_p[1]}) close(fd);
    return r;
  }
  if(pid == 0) {
    setpgid(0, 0);
    int devnull = open("/dev/null", O_RDONLY);
    if(devnull >= 0) dup2(devnull, 0);
    dup2(out_p[1], 1);
    dup2(err_p[1], 2);
    // No other descriptor of the host reaches the model's process: not the host's lock (a host restarted while a
    // model run is still going must get it), its journals or its sockets
    if(syscall(SYS_close_range, 3U, ~0U, 0U) != 0)
      for(int fd = 3; fd < 1024; fd++) close(fd);
    if(!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
    execvpe(args[0], args.data(), envp.data());
    _exit(127);
  }
  close(out_p[1]);
  close(err_p[1]);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
  pollfd fds[2] = {{out_p[0], POLLIN, 0}, {err_p[0], POLLIN, 0}};
  int open_fds = 2;
  char buf[8192];
  while(open_fds > 0) {
    int ms = (int)std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if(ms <= 0) {
      r.timed_out = true;
      kill(-pid, SIGKILL);
      break;
    }
    if(poll(fds, 2, std::min(ms, 500)) < 0) {
      if(errno == EINTR) continue;   // a signal (the host's SIGHUP rescan): keep reading, or the child's output is lost
      kill(-pid, SIGKILL);
      break;
    }
    for(int i = 0; i < 2; i++) {
      if(fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      ssize_t n = read(fds[i].fd, buf, sizeof(buf));
      if(n < 0 && errno == EINTR) continue;
      if(n <= 0) {
        close(fds[i].fd);
        fds[i].fd = -1;
        open_fds--;
      } else {
        (i == 0 ? r.out : r.err).append(buf, n);
      }
    }
  }
  for(auto &f : fds)
    if(f.fd >= 0) close(f.fd);
  int status = 0;
  while(waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  r.rc = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
  return r;
}

std::string redact(std::string s, const std::string &key) {
  if(key.empty()) return s;
  for(std::size_t p = 0; (p = s.find(key, p)) != std::string::npos; p += 10) s.replace(p, key.size(), "<redacted>");   // past each "<redacted>"
  return s;
}

// ---- refused: a config that names a plain text key file or a live trading key ----

class RefusedModel : public AiModel {
public:
  explicit RefusedModel(const ModelConfig &cfg)
      : why_(cfg.key_file_given ? "refused: \"key_file\" is not allowed (no plain text keys): give the key in key_env, loaded from the encrypted secrets store"
                                : "refused: key_env " + cfg.key_env + " names a live trading key: OOA never accepts one (virtual trading only)") {}
  ModelReply decide(const std::string &, const std::string &, const std::string &, const std::string &) override {
    ModelReply r;
    r.why = why_;
    return r;
  }

private:
  std::string why_;
};

// ---- stub ----

class StubModel : public AiModel {
public:
  explicit StubModel(std::string style) : style_(std::move(style)) {}
  ModelReply decide(const std::string &, const std::string &context_file, const std::string &decision_file, const std::string &) override {
    ModelReply r;
    J ctx = J::parse(read_file(context_file), nullptr, false);
    if(ctx.is_discarded()) {
      r.why = "stub: the context is not JSON";
      return r;
    }
    r.decision = stub_plan(ctx, style_).dump();
    std::ofstream(decision_file) << r.decision;
    r.ok = true;
    r.log = "stub (" + style_ + ")";
    return r;
  }

private:
  std::string style_;
};

// ---- rules ----

class RulesModel : public AiModel {
public:
  RulesModel(std::string style, J params) : style_(std::move(style)), params_(std::move(params)) {}
  ModelReply decide(const std::string &, const std::string &context_file, const std::string &decision_file, const std::string &) override {
    ModelReply r;
    std::ifstream in(context_file);
    std::stringstream ss;
    ss << in.rdbuf();
    J ctx = J::parse(ss.str(), nullptr, false);
    if(!ctx.is_object()) {
      r.why = "rules: the context does not parse";
      return r;
    }
    J plan = rules_plan(ctx, style_, params_);
    r.decision = plan.dump();
    std::ofstream(decision_file) << r.decision;
    r.ok = true;
    r.log = "rules (" + style_ + "): " + plan.value("reason", "");
    return r;
  }

private:
  std::string style_;
  J params_;
};

// ---- claude_code / command ----

class CliModel : public AiModel {
public:
  explicit CliModel(ModelConfig cfg) : cfg_(std::move(cfg)) {}
  ModelReply decide(const std::string &prompt, const std::string &context_file, const std::string &decision_file,
                    const std::string &folder) override {
    ModelReply r;
    std::vector<std::string> argv;
    std::vector<std::pair<std::string, std::string>> env;
    std::string key;
    if(cfg_.backend == "claude_code") {
      std::string msg = prompt + "\n\nThe context file is " + context_file + ". Write your decision as JSON to " + decision_file + " and nothing else.";
      argv = {cfg_.claude, "-p", msg, "--output-format", "json", "--strict-mcp-config", "--allowedTools", "Read(/" + folder + "/**)",
              "Edit(/" + decision_file + ")", "Write(/" + decision_file + ")", "--disallowedTools", "Bash", "WebFetch", "WebSearch", "NotebookEdit"};
      if(!cfg_.model.empty()) {
        argv.push_back("--model");
        argv.push_back(cfg_.model);
      }
      if(cfg_.auth == "api_key") {
        std::string why;
        key = load_key("ANTHROPIC_API_KEY", &why);
        if(key.empty()) {
          r.why = "claude_code with auth api_key: " + why;
          return r;
        }
        env.emplace_back("ANTHROPIC_API_KEY", key);
      }
    } else {
      std::string prompt_file = folder + "/prompt.md";
      std::ofstream(prompt_file) << prompt;
      for(std::string a : cfg_.command) {
        auto sub = [&](const std::string &k, const std::string &v) {
          for(std::size_t p = 0; (p = a.find(k, p)) != std::string::npos; p += v.size()) a.replace(p, k.size(), v);
        };
        sub("{prompt_file}", prompt_file);
        sub("{context_file}", context_file);
        sub("{decision_file}", decision_file);
        sub("{folder}", folder);
        sub("{model}", cfg_.model);
        const char *repo = std::getenv("OOA_REPO");   // automate/ooa_cores.sh exports it: the ooa_prod checkout
        sub("{repo}", repo && *repo ? repo : ".");
        argv.push_back(a);
      }
      if(argv.empty()) {
        r.why = "command backend: no command in the trader's model config";
        return r;
      }
      if(!cfg_.key_env.empty()) {
        std::string why;
        key = load_key(cfg_.key_env, &why);
        if(key.empty()) {
          r.why = "command backend: " + why;
          return r;
        }
        env.emplace_back(cfg_.key_env, key);
      }
    }
    std::remove(decision_file.c_str());
    Child c = run_child(argv, folder, env, cfg_.timeout_sec);
    r.log = redact("rc " + std::to_string(c.rc) + (c.timed_out ? " (timed out)" : "") + "\nstdout: " + c.out.substr(0, 4000) + "\nstderr: " + c.err.substr(0, 2000), key);
    J out = J::parse(json_in(c.out), nullptr, false);
    if(out.is_object() && out.contains("total_cost_usd") && out["total_cost_usd"].is_number()) r.cost_usd = out["total_cost_usd"].get<double>();
    if(c.timed_out) {
      r.why = "timed out after " + std::to_string(cfg_.timeout_sec) + " s";
      return r;
    }
    std::string text = read_file(decision_file);
    if(text.empty()) {
      r.why = "no decision file written (rc " + std::to_string(c.rc) + ")";
      return r;
    }
    r.decision = json_in(text);
    r.ok = !r.decision.empty();
    if(!r.ok) r.why = "the decision file holds no JSON object";
    return r;
  }

private:
  ModelConfig cfg_;
};

// ---- api ----

class ApiModel : public AiModel {
public:
  explicit ApiModel(ModelConfig cfg) : cfg_(std::move(cfg)) {}
  ModelReply decide(const std::string &prompt, const std::string &context_file, const std::string &decision_file, const std::string &) override {
    ModelReply r;
    std::string why;
    std::string env_name = cfg_.key_env.empty() ? "ANTHROPIC_API_KEY" : cfg_.key_env;
    std::string key = load_key(env_name, &why);
    if(key.empty()) {
      r.why = "api backend: " + why;
      return r;
    }
    if(cfg_.model.empty()) {
      r.why = "api backend: no model in the trader's config";
      return r;
    }
    J req = {{"model", cfg_.model}, {"max_tokens", cfg_.max_tokens}, {"system", prompt},
             {"messages", J::array({J{{"role", "user"}, {"content", read_file(context_file)}}})}};
    const char *base = std::getenv("ANTHROPIC_BASE_URL");
    std::string url = std::string(base && *base ? base : "https://api.anthropic.com") + "/v1/messages";
    gxsHTTPClient client;
    client.SetTimeout(cfg_.timeout_sec);
    for(const char *ca : {"/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/certs/ca-certificates.crt"})
      if(FILE *f = std::fopen(ca, "r")) {
        std::fclose(f);
        client.SetCAFile(ca);
        break;
      }
    client.AddHeader("x-api-key", key);
    client.AddHeader("anthropic-version", "2023-06-01");
    gxsHTTPMessage resp;
    if(client.Post(url, req.dump(), "application/json", resp) != 0) {
      r.why = redact("api backend: " + client.Error(), key);
      return r;
    }
    J doc = J::parse(resp.body, nullptr, false);
    r.log = "HTTP " + std::to_string(resp.status);
    if(resp.status != 200 || !doc.is_object()) {
      r.why = redact("api backend: HTTP " + std::to_string(resp.status) + " " + resp.body.substr(0, 300), key);
      return r;
    }
    std::string text;
    if(doc.contains("content") && doc["content"].is_array())
      for(const J &c : doc["content"])
        if(c.value("type", "") == "text") text += c.value("text", "");
    if(doc.contains("usage")) {
      double in = doc["usage"].value("input_tokens", 0.0), out = doc["usage"].value("output_tokens", 0.0);
      r.cost_usd = (in * cfg_.price_in + out * cfg_.price_out) / 1e6;
    }
    r.decision = json_in(text);
    std::ofstream(decision_file) << r.decision;
    r.ok = !r.decision.empty();
    if(!r.ok) r.why = "api backend: the reply holds no JSON object";
    return r;
  }

private:
  ModelConfig cfg_;
};

}  // namespace

ModelConfig model_config_from_json(const J &j) {
  ModelConfig c;
  if(!j.is_object()) return c;
  c.backend = j.value("backend", c.backend);
  c.model = j.value("model", c.model);
  c.style = j.value("style", c.style);
  if(j.contains("params") && j["params"].is_object()) c.params = j["params"];
  if(j.contains("command") && j["command"].is_array())
    for(const J &a : j["command"])
      if(a.is_string()) c.command.push_back(a.get<std::string>());
  c.auth = j.value("auth", c.auth);
  c.key_env = j.value("key_env", c.key_env);
  c.key_file_given = j.contains("key_file");   // refused by make_model: keys come only from the environment
  c.claude = j.value("claude", c.claude);
  c.timeout_sec = j.value("timeout_sec", c.timeout_sec);
  c.max_tokens = j.value("max_tokens", c.max_tokens);
  c.price_in = j.value("price_in", c.price_in);
  c.price_out = j.value("price_out", c.price_out);
  return c;
}

std::unique_ptr<AiModel> make_model(const ModelConfig &cfg) {
  if(cfg.key_file_given || is_live_key_name(cfg.key_env)) return std::unique_ptr<AiModel>(new RefusedModel(cfg));
  if(cfg.backend == "claude_code" || cfg.backend == "command") return std::unique_ptr<AiModel>(new CliModel(cfg));
  if(cfg.backend == "api") return std::unique_ptr<AiModel>(new ApiModel(cfg));
  if(cfg.backend == "rules") return std::unique_ptr<AiModel>(new RulesModel(cfg.style, cfg.params));
  return std::unique_ptr<AiModel>(new StubModel(cfg.style));
}

bool is_live_key_name(const std::string &env_name) { return keys::is_live_key_name(env_name); }

std::string load_key(const std::string &env_name, std::string *why) { return keys::secret(env_name, why); }

// ---- the stub's rules ----

J stub_plan(const J &ctx, const std::string &style) {
  J plan = {{"schema", "options_plan/1"}, {"entries", J::array()}, {"exits", J::array()}, {"lessons", J::array()}};
  std::set<std::string> held;
  if(ctx.contains("positions"))
    for(const J &p : ctx["positions"]) held.insert(p.value("underlying", ""));
  std::string why = "no setup";
  if(ctx.contains("underlyings"))
    for(const J &u : ctx["underlyings"]) {
      std::string sym = u.value("symbol", "");
      if(held.count(sym)) {
        why = sym + ": already holding";
        continue;
      }
      double spot = u.value("spot", 0.0);
      const J &read = u.contains("read") ? u["read"] : J::object();
      std::string tag = read.value("tag", "thin"), near = read.value("near_tag", "thin");
      // The chain by expiry (more than 2 days out) and strike
      std::map<std::string, std::map<double, std::map<std::string, std::string>>> chain;   // expiry -> strike -> C/P -> symbol
      if(u.contains("chain"))
        for(const J &q : u["chain"]) {
          if(q.value("days", 0) <= 2) continue;
          chain[q.value("expiry", "")][q.value("strike", 0.0)][q.value("right", "")] = q.value("symbol", "");
        }
      if(chain.empty() || spot <= 0) continue;
      const auto &strikes = chain.begin()->second;
      std::vector<double> ks;
      for(const auto &kv : strikes) ks.push_back(kv.first);
      std::size_t atm = 0;
      for(std::size_t i = 0; i < ks.size(); i++)
        if(std::fabs(ks[i] - spot) < std::fabs(ks[atm] - spot)) atm = i;
      auto s_of = [&](std::size_t i, const char *r) -> std::string {
        if(i >= ks.size()) return "";
        auto it = strikes.at(ks[i]).find(r);
        return it == strikes.at(ks[i]).end() ? "" : it->second;
      };
      J entry;
      if(style == "directional" && (tag == "heavy_calls" || tag == "heavy_puts")) {
        bool bull = tag == "heavy_calls";
        std::size_t far = bull ? atm + 1 : (atm > 0 ? atm - 1 : ks.size());
        std::string a = s_of(atm, bull ? "C" : "P"), b = s_of(far, bull ? "C" : "P");
        if(a.empty() || b.empty()) continue;
        entry = {{"legs", J::array({{{"symbol", a}, {"intent", "BTO"}, {"ratio", 1}}, {{"symbol", b}, {"intent", "STO"}, {"ratio", 1}}})},
                 {"qty", 1}, {"take_profit_pct", 50}, {"stop_loss_pct", 50},
                 {"reason", std::string(bull ? "[bull call spread]" : "[bear put spread]") + " " + sym + " flow " + tag + ", near expiry " + near}};
      } else if(style == "premium" && tag == "balanced") {
        if(atm < 2 || atm + 2 >= ks.size()) continue;
        entry = {{"legs", J::array({{{"symbol", s_of(atm - 2, "P")}, {"intent", "BTO"}, {"ratio", 1}},
                                    {{"symbol", s_of(atm - 1, "P")}, {"intent", "STO"}, {"ratio", 1}},
                                    {{"symbol", s_of(atm + 1, "C")}, {"intent", "STO"}, {"ratio", 1}},
                                    {{"symbol", s_of(atm + 2, "C")}, {"intent", "BTO"}, {"ratio", 1}}})},
                 {"qty", 1}, {"take_profit_pct", 50}, {"stop_loss_pct", 100}, {"reason", "[iron condor] " + sym + " flow balanced"}};
      } else if(style == "naked" && atm > 0) {
        entry = {{"legs", J::array({{{"symbol", s_of(atm - 1, "P")}, {"intent", "STO"}, {"ratio", 1}}})}, {"qty", 1},
                 {"take_profit_pct", 50}, {"stop_loss_pct", 200}, {"reason", "[naked put] " + sym}};
      }
      if(!entry.is_null()) {
        plan["entries"].push_back(entry);
        why = "entry on " + sym;
      } else {
        why = sym + ": flow " + tag + ", no " + style + " setup";
      }
    }
  plan["reason"] = "stub " + style + ": " + why;
  return plan;
}

}  // namespace ooa
