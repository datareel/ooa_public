// ----------------------------------------------------------- //
// C++ Header File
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
// Model cores: osa_prod's core registry (cpp/osa_cores) for OOA's AI options traders. Several cores run at the same
// time in one host process, and cores are added, removed, enabled, disabled, edited and promoted while it runs: no
// process is restarted (the owner, 2026-12-02).
//
// Layout (root = $OOA_DATA/cores):
//   root/registry.json        {"production": "NAME"}: which core is production (the others are candidates)
//   root/NAME/core.json       the core's manifest: a trader entry (ai_trader.h: model, underlyings, windows,
//                             every_min, max_cost_usd_per_day, starting_cash, account_type, limits) plus
//                             "enabled" and "description"; the name is the folder's
//   root/NAME/...             the core's own records (journal.jsonl, decisions.jsonl, costs.jsonl, runs.log,
//                             playbook.md, lessons.jsonl, context/, KILL): its own virtual account
//   root/_removed/NAME-<time> removed cores (moved after they stopped, never deleted)
//   root/NAME/core.applied.json  the settings the host last ran the core with (an edit made while no host ran is
//                             recorded against it)
//   root/host.json, host.log  the running host's state and its log of starts / stops / reloads
//   root/changes.jsonl        every change with its time, the core and each setting before and after
//
// The host (CoreHost) feeds one market data stream to every running core (each in its own Session on its own
// thread) and rescans the root: a new enabled core starts, a removed or disabled one stops once it holds nothing
// (until then it drains: no new entries, waiting entry orders cancelled, open entries managed to their exit; also
// after a restart), an edited core.json is applied to the running trader in place (AiTrader::update_config: no
// restart, open entries stay managed). An edit is checked first (core_manifest.h): one that is wrong, or that loosens
// a risk limit without stating it, is refused and the core runs on with its settings. Every change is in host.log and,
// with each setting before and after, in changes.jsonl. A core that starts with records from an earlier run gets its books back from
// its journal (recovery.h); entries opened before that are shown to its model as positions but their take profit /
// stop loss is not resumed. A core whose journal does not recover is not started (the reason is in host.log).
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_CORES_H
#define OOA_AGENTS_CORES_H

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "ai_trader.h"
#include "alpaca.h"
#include "nlohmann/json.hpp"
#include "trader_runner.h"
#include "venue.h"

namespace ooa {

struct CoreInfo {
  std::string name;
  std::string role = "candidate";   // production | candidate
  bool enabled = true;
  bool removed = false;             // marked for removal: the host stops it, then moves it to _removed
  std::string description;
  std::string folder;
  std::string manifest_text;        // core.json as read (a change means an edit)
  AiTraderConfig cfg;
  std::string error;                // the manifest does not parse
  nlohmann::json broker;            // core.json "broker": where its orders go (venue.h); null = the fill simulator
};

// Core names: letters, digits, '_' and '-', 1-64 characters, not starting with '_' or '-'
bool valid_core_name(const std::string &name);
// Every core under root (folders with a core.json), by name
std::vector<CoreInfo> list_cores(const std::string &root);
bool read_core(const std::string &root, const std::string &name, CoreInfo &out, std::string *error = nullptr);
std::string production_core(const std::string &root);

// Edits (each writes the file through a temporary + rename, so a running host never reads half a file)
// add: manifest = a trader entry (its "name" is replaced by NAME); fails when NAME exists
bool core_add(const std::string &root, const std::string &name, nlohmann::json manifest, std::string *error = nullptr);
bool core_set_enabled(const std::string &root, const std::string &name, bool enabled, std::string *error = nullptr);
// remove: marks the core ("removed": true in core.json; the production core cannot be removed: promote another
// first). A running host stops it and then moves its folder; with no host running, core_move_removed moves it now.
// Set settings of a core by their dotted names ({"limits.max_open_contracts", "20"}); the whole result is checked first
// and nothing is written when it is wrong. allow_looser: a person said yes to a looser risk limit. done: what changed.
bool core_set(const std::string &root, const std::string &name, const std::vector<std::pair<std::string, std::string>> &settings,
              bool allow_looser, nlohmann::json *done = nullptr, std::string *error = nullptr);
bool core_remove(const std::string &root, const std::string &name, std::string *error = nullptr);
// Move a removed core's folder to root/_removed/NAME-YYYYMMDD-HHMMSS (never while a host runs it, nor while its
// journal holds positions or working orders: the next host drains it first)
bool core_move_removed(const std::string &root, const std::string &name, std::string *moved_to = nullptr,
                       std::string *error = nullptr);
bool core_promote(const std::string &root, const std::string &name, std::string *error = nullptr);
// A preset: a trader entry of a traders file ({"traders": [...]}) by name
bool load_preset(const std::string &traders_file, const std::string &preset, nlohmann::json &out, std::string *error = nullptr);
std::vector<std::string> preset_names(const std::string &traders_file);

class CoreHost {
public:
  using Clock = std::function<Timestamp()>;
  // base: the session settings (fees, fills; live); prompt: the instructions; clock: the time a core's session starts
  CoreHost(std::string root, SessionConfig base, std::string prompt, Clock clock);
  ~CoreHost();

