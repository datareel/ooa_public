// ----------------------------------------------------------- //
// C++ Header File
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
// Running AI traders: each in its own Session (its own virtual account) and folder <out>/<name>/ (journal.jsonl,
// decisions.jsonl, costs.jsonl, runs.log, playbook.md, lessons.jsonl, context/, KILL).
//
//   run_traders_replay   one after the other over the same recorded data (a fresh source each; the folder's
//                        journal, decisions, costs and runs log start afresh, the playbook and lessons carry over)
//   FanOut               one live source to several sessions: a reader thread copies every record to each
//                        trader's queue (each Session runs on its own thread)
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_TRADER_RUNNER_H
#define OOA_AGENTS_TRADER_RUNNER_H

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "ai_trader.h"

namespace ooa {

struct TraderRunResult {
  std::string name;
  bool ran = false;
  std::size_t events = 0;
  std::vector<std::string> violations;
};

// make_source: a fresh source per trader; base: the session settings (fees, fills); prompt: the instructions
std::vector<TraderRunResult> run_traders_replay(const std::vector<AiTraderConfig> &traders,
                                                const std::function<std::unique_ptr<MarketDataSource>()> &make_source,
                                                const SessionConfig &base, const std::string &out_dir, const std::string &prompt,
                                                Timestamp until = INT64_MAX);

class FanOut {
public:
  class Queue : public MarketDataSource {
  public:
    bool next(MarketRecord &out) override;
    std::string describe() const override { return "fanout"; }
    void push(const MarketRecord &r);
    void finish();

  private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<MarketRecord> q_;
    bool done_ = false;
  };
  FanOut(MarketDataSource &src, std::size_t n);
  ~FanOut();
  Queue &queue(std::size_t i) { return *queues_[i]; }
  void start();

private:
  MarketDataSource &src_;
  std::vector<std::unique_ptr<Queue>> queues_;
  std::thread reader_;
};

}  // namespace ooa

#endif  // OOA_AGENTS_TRADER_RUNNER_H
