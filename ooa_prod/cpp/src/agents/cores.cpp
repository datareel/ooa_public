// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/02/2026
// Date Last Modified: 12/02/2026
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
// Model cores (see cores.h).
// ----------------------------------------------------------- //
#include "cores.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "calendar.h"
#include "clock.h"
#include "core_manifest.h"
#include "recovery.h"

namespace fs = std::filesystem;
using J = nlohmann::json;

namespace ooa {

namespace {

std::string slurp(const fs::path &p) {
  std::ifstream in(p);
  if(!in) return "";
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// Write through a temporary file and a rename: a reader sees the old file or the new one
bool write_atomic(const fs::path &p, const std::string &text, std::string *error) {
  fs::path tmp = p;
  tmp += ".tmp." + std::to_string(::getpid());
  {
    std::ofstream out(tmp, std::ios::trunc);
    if(!(out << text)) {
      if(error) *error = "cannot write " + tmp.string();
      return false;
    }
  }
  std::error_code ec;
  fs::rename(tmp, p, ec);
  if(ec) {
    if(error) *error = "cannot write " + p.string() + ": " + ec.message();
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string wall_stamp() {
  std::string t = eastern_iso(SimClock::system_wall());   // 2026-12-02T20:15:00...
  std::string out;
  for(char c : t.substr(0, 19))
    if(std::isdigit(static_cast<unsigned char>(c))) out += c;
    else if(c == 'T') out += '-';
  return out;   // 20261202-201500
}

bool set_error(std::string *error, const std::string &why) {
  if(error) *error = why;
  return false;
}

// What a core's journal still holds ("2 positions and 1 working order"), "" when nothing (or it does not recover)
std::string journal_holds(const fs::path &journal) {
  std::error_code ec;
  if(!fs::exists(journal, ec) || fs::file_size(journal, ec) == 0) return "";
  Recovered rec;
  if(!recover_journal(journal.string(), rec, nullptr)) return "";
  const std::size_t n = rec.ledger.open_instruments().size();
  auto many = [](std::size_t k, const char *what) { return std::to_string(k) + " " + what + (k == 1 ? "" : "s"); };
  std::string out;
  if(n) out = many(n, "position");
  if(!rec.working.empty()) out += (out.empty() ? "" : " and ") + many(rec.working.size(), "working order");
  return out;
}

// A session's lock when it is free within ~50 ms: a session holds it for microseconds per market record, but for the
// whole of a model run (seconds to minutes), which the host's main loop must not wait out
bool lock_soon(std::unique_lock<std::mutex> &l, int ms = 250) {
  for(int i = 0; i < ms; i++) {
    if(l.try_lock()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}

}  // namespace

bool valid_core_name(const std::string &name) {
  if(name.empty() || name.size() > 64 || name[0] == '_' || name[0] == '-') return false;
  for(char c : name)
    if(!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') return false;
  return true;
}

std::string production_core(const std::string &root) {
  J r = J::parse(slurp(fs::path(root) / "registry.json"), nullptr, false);
  return r.is_object() ? r.value("production", std::string()) : std::string();
}

bool read_core(const std::string &root, const std::string &name, CoreInfo &out, std::string *error) {
  fs::path folder = fs::path(root) / name;
  fs::path f = folder / "core.json";
  if(!valid_core_name(name) || !fs::exists(f)) return set_error(error, "no core " + name + " in " + root);
  out = CoreInfo();
  out.name = name;
  out.folder = folder.string();
  out.manifest_text = slurp(f);
  out.role = production_core(root) == name ? "production" : "candidate";
  J j = J::parse(out.manifest_text, nullptr, false);
  if(!j.is_object()) {
    out.enabled = false;
    out.error = "core.json is not a JSON object";
    return true;
  }
  // One of the wrong type is named by check_core_manifest below; it neither enables nor removes a core
  auto flag = [&](const char *k, bool dflt) { return !j.contains(k) ? dflt : j[k].is_boolean() ? j[k].get<bool>() : false; };
  out.enabled = flag("enabled", true);
  out.removed = flag("removed", false);
  if(j.contains("description") && j["description"].is_string()) out.description = j["description"].get<std::string>();
  if(j.contains("broker") && !j["broker"].is_null()) {
    out.broker = j["broker"];
    if(!out.broker.is_object()) out.error = "core.json \"broker\" must be an object";
  }
  if(out.error.empty()) out.error = check_core_manifest(j);
  if(out.error.empty()) out.cfg = trader_config_from_json(j);
  out.cfg.name = name;
  out.cfg.enabled = out.enabled;
  return true;
}

std::vector<CoreInfo> list_cores(const std::string &root) {
  std::vector<CoreInfo> out;
  std::error_code ec;
  for(const auto &e : fs::directory_iterator(root, ec)) {
    std::string name = e.path().filename().string();
    if(!e.is_directory() || !valid_core_name(name) || !fs::exists(e.path() / "core.json")) continue;
    CoreInfo c;
    if(read_core(root, name, c)) out.push_back(c);
  }
  std::sort(out.begin(), out.end(), [](const CoreInfo &a, const CoreInfo &b) { return a.name < b.name; });
  return out;
}

bool core_add(const std::string &root, const std::string &name, J manifest, std::string *error) {
  if(!valid_core_name(name)) return set_error(error, "bad core name '" + name + "' (letters, digits, _ and -)");
  if(!manifest.is_object()) return set_error(error, "a core's manifest must be a JSON object");
  fs::path folder = fs::path(root) / name;
  if(fs::exists(folder / "core.json")) return set_error(error, "core " + name + " already exists");
  manifest["name"] = name;
  if(!manifest.contains("enabled")) manifest["enabled"] = true;
  std::string bad = check_core_manifest(manifest);
  if(!bad.empty()) return set_error(error, bad);
  std::error_code ec;
  fs::create_directories(folder, ec);
  if(ec) return set_error(error, "cannot create " + folder.string() + ": " + ec.message());
  if(!write_atomic(folder / "core.json", manifest.dump(2) + "\n", error)) return false;
  // The first core of a root is its production core
  if(production_core(root).empty()) return write_atomic(fs::path(root) / "registry.json", J{{"production", name}}.dump(2) + "\n", error);
  return true;
}

bool core_set_enabled(const std::string &root, const std::string &name, bool enabled, std::string *error) {
  CoreInfo c;
  if(!read_core(root, name, c, error)) return false;
  J j = J::parse(c.manifest_text, nullptr, false);
  if(!j.is_object()) return set_error(error, name + ": core.json is not a JSON object");
  j["enabled"] = enabled;
  return write_atomic(fs::path(c.folder) / "core.json", j.dump(2) + "\n", error);
}

bool core_set(const std::string &root, const std::string &name, const std::vector<std::pair<std::string, std::string>> &settings,
              bool allow_looser, J *done, std::string *error) {
  CoreInfo c;
  if(!read_core(root, name, c, error)) return false;
  const J before = J::parse(c.manifest_text, nullptr, false);
  if(!before.is_object()) return set_error(error, name + ": core.json is not a JSON object");
  J j = before;
  for(const auto &kv : settings) {
    if(kv.first == "name" || kv.first == "removed") return set_error(error, kv.first + " is not set here (ooa cores add, remove)");
    if(!set_setting(j, kv.first, kv.second, error)) return false;
  }
  std::string bad = check_core_manifest(j);
  if(!bad.empty()) return set_error(error, name + ": " + bad);
  for(const auto &kv : settings)
    if(kv.first.find('.') == std::string::npos && !before.contains(kv.first))
      for(const std::string &u : unknown_core_settings(j))
        if(u == kv.first) return set_error(error, u + " is not a setting of a core");
  if(check_core_manifest(before).empty()) {   // a broken file is only repaired: there is nothing to compare with
    const LimitChanges l = limit_changes(before, j);
    std::string t;
    for(const std::string &s : l.loosened) t += (t.empty() ? "" : "; ") + s;
    if(!l.silent.empty()) return set_error(error, "this would loosen a risk limit through its default: " + l.silent[0] + " (write the value)");
    if(!t.empty() && !allow_looser) return set_error(error, "this loosens a risk limit: " + t + " (add --allow-looser to do it)");
  }
  if(done) *done = manifest_diff(before, j);
  return write_atomic(fs::path(c.folder) / "core.json", j.dump(2) + "\n", error);
}

bool core_remove(const std::string &root, const std::string &name, std::string *error) {
  CoreInfo c;
  if(!read_core(root, name, c, error)) return false;
  if(c.role == "production") return set_error(error, name + " is the production core: promote another core first");
  J j = J::parse(c.manifest_text, nullptr, false);
  if(!j.is_object()) j = J::object();   // a broken manifest can still be removed
  j["removed"] = true;
  return write_atomic(fs::path(c.folder) / "core.json", j.dump(2) + "\n", error);
}

bool core_move_removed(const std::string &root, const std::string &name, std::string *moved_to, std::string *error) {
  CoreInfo c;
  if(!read_core(root, name, c, error)) return false;
  if(!c.removed) return set_error(error, name + " is not removed");
  std::string held = journal_holds(fs::path(c.folder) / "journal.jsonl");
  if(!held.empty()) return set_error(error, name + " still holds " + held + ": the host manages it until it holds nothing, then moves it");
  fs::path dest_dir = fs::path(root) / "_removed";
  std::error_code ec;
  fs::create_directories(dest_dir, ec);
  fs::path dest = dest_dir / (name + "-" + wall_stamp());
  for(int i = 2; fs::exists(dest); i++) dest = dest_dir / (name + "-" + wall_stamp() + "-" + std::to_string(i));
  fs::rename(c.folder, dest, ec);
  if(ec) return set_error(error, "cannot move " + c.folder + ": " + ec.message());
  if(moved_to) *moved_to = dest.string();
  return true;
}

bool core_promote(const std::string &root, const std::string &name, std::string *error) {
  CoreInfo c;
  if(!read_core(root, name, c, error)) return false;
  if(!c.error.empty()) return set_error(error, name + ": " + c.error);
  J r = J::parse(slurp(fs::path(root) / "registry.json"), nullptr, false);
  if(!r.is_object()) r = J::object();
  r["production"] = name;
  return write_atomic(fs::path(root) / "registry.json", r.dump(2) + "\n", error);
}

bool load_preset(const std::string &traders_file, const std::string &preset, J &out, std::string *error) {
  J j = J::parse(slurp(traders_file), nullptr, false);
  if(!j.is_object() || !j.contains("traders") || !j["traders"].is_array())
    return set_error(error, traders_file + ": expected {\"traders\": [...]}");
  for(const J &t : j["traders"])
    if(t.is_object() && t.value("name", std::string()) == preset) {
      out = t;
      return true;
    }
  return set_error(error, "no preset " + preset + " in " + traders_file);
}

std::vector<std::string> preset_names(const std::string &traders_file) {
  std::vector<std::string> out;
  J j = J::parse(slurp(traders_file), nullptr, false);
  if(j.is_object() && j.contains("traders") && j["traders"].is_array())
    for(const J &t : j["traders"])
      if(t.is_object()) out.push_back(t.value("name", std::string()));
  return out;
}

// ---- the host ----

CoreHost::CoreHost(std::string root, SessionConfig base, std::string prompt, Clock clock)
  : root_(std::move(root)), base_(std::move(base)), prompt_(std::move(prompt)), clock_(std::move(clock)) {
  std::error_code ec;
  fs::create_directories(root_, ec);
}

CoreHost::~CoreHost() { stop_all(); }

void CoreHost::log(const Change &c) {
  std::ofstream((fs::path(root_) / "host.log").string(), std::ios::app)
      << eastern_iso(SimClock::system_wall()).substr(0, 19) << " " << c.core << " " << c.action
      << (c.detail.empty() ? "" : ": " + c.detail) << "\n";
  J j = {{"time", eastern_iso(SimClock::system_wall()).substr(0, 19)}, {"core", c.core}, {"action", c.action}, {"detail", c.detail}};
  if(!c.settings.is_null()) j["settings"] = c.settings;
  std::ofstream((fs::path(root_) / "changes.jsonl").string(), std::ios::app) << j.dump() << "\n";
}

bool CoreHost::flat(Running &r) {
  std::unique_lock<std::mutex> sl(r.session->mutex(), std::defer_lock);
  if(!lock_soon(sl, 2000)) return false;
  for(const PositionView &p : r.session->positions())
    if(p.qty != 0) return false;
  for(const auto &kv : r.session->orders())
    if(working(kv.second.state)) return false;
  return true;
}

bool CoreHost::holds_something(const CoreInfo &c) {
  const fs::path j = fs::path(c.folder) / "journal.jsonl";
  std::error_code ec;
  const auto size = fs::file_size(j, ec);
  if(ec) return false;
  const std::string stamp = std::to_string(size) + " " + std::to_string(fs::last_write_time(j, ec).time_since_epoch().count());
  auto &h = held_[c.name];
  if(h.first != stamp) h = {stamp, !journal_holds(j).empty()};
  return h.second;
}

std::string CoreHost::apply_edit(Running &r, const CoreInfo &c, std::vector<Change> &changes) {
  const J before = J::parse(r.manifest_text, nullptr, false), after = J::parse(c.manifest_text, nullptr, false);
  // The account's own settings cannot change under its history
  const AiTraderConfig &now = r.trader->config();
  if(now.starting_cash != c.cfg.starting_cash || now.account_type != c.cfg.account_type)
    return "starting_cash and account_type belong to the account (its history): add a new core for a new account";
  const LimitChanges lim = limit_changes(before, after);
  if(!lim.silent.empty()) return "a risk limit would be loosened by its default: " + lim.silent[0] + " (write the value in core.json)";
  Change ch{c.name, "updated", "core.json applied in place", manifest_diff(before, after)};
  const std::string b = c.broker.is_null() ? "" : c.broker.dump();
  if(b != r.broker_text) ch.detail = "core.json applied in place; its \"broker\" change waits for this core's next start (disable, then enable; the host runs on)";
  for(const std::string &l : lim.loosened) ch.detail += "; LOOSER " + l;
  for(const std::string &u : unknown_core_settings(after)) ch.detail += "; not a setting: " + u;
  r.trader->update_config(c.cfg);
  r.manifest_text = c.manifest_text;
  write_atomic(fs::path(c.folder) / "core.applied.json", c.manifest_text, nullptr);
  changes.push_back(ch);
  return "";
}

bool CoreHost::start(const CoreInfo &c, std::string &why) {
  std::unique_ptr<Running> r(new Running);
  r->name = c.name;
  r->shared = shared_;
  r->manifest_text = c.manifest_text;
  fs::path jpath = fs::path(c.folder) / "journal.jsonl";
  std::error_code ec;
  bool resume = fs::exists(jpath) && fs::file_size(jpath, ec) > 0;
  Recovered rec;
  if(resume) {
    std::string err;
    if(!recover_journal(jpath.string(), rec, &err)) {
      why = "journal does not recover: " + err;
      return false;
    }
    // A new core stopped hard before its first snapshot has none to compare with: its books come from its fills
    if(!rec.mismatches.empty()) {
      why = "journal recovery check failed: " + rec.check_json().dump();
      return false;
    }
  }
  r->journal.reset(new std::ofstream(jpath.string(), std::ios::app));
  if(!*r->journal) {
    why = "cannot write " + jpath.string();
    return false;
  }
  *r->journal << std::unitbuf;   // every line reaches the file at once (recovery reads it)
  SessionConfig cfg = base_;
  cfg.starting_cash = c.cfg.starting_cash;
  cfg.account_type = c.cfg.account_type;
  r->started = clock_();
  if(!c.broker.is_null()) {     // a broker core: its orders go to the venue, never to the fill simulator
    r->venue = make_venue(c.name, c.folder, c.broker, why);
    if(!r->venue) return false;
    r->broker_text = c.broker.dump();
  }
  r->session.reset(new Session(cfg, *r->journal, r->started));
  if(resume) r->session->restore(rec.ledger, rec.working, rec.next_order_id, rec.check_json());
  if(r->venue) {
    r->session->set_router(r->venue.get());
    std::string bad;
    {
      std::lock_guard<std::mutex> g(r->session->mutex());
      bad = r->venue->start(*r->session);
    }
    if(!bad.empty()) {
      why = r->venue->venue() + ": " + bad;
      return false;
    }
  }
  r->trader.reset(new AiTrader(c.cfg, c.folder, prompt_));
  r->trader->attach(*r->session);
  r->queue.reset(new FanOut::Queue);
  Running *raw = r.get();
  {
    std::lock_guard<std::mutex> g(mu_);
    running_[c.name] = std::move(r);
  }
  raw->thread = std::thread([raw] { raw->session->run(*raw->queue); });
  why = resume ? "resumed from its journal" : "new account";
  return true;
}

void CoreHost::stop(Running &r) {
  r.queue->finish();   // the session takes what was fed to it, writes its final snapshot and returns
  if(r.thread.joinable()) r.thread.join();
}

void CoreHost::set_shared(const SessionConfig &base, const std::string &prompt) {
  std::lock_guard<std::mutex> scan(scan_mu_);
  base_.fees = base.fees;
  base_.max_quote_age_sec = base.max_quote_age_sec;
  base_.max_stock_age_sec = base.max_stock_age_sec;
  prompt_ = prompt;
  shared_++;
  std::vector<Running *> rs;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &kv : running_) rs.push_back(kv.second.get());
  }
  for(Running *r : rs) give_shared(*r);
}

bool CoreHost::give_shared(Running &r) {
  if(r.shared == shared_) return true;
  std::unique_lock<std::mutex> sl(r.session->mutex(), std::defer_lock);
  if(!lock_soon(sl)) return false;
  r.session->set_fees(base_.fees);
  r.session->set_max_quote_age(base_.max_quote_age_sec, base_.max_stock_age_sec);
  r.trader->set_prompt(prompt_);
  r.shared = shared_;
  return true;
}

std::vector<CoreHost::Change> CoreHost::rescan() {
  std::lock_guard<std::mutex> scan(scan_mu_);
  std::vector<Change> changes;
  std::map<std::string, CoreInfo> listed;
  std::map<std::string, Running *> run;
  for(CoreInfo &c : list_cores(root_)) listed[c.name] = c;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &kv : running_) run[kv.first] = kv.second.get();
  }
  auto refuse = [&](const std::string &name, const std::string &why) {   // said once until it changes
    if(refused_[name] != why) changes.push_back({name, "refused", why, J()});
    refused_[name] = why;
  };
  // The cores that run: edited, drained or stopped. Each is asked only when it is free: one busy in a model run is
  // looked at again at the next rescan, and the others do not wait for it
  std::vector<std::string> stop_now;
  for(auto &kv : run) {
    Running &r = *kv.second;
    give_shared(r);
    auto it = listed.find(kv.first);
    const bool gone = it == listed.end() || it->second.removed;
    if(!gone && !it->second.error.empty()) {   // a wrong edit: the core runs on with the settings it has
      if(r.refused_text != it->second.manifest_text) changes.push_back({kv.first, "refused", it->second.error + "; it runs on with its settings", J()});
      r.refused_text = it->second.manifest_text;
      refused_[kv.first] = it->second.error;
      continue;
    }
    if(gone || !it->second.enabled) {
      r.trader->stop_entries();
      if(flat(r)) {
        stop_now.push_back(kv.first);
        continue;
      }
      if(!r.draining) {
        std::unique_lock<std::mutex> sl(r.session->mutex(), std::defer_lock);
        if(!lock_soon(sl)) continue;
        sl.unlock();
        r.trader->set_draining(true);
        r.draining = true;
        if(flat(r)) stop_now.push_back(kv.first);   // only waiting entry orders, cancelled now
        else changes.push_back({kv.first, "draining", std::string(gone ? "removed" : "disabled") + ": no new entries; it stops when what it holds is closed", J()});
      }
      continue;
    }
    std::unique_lock<std::mutex> sl(r.session->mutex(), std::defer_lock);
    if(!lock_soon(sl)) continue;
    sl.unlock();
    if(r.manifest_text != it->second.manifest_text && r.refused_text != it->second.manifest_text) {
      std::string bad = apply_edit(r, it->second, changes);
      if(!bad.empty()) {
        r.refused_text = it->second.manifest_text;
        refused_[kv.first] = bad;
        changes.push_back({kv.first, "refused", bad + "; it runs on with its settings", J()});
      } else {
        r.refused_text.clear();
        refused_.erase(kv.first);
      }
    } else if(r.manifest_text == it->second.manifest_text) {
      r.refused_text.clear();
      refused_.erase(kv.first);
    }
    if(r.draining || r.trader->draining()) {   // enabled again
      r.trader->set_draining(false);
      if(r.draining) changes.push_back({kv.first, "resumed", "enabled again: it plans new entries", J()});
      r.draining = false;
    }
  }
  std::vector<std::unique_ptr<Running>> stopping;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(const std::string &n : stop_now) {
      stopping.push_back(std::move(running_[n]));
      running_.erase(n);
    }
  }
  for(auto &r : stopping) {
    stop(*r);
    auto it = listed.find(r->name);
    changes.push_back({r->name, "stopped", it == listed.end() || it->second.removed ? "removed" : "disabled", J()});
    run.erase(r->name);
  }
  // The cores that do not run: started, or a removed one moved out
  for(auto &kv : listed) {
    const CoreInfo &c = kv.second;
    if(run.count(kv.first)) continue;
    const bool wanted = c.enabled && !c.removed;
    if(wanted && !c.error.empty()) {
      refuse(kv.first, c.error);
      continue;
    }
    // Removed or disabled with something still held (a restart while it drained): it runs on, draining
    const bool drain = !wanted && c.error.empty() && holds_something(c);
    if(wanted || drain) {
      std::string why;
      if(start(c, why)) {
        refused_.erase(kv.first);
        changes.push_back({kv.first, "started", why, J()});
        if(drain) {
          std::lock_guard<std::mutex> g(mu_);
          Running &r = *running_[kv.first];
          r.trader->set_draining(true);
          r.draining = true;
          changes.push_back({kv.first, "draining", std::string(c.removed ? "removed" : "disabled") + ": no new entries; it stops when what it holds is closed", J()});
        }
        // An edit made while no host ran is on record too
        const fs::path applied = fs::path(c.folder) / "core.applied.json";
        const J before = J::parse(slurp(applied), nullptr, false), after = J::parse(c.manifest_text, nullptr, false);
        if(before.is_object() && before != after) {
          Change ch{kv.first, "updated", "core.json was edited while it did not run", manifest_diff(before, after)};
          if(check_core_manifest(before).empty())
            for(const std::string &l : limit_changes(before, after).loosened) ch.detail += "; LOOSER " + l;
          changes.push_back(ch);
        }
        if(before != after) write_atomic(applied, c.manifest_text, nullptr);
      } else {
        refuse(kv.first, why);
      }
      continue;
    }
    if(!c.removed) {
      if(!c.error.empty()) refuse(kv.first, c.error);
      else refused_.erase(kv.first);
      continue;
    }
    std::string to, why;
    if(core_move_removed(root_, kv.first, &to, &why)) {
      refused_.erase(kv.first);
      changes.push_back({kv.first, "removed", "moved to " + to, J()});
    } else {
      refuse(kv.first, why);
    }
  }
  for(auto it = refused_.begin(); it != refused_.end();)   // forget cores that are gone
    if(!listed.count(it->first)) it = refused_.erase(it);
    else ++it;
  for(const Change &c : changes) log(c);
  write_status();
  return changes;
}

void CoreHost::feed(const MarketRecord &r) {
  std::lock_guard<std::mutex> g(mu_);
  for(auto &kv : running_)
    if(!r.far || kv.second->far.count(r.underlying)) kv.second->queue->push(r);
}

std::map<std::string, FarRange> CoreHost::far_ranges(int common_max_days) {
  std::map<std::string, FarRange> all;
  const Date today = utc_to_eastern_date(clock_());
  std::lock_guard<std::mutex> scan(scan_mu_);
  std::vector<Running *> rs;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &kv : running_) rs.push_back(kv.second.get());
  }
  for(Running *r : rs) {
    std::map<std::string, FarRange> own;
    std::unique_lock<std::mutex> sl(r->session->mutex(), std::defer_lock);
    if(!lock_soon(sl)) {   // busy: what it had
      own = r->far;
    } else {
      const FarChain &f = r->trader->config().far;
      if(f.on)
        for(const std::string &u : r->trader->config().underlyings) {
          FarRange x;
          x.right = f.right;
          x.min_days = f.min_days;
          x.max_days = f.max_days;
          x.min_otm_pct = f.min_otm_pct;
          x.max_otm_pct = f.max_otm_pct;
          own[u] = x;
        }
      for(const PositionView &p : r->session->positions()) {
        if(p.qty == 0 || p.instrument.rfind("O:", 0) != 0) continue;
        const auto occ = parse_occ(p.instrument.substr(2));
        if(!occ) continue;
        const int days = static_cast<int>(days_from_civil(occ->expiry) - days_from_civil(today));
        if(days <= common_max_days) continue;
        FarRange x;   // its own expiration and strike, whatever far_chain says now
        x.right = occ->right == OptionRight::Put ? 'P' : 'C';
        x.min_days = x.max_days = days;
        x.min_otm_pct = x.max_otm_pct = 20;
        x.keep_lo = x.keep_hi = occ->strike_milli / 1000.0;
        const std::string u = default_contract(*occ).underlying;
        if(own.count(u)) own[u].add(x);
        else own[u] = x;
      }
    }
    for(const auto &kv : own) {
      if(all.count(kv.first)) all[kv.first].add(kv.second);
      else all[kv.first] = kv.second;
    }
    if(sl.owns_lock()) sl.unlock();
    std::lock_guard<std::mutex> g(mu_);
    r->far = own;
  }
  return all;
}

