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
// Running AI traders (see trader_runner.h).
// ----------------------------------------------------------- //
#include "trader_runner.h"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace ooa {

std::vector<TraderRunResult> run_traders_replay(const std::vector<AiTraderConfig> &traders,
                                                const std::function<std::unique_ptr<MarketDataSource>()> &make_source,
                                                const SessionConfig &base, const std::string &out_dir, const std::string &prompt,
                                                Timestamp until) {
  std::vector<TraderRunResult> out;
  for(const AiTraderConfig &t : traders) {
    TraderRunResult r;
    r.name = t.name;
    if(!t.enabled) {
      out.push_back(r);
      continue;
    }
    fs::path folder = fs::path(out_dir) / t.name;
    std::error_code ec;
    fs::create_directories(folder, ec);
    // A replay starts the run's records afresh (the playbook and lessons carry over: what the trader learned)
    for(const char *f : {"decisions.jsonl", "costs.jsonl", "runs.log"}) fs::remove(folder / f, ec);
    fs::remove_all(folder / "context", ec);
    std::unique_ptr<MarketDataSource> src = make_source();
    MarketRecord first;
    if(!src || !src->next(first)) {
      out.push_back(r);
      continue;
    }
    src = make_source();   // forward only: start again for the session
    SessionConfig cfg = base;
    cfg.starting_cash = t.starting_cash;
    cfg.account_type = t.account_type;
    std::ofstream journal((folder / "journal.jsonl").string(), std::ios::trunc);
    Session s(cfg, journal, first.ts);
    AiTrader trader(t, folder.string(), prompt);
    trader.attach(s);
    s.run(*src, until);
    r.ran = true;
    r.events = s.events_run();
    r.violations = s.violations();
    out.push_back(r);
  }
  return out;
}

void FanOut::Queue::push(const MarketRecord &r) {
  bool was_empty;
  {
    std::lock_guard<std::mutex> g(mu_);
    was_empty = q_.empty();
    q_.push_back(r);
  }
  // One reader, which waits only on an empty queue: wake it on the first record, not on every one
  if(was_empty) cv_.notify_one();
}

void FanOut::Queue::finish() {
  {
    std::lock_guard<std::mutex> g(mu_);
    done_ = true;
  }
  cv_.notify_all();
}

bool FanOut::Queue::next(MarketRecord &out) {
  std::unique_lock<std::mutex> lk(mu_);
  cv_.wait(lk, [&] { return !q_.empty() || done_; });
  if(q_.empty()) return false;
  out = q_.front();
  q_.pop_front();
  return true;
}

FanOut::FanOut(MarketDataSource &src, std::size_t n) : src_(src) {
  for(std::size_t i = 0; i < n; i++) queues_.emplace_back(new Queue);
}

void FanOut::start() {
  reader_ = std::thread([this] {
    MarketRecord r;
    while(src_.next(r))
      for(auto &q : queues_) q->push(r);
    for(auto &q : queues_) q->finish();
  });
}

FanOut::~FanOut() {
  if(reader_.joinable()) reader_.join();
}

}  // namespace ooa
