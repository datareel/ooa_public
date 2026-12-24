// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/03/2026
// Date Last Modified: 12/08/2026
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
// The website export of the production core (see site_export.h).
// ----------------------------------------------------------- //
#include "site_export.h"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <vector>
#include <regex>
#include <set>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#include "cores.h"
#include "scoreboard.h"

namespace fs = std::filesystem;
using J = nlohmann::json;

namespace ooa {

namespace {

const int kSchema = 1;

double dollars(Price p) { return static_cast<double>(p) / kPriceScale; }

J read_json(const fs::path &p) {
  std::ifstream in(p);
  if(!in) return J();
  return J::parse(in, nullptr, false);
}

std::string utc_now() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  gmtime_r(&t, &tm);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

// Copy the listed keys of src that are present (numbers, strings, booleans only)
J pick(const J &src, std::initializer_list<const char *> keys) {
  J out = J::object();
  if(!src.is_object()) return out;
  for(const char *k : keys)
    if(src.contains(k) && (src[k].is_number() || src[k].is_string() || src[k].is_boolean())) out[k] = src[k];
  return out;
}

// The public part of an order's decision record: the method and, for an AI core, the reason; never the context file
J public_decision(const J &j, bool reasons) {
  if(!j.is_object() || !j.contains("decision") || !j["decision"].is_object()) return J();
  J d = pick(j["decision"], {"run", "method", "reason", "spot", "read_tag", "call_put_ratio", "near_tag"});
  if(!reasons) d.erase("reason");
  return d.empty() ? J() : d;
}

J leg_row(const J &l) { return pick(l, {"symbol", "intent", "qty", "price", "fee", "bid", "ask", "position"}); }

// No AI model or vendor is ever named on the public site (personal 12/08/2026): at most one AI trader is published, as
// "AI Trader", and every string of the export is scrubbed of model and vendor names (an AI's own plan text may name
// itself). The core's real name stays in the private admin export.
const char *kPublicAiName = "AI Trader";
const char *kPublicAiDescription = "Fully AI options trader: no fixed rules, it writes its own plan and risk policy, one goal: make money";
// A rules core is published under its code name (core.json "public_name"), never its
// core name, style or owner (personal 12/08/2026: the owner's name and contact stay private in core.json "owner", so a
// contributor's core can run and publish under a code name). Without a code name it shows as "Rules Trader".
// Its rules are private too (12/24/2026): the export holds this general description, never core.json's own texts, and
// none of the reasons of its trades and runs, which spell the rules out.
const char *kPublicRulesName = "Rules Trader";
const char *kPublicRulesDescription = "Fixed rules options trader: no AI, the same rules every run";

std::string lower(std::string s) {
  for(char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Replace every case-insensitive occurrence of each private term in s with the public name
std::string replace_terms(std::string s, const std::vector<std::string> &terms, const std::string &with) {
  for(const std::string &t : terms) {
    if(t.size() < 3) continue;
    std::string ls = lower(s), lt = lower(t);
    std::string out;
    std::size_t at = 0, hit;
    bool any = false;
    while((hit = ls.find(lt, at)) != std::string::npos) {
      out += s.substr(at, hit - at) + with;
      at = hit + lt.size();
      any = true;
    }
    if(any) s = out + s.substr(at);
  }
  return s;
}

void replace_terms_json(J &j, const std::vector<std::string> &terms, const std::string &with) {
  if(j.is_string()) {
    j = replace_terms(j.get<std::string>(), terms, with);
  } else if(j.is_array()) {
    for(J &v : j) replace_terms_json(v, terms, with);
  } else if(j.is_object()) {
    for(auto it = j.begin(); it != j.end(); ++it) replace_terms_json(it.value(), terms, with);
  }
}

// The private words of a core: its name (and the name's parts, "personal_rules" -> "personal"), its model style, and
// every string of core.json "owner" (name, email, contact) and each word of them
std::vector<std::string> private_terms(const CoreInfo &info, const J &manifest, const std::string &public_name) {
  std::vector<std::string> raw = {info.name, info.cfg.model.style};
  if(manifest.is_object() && manifest.contains("owner")) {
    std::vector<const J *> st = {&manifest["owner"]};
    while(!st.empty()) {
      const J *v = st.back();
      st.pop_back();
      if(v->is_string()) raw.push_back(v->get<std::string>());
      else if(v->is_array() || v->is_object())
        for(const J &x : *v) st.push_back(&x);
    }
  }
  std::vector<std::string> terms;
  std::set<std::string> generic = {"rules", "core", "trader", "options", "option", "ai", "the", "and", "code", "stub",
                                   "directional", "premium", "bot", "test"};
  std::string lp = lower(public_name);
  for(const std::string &r : raw) {
    if(r.empty()) continue;
    terms.push_back(r);
    std::string w;
    for(char c : r + " ") {
      if(std::isalnum(static_cast<unsigned char>(c))) {
        w += c;
      } else {
        if(w.size() >= 3 && !generic.count(lower(w)) && lp.find(lower(w)) == std::string::npos) terms.push_back(w);
        w.clear();
      }
    }
  }
  std::sort(terms.begin(), terms.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
  terms.erase(std::remove_if(terms.begin(), terms.end(), [&](const std::string &t) { return lower(t) == lp; }), terms.end());
  return terms;
}

bool is_rules_backend(const std::string &backend) { return backend == "stub" || backend == "rules"; }

std::string scrub_text(const std::string &s) {
  static const std::regex vendor(
      "(claude[-_ ]?code[-_ ]?ai|gemini[-_ ]?ai[-_ ]?trader|claude[-_ ]?code|claude[-_ ]?options|claude|anthropic|"
      "gemini|google ai|openai|chat ?gpt|gpt-?[0-9][a-z0-9.\\-]*|sonnet|opus|haiku|fable|llama|mistral|grok|deepseek)"
      "([-_ .]?[0-9][a-z0-9.\\-]*)?",
      std::regex::icase);
  if(!std::regex_search(s, vendor)) return s;
  return std::regex_replace(s, vendor, "AI");
}

// Scrub every string (values and keys) of a JSON value in place
void scrub_json(J &j) {
  if(j.is_string()) {
    j = scrub_text(j.get<std::string>());
  } else if(j.is_array()) {
    for(J &v : j) scrub_json(v);
  } else if(j.is_object()) {
    J out = J::object();
    for(auto it = j.begin(); it != j.end(); ++it) {
      J v = it.value();
      scrub_json(v);
      out[scrub_text(it.key())] = v;
    }
    j = out;
  }
}


// Round trips from the journal (the validation and confidence pages): each entry (an opening fill) with what closed
// it (closing fills that name it in their decision's entry_order, and the expiry / exercise / assignment of its
// legs), its net P&L after fees and why it closed. Closed trades only, oldest first. reasons false (a rules core): no
// entry reason, and "plan exit" without the plan's own words.
J round_trips(const fs::path &journal, int *open_count, bool reasons) {
  struct Trip {
    J row;
    std::set<std::string> legs;
    double realized = 0, fees = 0;
    bool closed = false;
  };
  std::map<std::string, Trip> trips;         // entry order id -> trip
  std::map<std::string, std::string> holder; // leg symbol -> entry order id holding it
  std::vector<std::string> order;
  auto leg_syms = [](const J &j) {
    std::vector<std::string> v;
    if(j.contains("legs") && j["legs"].is_array())
      for(const J &l : j["legs"]) v.push_back(l.value("symbol", ""));
    else
      v.push_back(j.value("symbol", ""));
    return v;
  };
  auto num = [](const J &j, const char *k) { return j.contains(k) && j[k].is_number() ? j[k].get<double>() : 0.0; };
  auto finish = [&](Trip &t, const std::string &when, std::string why) {
    if(!reasons && why.rfind("plan exit", 0) == 0) why = "plan exit";
    if(t.row.contains("closed_reasons")) {
      if(t.row["closed_reasons"].back() != why) t.row["closed_reasons"].push_back(why);
    } else {
      t.row["closed_reasons"] = J::array({why});
    }
    t.row["closed"] = when;
    if(t.legs.empty() && !t.closed) t.closed = true;
  };
  std::ifstream in(journal.string());
  std::string line;
  while(std::getline(in, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object()) continue;
    std::string ev = j.value("event", "");
    if(ev == "fill") {
      J d = j.contains("decision") && j["decision"].is_object() ? j["decision"] : J::object();
      std::string id = std::to_string(j.value("order_id", 0));
      if(d.contains("entry_order")) {   // an exit
        std::string eid = d["entry_order"].is_string() ? d["entry_order"].get<std::string>() : d["entry_order"].dump();
        auto it = trips.find(eid);
        if(it == trips.end()) continue;
        Trip &t = it->second;
        t.realized += num(j, "realized");
        t.fees += num(j, "fee");
        for(const std::string &sy : leg_syms(j)) t.legs.erase(sy);
        finish(t, j.value("time", ""), d.value("exit", "exit"));
      } else {
        bool closing = false;
        std::string in_ = j.value("intent", "");
        if(in_ == "BTC" || in_ == "STC") closing = true;
        if(closing) {   // a closing fill with no entry named: credit the holder of its contract
          std::string sy = j.value("symbol", "");
          auto h = holder.find(sy);
          if(h == holder.end() || !trips.count(h->second)) continue;
          Trip &t = trips[h->second];
          t.realized += num(j, "realized");
          t.fees += num(j, "fee");
          t.legs.erase(sy);
          finish(t, j.value("time", ""), "manual close");
          continue;
        }
        Trip t;
        std::vector<std::string> syms = leg_syms(j);
        std::string und = syms.empty() ? "" : syms[0];
        std::size_t k = 0;
        while(k < und.size() && (std::isalpha((unsigned char)und[k]) || und[k] == '.')) k++;
        und = und.substr(0, k);
        t.row = {{"entry_order", j.value("order_id", 0)}, {"opened", j.value("time", "")}, {"underlying", und},
                 {"method", d.value("method", "")}, {"qty", j.value("qty", 0)}, {"legs", (int)syms.size()}};
        if(j.contains("net")) t.row["entry_net"] = j["net"];
        else if(j.contains("price")) t.row["entry_net"] = (in_ == "STO" ? -1 : 1) * num(j, "price");
        if(reasons && d.contains("reason")) t.row["reason"] = d["reason"];
        t.fees += num(j, "fee");
        for(const std::string &sy : syms) {
          t.legs.insert(sy);
          holder[sy] = id;
        }
        trips[id] = t;
        order.push_back(id);
      }
    } else if(ev == "exercise" || ev == "assignment" || ev == "early_assignment" || ev == "cash_settlement" || ev == "expired_worthless") {
      std::string sy = j.value("symbol", "");
      auto h = holder.find(sy);
      if(h == holder.end() || !trips.count(h->second)) continue;
      Trip &t = trips[h->second];
      t.realized += num(j, "realized");
      t.legs.erase(sy);
      finish(t, j.value("time", ""), ev);
    }
  }
  J out = J::array();
  int open = 0;
  for(const std::string &id : order) {
    Trip &t = trips[id];
    if(!t.closed) {
      open++;
      continue;
    }
    J r = t.row;
    r["realized"] = std::round(t.realized * 100) / 100;
    r["fees"] = std::round(t.fees * 100) / 100;
    r["net"] = std::round((t.realized - t.fees) * 100) / 100;
    r["result"] = r["net"].get<double>() > 0 ? "win" : r["net"].get<double>() < 0 ? "loss" : "flat";
    out.push_back(r);
  }
  if(open_count) *open_count = open;
  return out;
}

// The one AI core published beside the production core (personal 12/08/2026): a non-production AI core with core.json
// "public_ai": true (the first by name when several are marked). None when the production core is itself an AI
// core: then it is the one AI trader.
std::string find_public_ai_core(const std::string &root) {
  std::string prod = production_core(root);
  std::vector<CoreInfo> all = list_cores(root);
  for(const CoreInfo &c : all)
    if(c.name == prod && !is_rules_backend(c.cfg.model.backend)) return "";
  for(const CoreInfo &c : all) {
    if(c.name == prod || c.removed || is_rules_backend(c.cfg.model.backend)) continue;
    J m = J::parse(c.manifest_text, nullptr, false);
    if(m.is_object() && m.contains("public_ai") && m["public_ai"].is_boolean() && m["public_ai"].get<bool>()) return c.name;
  }
  return "";
}

J export_core(const std::string &root, const std::string &prod, const SiteExportOptions &opt, const char *role) {
  J out;
  out["schema"] = kSchema;
  out["generated_utc"] = utc_now();
  out["generated_epoch"] = static_cast<std::int64_t>(std::time(nullptr));
  out["mode"] = "virtual";
  out["production"] = nullptr;

  J host = read_json(fs::path(root) / "host.json");
  J h = J::object();
  bool prod_running = false;
  if(host.is_object()) h = pick(host, {"state", "time"});
  out["core_role"] = role;
  std::string production = production_core(root);
  int candidates = 0;
  for(const CoreInfo &c : list_cores(root))
    if(c.name != production && !c.removed) candidates++;
  out["candidate_cores"] = candidates;
  if(host.is_object() && host.contains("cores") && host["cores"].is_array())
    for(const J &c : host["cores"])
      if(c.is_object() && c.value("name", "") == prod && !prod.empty()) prod_running = true;
  if(prod.empty()) {
    if(host.is_object()) h["running"] = J::array();
    out["host"] = h;
    return out;
  }

  CoreInfo info;
  std::string err;
  if(!read_core(root, prod, info, &err)) {
    out["error"] = "the production core cannot be read";
    return out;
  }
  J manifest = J::parse(info.manifest_text, nullptr, false);
  J core;
  const bool ai = !is_rules_backend(info.cfg.model.backend);
  std::string code_name = manifest.is_object() ? scrub_text(manifest.value("public_name", std::string())) : "";
  // The code name (core.json "public_name") when set, for the AI trader too (personal 12/08/2026: "mako")
  const std::string public_name = !code_name.empty() ? code_name : (ai ? kPublicAiName : kPublicRulesName);
  const std::vector<std::string> hide = private_terms(info, manifest, public_name);
  if(host.is_object()) h["running"] = prod_running ? J::array({public_name}) : J::array();
  out["host"] = h;
  out["public_names"] = 1;   // the site's guard: this export already holds only public names
  core["name"] = public_name;
  core["description"] = ai ? kPublicAiDescription : kPublicRulesDescription;
  core["enabled"] = info.enabled;
  core["model_kind"] = ai ? "ai" : "rules";
  core["underlyings"] = info.cfg.underlyings;
  core["windows"] = manifest.is_object() && manifest.contains("windows") ? manifest["windows"] : J::array();
  core["every_min"] = info.cfg.every_min;
  core["account_type"] = info.cfg.account_type;
  core["starting_cash"] = dollars(info.cfg.starting_cash);
  core["limits"] = manifest.is_object() && manifest.contains("limits") && manifest["limits"].is_object()
                       ? pick(manifest["limits"], {"max_contracts_per_order", "max_open_contracts", "max_daily_loss",
                                                   "max_margin_pct", "min_open_interest", "min_volume",
                                                   "allow_naked_shorts"})
                       : J::object();
  // An AI policy core sets its own limits (policy.json): the site shows those, and that the AI set them
  core["ai_policy"] = info.cfg.ai_policy;
  if(info.cfg.ai_policy) {
    J pol = read_json(fs::path(info.folder) / "policy.json");
    if(pol.is_object() && pol.contains("limits") && pol["limits"].is_object()) {
      core["limits"] = pick(pol["limits"], {"max_contracts_per_order", "max_open_contracts", "max_daily_loss", "max_margin_pct",
                                            "min_open_interest", "min_volume"});
      if(pol.contains("time")) core["policy_time"] = pol["time"];
    }
  }
  core["running"] = prod_running;

  TraderScore s;
  if(score_trader(info.folder, s)) {
    core["status"] = s.status;
    core["score"] = {{"starting_cash", dollars(s.starting_cash)}, {"equity", dollars(s.equity)}, {"pnl", dollars(s.pnl)},
                     {"realized", dollars(s.realized)}, {"unrealized", dollars(s.unrealized)}, {"fees", dollars(s.fees)},
                     {"entries", s.entries}, {"closes", s.closes}, {"wins", s.wins}, {"losses", s.losses},
                     {"win_rate", s.win_rate}, {"max_drawdown", dollars(s.max_drawdown)},
                     {"fill_cost", dollars(s.spread_cost + s.fees)}, {"ai_cost", s.ai_cost},
                     {"net_after_ai", s.net_after_ai}, {"runs", s.runs}, {"refused", s.refused}};
  } else {
    core["status"] = "no trades yet";
  }

  // The journal: the account at its last snapshot, equity by day, the fills and lifecycle events
  J account, days = J::array(), trades = J::array();
  std::deque<J> tq, dq;
  std::string started;
  std::ifstream in((fs::path(info.folder) / "journal.jsonl").string());
  std::string line;
  while(std::getline(in, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object()) continue;
    std::string ev = j.value("event", "");
    if(ev == "start") {
      if(started.empty()) started = j.value("time", "");
    } else if(ev == "fill") {
      J t = pick(j, {"time", "order_id", "symbol", "intent", "qty", "price", "net", "fee", "realized", "bid", "ask", "position"});
      t["event"] = "fill";
      if(j.contains("legs") && j["legs"].is_array()) {
        t["legs"] = J::array();
        for(const J &l : j["legs"]) t["legs"].push_back(leg_row(l));
      }
      J d = public_decision(j, ai);
      if(!d.is_null()) t["decision"] = d;
      tq.push_back(t);
    } else if(ev == "exercise" || ev == "assignment" || ev == "early_assignment" || ev == "cash_settlement" ||
              ev == "expired_worthless") {
      J t = pick(j, {"time", "symbol", "qty", "strike", "settlement_price", "intrinsic", "realized"});
      t["event"] = ev;
      tq.push_back(t);
    } else if(ev == "end_of_day" || ev == "snapshot") {
      account = pick(j, {"time", "account", "cash", "buying_power", "market_value", "equity", "realized", "unrealized",
                         "fees", "initial_requirement", "maintenance_requirement", "margin_call"});
      account["event"] = ev;
      J pos = J::array();
      if(j.contains("positions") && j["positions"].is_array())
        for(const J &p : j["positions"])
          pos.push_back(pick(p, {"instrument", "qty", "multiplier", "basis", "mark", "mark_source", "market_value", "unrealized"}));
      account["positions"] = pos;
      if(ev == "end_of_day") {
        J d = pick(j, {"time", "cash", "equity", "realized", "unrealized", "fees", "margin_call"});
        d["date"] = j.value("time", "").substr(0, 10);
        dq.push_back(d);
      }
    } else {
      continue;
    }
    while(static_cast<int>(tq.size()) > opt.max_trades) tq.pop_front();
    while(static_cast<int>(dq.size()) > opt.max_days) dq.pop_front();
  }
  for(auto it = tq.rbegin(); it != tq.rend(); ++it) trades.push_back(*it);
  for(const J &d : dq) days.push_back(d);
  core["started"] = started;
  out["account"] = account.is_null() ? J::object() : account;
  out["days"] = days;
  out["trades"] = trades;

  // The model's latest runs (decisions.jsonl): what it planned and why (a rules core: no plan text)
  std::deque<J> rq;
  std::ifstream dl((fs::path(info.folder) / "decisions.jsonl").string());
  while(std::getline(dl, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object() || !j.contains("run")) continue;
    J r = pick(j, {"run", "time", "ok", "plan_reason", "cost_usd"});
    if(!ai) r.erase("plan_reason");
    int placed = 0, refused = 0;
    if(j.contains("entries") && j["entries"].is_array())
      for(const J &e : j["entries"]) (e.value("status", "") == "refused" ? refused : placed)++;
    r["entries"] = placed;
    r["refused"] = refused;
    rq.push_back(r);
    while(static_cast<int>(rq.size()) > opt.max_runs) rq.pop_front();
  }
  J runs = J::array();
  for(auto it = rq.rbegin(); it != rq.rend(); ++it) runs.push_back(*it);
  out["runs"] = runs;

  // Validation and confidence: every closed round trip, and the AI cost by day
  int open_trips = 0;
  J trips = round_trips(fs::path(info.folder) / "journal.jsonl", &open_trips, ai);
  while(static_cast<int>(trips.size()) > opt.max_round_trips) trips.erase(trips.begin());
  J cost_by_day = J::object();
  std::ifstream cl((fs::path(info.folder) / "costs.jsonl").string());
  while(std::getline(cl, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object()) continue;
    std::string day = j.value("time", "").substr(0, 10);
    if(day.empty()) continue;
    cost_by_day[day] = std::round((cost_by_day.value(day, 0.0) + j.value("cost_usd", 0.0)) * 10000) / 10000;
  }
  out["validation"] = {{"round_trips", trips}, {"open_trades", open_trips}, {"ai_cost_by_day", cost_by_day}};
  out["production"] = core;
  replace_terms_json(out, hide, public_name);
  scrub_json(out);
  return out;
}

bool write_json_file(const fs::path &dest, const J &j, std::string *error) {
  std::error_code ec;
  fs::path tmp = dest.parent_path() / ("." + dest.filename().string() + "." + std::to_string(getpid()) + ".tmp");
  {
    std::ofstream o(tmp);
    if(!o) {
      if(error) *error = "cannot write " + tmp.string();
      return false;
    }
    o << j.dump(1) << "\n";
    if(!o) {
      if(error) *error = "write failed: " + tmp.string();
      return false;
    }
  }
  fs::rename(tmp, dest, ec);
  if(ec) {
    fs::remove(tmp, ec);
    if(error) *error = "cannot rename to " + dest.string();
    return false;
  }
  return true;
}

}  // namespace

J site_export(const std::string &root, const SiteExportOptions &opt) {
  return export_core(root, production_core(root), opt, "production");
}

J site_export_ai(const std::string &root, const SiteExportOptions &opt) {
  return export_core(root, find_public_ai_core(root), opt, "ai");
}

std::string public_ai_core(const std::string &root) { return find_public_ai_core(root); }

bool write_site_export(const std::string &root, const std::string &out_dir, const SiteExportOptions &opt,
                       std::string *error) {
  std::error_code ec;
  fs::create_directories(out_dir, ec);
  if(ec) {
    if(error) *error = "cannot create " + out_dir + ": " + ec.message();
    return false;
  }
  // ooa_site.json: the production core; ooa_site_ai.json: the one public AI trader ("production" null when none)
  return write_json_file(fs::path(out_dir) / "ooa_site.json", site_export(root, opt), error) &&
         write_json_file(fs::path(out_dir) / "ooa_site_ai.json", site_export_ai(root, opt), error);
}

namespace {

std::string slurp_text(const fs::path &p, std::size_t max = 1 << 20) {
  std::ifstream in(p);
  if(!in) return "";
  std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if(s.size() > max) s = s.substr(s.size() - max);
  return s;
}

J tail_lines(const fs::path &p, std::size_t n) {
  std::string s = slurp_text(p, 256 * 1024);
  std::vector<std::string> lines;
  std::stringstream ss(s);
  std::string l;
  while(std::getline(ss, l)) lines.push_back(l);
  J out = J::array();
  for(std::size_t i = lines.size() > n ? lines.size() - n : 0; i < lines.size(); i++) out.push_back(lines[i]);
  return out;
}

J tail_jsonl(const fs::path &p, std::size_t n) {
  J out = J::array();
  for(const J &l : tail_lines(p, n)) {
    J j = J::parse(l.get<std::string>(), nullptr, false);
    if(j.is_object()) {
      j.erase("context_file");
      out.push_back(j);
    }
  }
  return out;
}

}  // namespace

J admin_export(const std::string &root, const std::string &data_dir) {
  J out;
  out["schema"] = 1;
  out["generated_utc"] = utc_now();
  out["generated_epoch"] = static_cast<std::int64_t>(std::time(nullptr));
  out["production"] = production_core(root);
  J host = read_json(fs::path(root) / "host.json");
  out["host"] = host.is_object() ? host : J::object();
  std::set<std::string> running;
  if(host.is_object() && host.contains("cores"))
    for(const J &c : host["cores"]) running.insert(c.value("name", ""));
  out["cores"] = J::array();
  for(const CoreInfo &c : list_cores(root)) {
    J m = J::parse(c.manifest_text, nullptr, false);
    J k = {{"name", c.name}, {"role", c.role}, {"enabled", c.enabled}, {"removed", c.removed}, {"running", running.count(c.name) > 0},
           {"description", c.description}, {"backend", c.cfg.model.backend}, {"model", c.cfg.model.model.empty() ? c.cfg.model.style : c.cfg.model.model},
           {"underlyings", c.cfg.underlyings}, {"every_min", c.cfg.every_min}, {"max_cost_usd_per_day", c.cfg.max_cost_usd_per_day},
           {"ai_policy", c.cfg.ai_policy}, {"account_type", c.cfg.account_type}, {"starting_cash", dollars(c.cfg.starting_cash)}};
    if(!c.error.empty()) k["error"] = c.error;
    if(m.is_object()) {
      if(m.contains("windows")) k["windows"] = m["windows"];
      if(m.contains("limits")) k["manifest_limits"] = m["limits"];
    }
    fs::path f(c.folder);
    J pol = read_json(f / "policy.json");
    if(pol.is_object()) k["policy"] = pol;
    k["policy_history"] = tail_jsonl(f / "policy.jsonl", 20);
    k["playbook"] = slurp_text(f / "playbook.md", 8000);
    k["lessons"] = tail_jsonl(f / "lessons.jsonl", 30);
    k["outcomes"] = tail_jsonl(f / "outcomes.jsonl", 30);
    std::ifstream kill((f / "KILL").string());
    if(kill) {
      std::string why;
      std::getline(kill, why);
      k["kill"] = why.empty() ? "KILL file" : why;
    }
    TraderScore s;
    if(score_trader(c.folder, s))
      k["score"] = {{"equity", dollars(s.equity)}, {"pnl", dollars(s.pnl)}, {"win_rate", s.win_rate}, {"wins", s.wins}, {"losses", s.losses},
                    {"entries", s.entries}, {"closes", s.closes}, {"max_drawdown", dollars(s.max_drawdown)}, {"fill_cost", dollars(s.spread_cost + s.fees)},
                    {"ai_cost", s.ai_cost}, {"net_after_ai", s.net_after_ai}, {"runs", s.runs}, {"refused", s.refused}, {"status", s.status}};
    k["runs_log"] = tail_lines(f / "runs.log", 40);
    k["decisions"] = tail_jsonl(f / "decisions.jsonl", 15);
    out["cores"].push_back(k);
  }
  out["host_log"] = tail_lines(fs::path(root) / "host.log", 40);
  fs::path mgr = fs::path(data_dir) / "var" / "ooa_manager";
  J ms = read_json(mgr / "status.json");
  out["manager"] = ms.is_object() ? ms : J::object();
  out["manager"]["paused"] = fs::exists(mgr / "PAUSE");
  out["manager_log"] = tail_lines(fs::path(data_dir) / "logs" / "ooa_manager.log", 40);
  J cfg = read_json(fs::path(data_dir) / "etc" / "ooa_manager.json");
  if(cfg.is_object()) {
    cfg.erase("holidays");
    out["manager_config"] = cfg;
  }
  // Today's host log (the date of the newest one)
  std::string newest;
  std::error_code ec;
  for(const auto &e : fs::directory_iterator(fs::path(data_dir) / "logs", ec)) {
    std::string n = e.path().filename().string();
    if(n.rfind("ooa_cores_host_", 0) == 0 && n > newest) newest = n;
  }
  if(!newest.empty()) {
    out["host_run_log_name"] = newest;
    out["host_run_log"] = tail_lines(fs::path(data_dir) / "logs" / newest, 60);
  }
  out["website_log"] = tail_lines(fs::path(data_dir) / "website" / "updates.log", 20);
  return out;
}

bool write_admin_export(const std::string &root, const std::string &data_dir, const std::string &out_dir, std::string *error) {
  std::error_code ec;
  fs::create_directories(out_dir, ec);
  fs::path dest = fs::path(out_dir) / "ooa_admin.json";
  fs::path tmp = fs::path(out_dir) / (".ooa_admin.json." + std::to_string(getpid()) + ".tmp");
  {
    std::ofstream o(tmp);
    if(!o) {
      if(error) *error = "cannot write " + tmp.string();
      return false;
    }
    o << admin_export(root, data_dir).dump(1) << "\n";
  }
  fs::rename(tmp, dest, ec);
  if(ec) {
    fs::remove(tmp, ec);
    if(error) *error = "cannot rename to " + dest.string();
    return false;
  }
  return true;
}

}  // namespace ooa