std::vector<std::string> CoreHost::underlyings() const {
  std::set<std::string> u;
  // What a core holds stays polled when its name leaves the core's list: its exits need the quotes
  for(const PositionView &p : held_positions()) {
    if(p.qty == 0 || p.instrument.size() < 3) continue;
    if(p.instrument.rfind("O:", 0) != 0) {
      if(p.instrument.rfind("S:", 0) == 0) u.insert(p.instrument.substr(2));
      continue;
    }
    if(auto occ = parse_occ(p.instrument.substr(2))) u.insert(default_contract(*occ).underlying);
  }
  std::lock_guard<std::mutex> g(mu_);
  for(const auto &kv : running_)
    for(const std::string &s : kv.second->trader->underlyings()) u.insert(s);
  return std::vector<std::string>(u.begin(), u.end());
}

std::vector<PositionView> CoreHost::held_positions() const {
  std::lock_guard<std::mutex> scan(scan_mu_);   // no core is stopped and freed while it is read below
  std::vector<Running *> rs;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(const auto &kv : running_) rs.push_back(kv.second.get());
  }
  // The feed (mu_) is never held while a session lock is waited for
  std::vector<PositionView> out;
  for(Running *r : rs) {
    std::unique_lock<std::mutex> sl(r->session->mutex(), std::defer_lock);
    if(!lock_soon(sl) && !r->have_positions) sl.lock();   // no earlier read yet: wait as before
    if(sl.owns_lock()) {
      r->positions = r->session->positions();
      r->have_positions = true;
    }
    out.insert(out.end(), r->positions.begin(), r->positions.end());
  }
  return out;
}

