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
  out.enabled = j.value("enabled", true);
  out.removed = j.value("removed", false);
  out.description = j.value("description", std::string());
  if(j.contains("broker") && !j["broker"].is_null()) {
    out.broker = j["broker"];
    if(!out.broker.is_object()) out.error = "core.json \"broker\" must be an object";
  }
  out.cfg = trader_config_from_json(j);
  out.cfg.name = name;
  out.cfg.enabled = out.enabled;
  if(out.cfg.underlyings.empty() && out.error.empty()) out.error = "core.json has no underlyings";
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
  AiTraderConfig check = trader_config_from_json(manifest);
  if(check.underlyings.empty()) return set_error(error, "a core needs underlyings");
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
}

bool CoreHost::start(const CoreInfo &c, std::string &why) {
  std::unique_ptr<Running> r(new Running);
  r->name = c.name;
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
    if(!rec.ok()) {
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

std::vector<CoreHost::Change> CoreHost::rescan() {
  std::lock_guard<std::mutex> scan(scan_mu_);
  std::vector<Change> changes;
  std::map<std::string, CoreInfo> wanted;
  std::set<std::string> listed;
  std::vector<std::string> removed;
  for(CoreInfo &c : list_cores(root_)) {
    listed.insert(c.name);
    if(c.removed) {
      removed.push_back(c.name);
      continue;
    }
    if(!c.error.empty()) {
      if(refused_[c.name] != c.error) changes.push_back({c.name, "refused", c.error});
      refused_[c.name] = c.error;
      continue;
    }
    if(c.enabled) wanted[c.name] = c;
  }
  for(auto it = refused_.begin(); it != refused_.end();)   // forget cores that are fixed or gone
    if(!listed.count(it->first) || wanted.count(it->first)) it = refused_.erase(it);
    else ++it;
  // Stop the cores that were removed or disabled
  std::vector<std::unique_ptr<Running>> stopping;
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto it = running_.begin(); it != running_.end();)
      if(!wanted.count(it->first)) {
        stopping.push_back(std::move(it->second));
        it = running_.erase(it);
      } else {
        ++it;
      }
  }
  for(auto &r : stopping) {
    stop(*r);
    bool gone = !listed.count(r->name) || std::find(removed.begin(), removed.end(), r->name) != removed.end();
    changes.push_back({r->name, "stopped", gone ? "removed" : "disabled"});
  }
  // Removed cores are moved out once they stopped
  for(const std::string &n : removed) {
    std::string to, why;
    if(core_move_removed(root_, n, &to, &why)) changes.push_back({n, "removed", "moved to " + to});
    else changes.push_back({n, "refused", why});
  }
  // Update edited cores in place, start new ones
  for(auto &kv : wanted) {
    Running *r = nullptr;
    {
      std::lock_guard<std::mutex> g(mu_);
      auto it = running_.find(kv.first);
      if(it != running_.end()) r = it->second.get();
    }
    if(r) {
      if(r->manifest_text != kv.second.manifest_text) {
        r->trader->update_config(kv.second.cfg);
        r->manifest_text = kv.second.manifest_text;
        std::string b = kv.second.broker.is_null() ? "" : kv.second.broker.dump();
        changes.push_back({kv.first, "updated", b != r->broker_text
                                                    ? "core.json applied in place; its \"broker\" change waits for the next start (disable, then enable)"
                                                    : "core.json applied in place"});
      }
      continue;
    }
    std::string why;
    if(start(kv.second, why)) {
      refused_.erase(kv.first);
      changes.push_back({kv.first, "started", why});
    } else if(refused_[kv.first] != why) {
      refused_[kv.first] = why;
      changes.push_back({kv.first, "refused", why});
    }
  }
  for(const Change &c : changes) log(c);
  write_status();
  return changes;
}

void CoreHost::feed(const MarketRecord &r) {
  std::lock_guard<std::mutex> g(mu_);
  for(auto &kv : running_) kv.second->queue->push(r);
}

std::vector<std::string> CoreHost::underlyings() const {
  std::set<std::string> u;
  std::lock_guard<std::mutex> g(mu_);
  for(const auto &kv : running_)
    for(const std::string &s : kv.second->trader->underlyings()) u.insert(s);
  return std::vector<std::string>(u.begin(), u.end());
}

namespace {
// A session's lock when it is free within ~50 ms: a session holds it for microseconds per market record, but for the
// whole of a model run (seconds to minutes), which the host's main loop must not wait out
bool lock_soon(std::unique_lock<std::mutex> &l) {
  for(int i = 0; i < 50; i++) {
    if(l.try_lock()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}
}  // namespace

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

std::map<std::string, std::pair<double, double>> CoreHost::held_strikes() const {
  std::map<std::string, std::pair<double, double>> out;
  for(const PositionView &p : held_positions()) {
    if(p.qty == 0 || p.instrument.rfind("O:", 0) != 0) continue;
    auto occ = parse_occ(p.instrument.substr(2));
    if(!occ) continue;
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
    log({r->name, "stopped", "host stopping"});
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
    for(const auto &kv : running_) s["cores"].push_back({{"name", kv.first}, {"started", eastern_iso(kv.second->started).substr(0, 19)}});
  }
  for(const auto &kv : refused_) s["refused"][kv.first] = kv.second;
  write_atomic(fs::path(root_) / "host.json", s.dump(2) + "\n", nullptr);
}

}  // namespace ooa