  struct Change {
    std::string core, action, detail;   // action: started | stopped | updated | refused | removed | draining | resumed
    nlohmann::json settings;            // updated: [{key, before, after}] (manifest_diff)
  };
  // Compare the root with the running cores and start / stop / update them (thread safe); the changes are also
  // written to host.log, and host.json is rewritten
  std::vector<Change> rescan();
  // New shared settings (fees, quote ages, the prompt) for every core, those that start later too. Each running core
  // takes them between two decisions: one busy in a model run at the next rescan after it (thread safe)
  void set_shared(const SessionConfig &base, const std::string &prompt);
  // Write a change of the host itself (its settings, a key) to host.log and changes.jsonl
  void log(const Change &c);
  // One market record to every running core (the feeder thread)
  void feed(const MarketRecord &r);
  // The underlyings the running cores trade (the poller's list)
  std::vector<std::string> underlyings() const;
  std::vector<std::string> running() const;
  // The strikes the running cores hold, by underlying: {lowest, highest} (the poller keeps them in its window). Only
  // contracts the common poll asks for: a far one (beyond max_days) would widen everybody's window
  std::map<std::string, std::pair<double, double>> held_strikes(int max_days = 100000) const;
  // The cores' far chains (core.json "far_chain", and every contract held beyond the common poll's max_days), by
  // underlying, for the poller; feed() gives each core the far quotes of its own names only
  std::map<std::string, FarRange> far_ranges(int common_max_days);
  // The contracts the running cores hold (compact OCC; the quote recorder keeps them every minute)
  std::set<std::string> held_contracts() const;
  // A snapshot line in every running core's journal (the books between closes: the website's account,
  // positions and equity read the last snapshot; live sessions otherwise write one only at the close). A core busy
  // in a model run (its session lock held) is not waited for: it is written by snapshot_due() once the run ends
  // (the books cannot change while it runs). Returns the cores still due.
  std::size_t snapshot_all();
  std::size_t snapshot_due();
  // Stop every core (each session writes its final snapshot)
  void stop_all();
  void write_status(const std::string &state = "running");

private:
  struct Running {
    std::string name, manifest_text;
    std::unique_ptr<std::ofstream> journal;
    std::unique_ptr<Venue> venue;        // before session: destroyed after it
    std::string broker_text;             // core.json "broker" as started (a change waits for the next start)
    std::unique_ptr<Session> session;
    std::unique_ptr<AiTrader> trader;
    std::unique_ptr<FanOut::Queue> queue;
    std::thread thread;
    Timestamp started = 0;
    // The core's positions at the last read that got its session lock (the host's main loop only): a core busy in a
    // model run holds the lock for the whole run, and its books cannot change meanwhile
    std::vector<PositionView> positions;
    bool have_positions = false;
    bool snapshot_due = false;
    std::string refused_text;            // the last edit that was refused (logged once until the file changes)
    bool draining = false;
    std::map<std::string, FarRange> far;   // its far chain by underlying (under mu_; the feeder reads it)
    int shared = 0;                      // the version of the shared settings it has
  };
  bool give_shared(Running &r);          // false: busy, asked again at the next rescan
  int shared_ = 0;
  // Nothing held and no order working: false too when the core is busy in a model run (asked again at the next rescan)
  static bool flat(Running &r);
  // A core that is not running and not wanted: does its journal still hold something (read again when it changes)
  bool holds_something(const CoreInfo &c);
  // "" when the edit was applied (or its broker change restarted the core), else why it was refused
  std::string apply_edit(Running &r, const CoreInfo &c, std::vector<Change> &changes);
  // Every running core's positions without blocking on a core busy in a model run (its last read is used)
  std::vector<PositionView> held_positions() const;
  bool start(const CoreInfo &c, std::string &why);
  static void stop(Running &r);

  std::string root_;
  SessionConfig base_;
  std::string prompt_;
  Clock clock_;
  mutable std::mutex mu_;        // running_
  mutable std::mutex scan_mu_;   // one rescan at a time; held while a Running is used outside mu_
  std::map<std::string, std::unique_ptr<Running>> running_;
  std::map<std::string, std::pair<std::string, bool>> held_;   // core -> its journal's size and time, holds something
  std::map<std::string, std::string> refused_;   // core -> why (logged once until it changes)
};

}  // namespace ooa

#endif  // OOA_AGENTS_CORES_H