std::map<std::string, std::pair<double, double>> CoreHost::held_strikes(int max_days) const {
  std::map<std::string, std::pair<double, double>> out;
  for(const PositionView &p : held_positions()) {
    if(p.qty == 0 || p.instrument.rfind("O:", 0) != 0) continue;
    auto occ = parse_occ(p.instrument.substr(2));
    if(!occ) continue;
    if(days_from_civil(occ->expiry) - days_from_civil(utc_to_eastern_date(clock_())) > max_days) continue;
    std::string und = default_contract(*occ).underlying;
    double k = occ->strike_milli / 1000.0;
    auto it = out.find(und);
    if(it == out.end()) out[und] = {k, k};
    else it->second = {std::min(it->second.first, k), std::max(it->second.second, k)};
  }
  return out;
}

std::set<std::string> CoreHost::held_contracts() const {
  std::set<std::string> out;
  for(const PositionView &p : held_positions())
    if(p.qty != 0 && p.instrument.rfind("O:", 0) == 0) out.insert(p.instrument.substr(2));
  return out;
}

std::vector<std::string> CoreHost::running() const {
  std::vector<std::string> out;
  std::lock_guard<std::mutex> g(mu_);
  for(const auto &kv : running_) out.push_back(kv.first);
  return out;
}

std::size_t CoreHost::snapshot_all() {
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &kv : running_) kv.second->snapshot_due = true;
  }
  return snapshot_due();
}

std::size_t CoreHost::snapshot_due() {
  std::lock_guard<std::mutex> scan(scan_mu_);
  std::vector<Running *> rs;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &kv : running_)
      if(kv.second->snapshot_due) rs.push_back(kv.second.get());
  }
  std::size_t due = 0;
  for(Running *r : rs) {
    bool done = false;
    for(int i = 0; i < 50 && !(done = r->session->try_snapshot_now()); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if(done) r->snapshot_due = false;
    else due++;
  }
  return due;
}

void CoreHost::stop_all() {
  std::vector<std::unique_ptr<Running>> stopping;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &kv : running_) stopping.push_back(std::move(kv.second));
    running_.clear();
  }
  for(auto &r : stopping) {
    stop(*r);
    log({r->name, "stopped", "host stopping", J()});
  }
  if(!stopping.empty()) write_status("stopped");
}

void CoreHost::write_status(const std::string &state) {
  J s = {{"pid", static_cast<long>(::getpid())},
         {"time", eastern_iso(SimClock::system_wall()).substr(0, 19)},
         {"state", state},
         {"production", production_core(root_)},
         {"cores", J::array()}};
  {
    std::lock_guard<std::mutex> g(mu_);
    for(const auto &kv : running_) s["cores"].push_back({{"name", kv.first}, {"started", eastern_iso(kv.second->started).substr(0, 19)}, {"draining", kv.second->draining}});
  }
  for(const auto &kv : refused_) s["refused"][kv.first] = kv.second;
  write_atomic(fs::path(root_) / "host.json", s.dump(2) + "\n", nullptr);
}

}  // namespace ooa
