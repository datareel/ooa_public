// ----------------------------------------------------------- //
// C++ Header File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/03/2026
// Date Last Modified: 12/03/2026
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
// Unusual options activity, passed back to OSA (the owner, 12/03/2026: "OOA needs to pass all unusual options
// activity for a ticker back to OSA, like heavy call volume"). The live cores host shows every polled record to an
// ActivityTracker; every few seconds it writes, beside the shared options feed (docs/shared_options_feed.md):
//
//   <dir>/activity/<YYYY-MM-DD ET>/<SYM>.json   the ticker's activity: call / put volume and ratio, near expiry
//                                               (7 days) volumes, OTM call / put volume, the share bought at the
//                                               ask, its flags, and the unusual contracts (25 at most)
//   <dir>/activity_latest.json                  every ticker's summary and flags, the most unusual first
//
// A contract is unusual when its volume is at least 100 and any of: volume above open interest (new positions
// opened today), volume at least 5x the ticker's median contract volume and at least 500, or at least 200 contracts
// traded in the last 5 minutes (a burst). Its last trade's side (at the ask: bought, at the bid: sold) is kept.
// Ticker flags: heavy_call_volume / heavy_put_volume (3x the other side, 500+), call_buying_at_ask /
// put_buying_at_ask (most unusual call / put volume bought at the ask), otm_call_buying (OTM calls 60%+ of the
// call volume, bought at the ask: the "uncovered call" pattern), near_expiry_calls / near_expiry_puts (7 days or less,
// 3x the other side), volume_over_open_interest (unusual contracts opening new positions).
// Rules-based reads of public quotes, not advice.
// ----------------------------------------------------------- //
#ifndef OOA_MARKETDATA_OPTIONS_ACTIVITY_H
#define OOA_MARKETDATA_OPTIONS_ACTIVITY_H

#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "market_data.h"
#include "nlohmann/json.hpp"

namespace ooa {

class ActivityTracker {
public:
  // Every record the poller produced (thread safe)
  void observe(const MarketRecord &r);
  // The activity of every ticker seen today, as written (tests read it); now: the wall clock
  nlohmann::json snapshot(Timestamp now);
  // Write the files under dir (temporary file + rename); false when nothing new since the last write
  bool write(const std::string &dir, Timestamp now);

private:
  struct Contract {
    MarketRecord last;
    std::deque<std::pair<Timestamp, std::int64_t>> volume_history;   // (time, volume), the last 10 minutes
  };
  std::mutex mu_;
  std::map<std::string, std::map<std::string, Contract>> by_ticker_;   // ticker -> compact OCC -> contract
  std::map<std::string, double> spot_;
  std::string day_;
  Timestamp day_of_ts_ = INT64_MIN;   // the last record time and its day
  std::string day_of_;
  Timestamp last_record_ = 0, last_written_ = 0;
};

}  // namespace ooa

#endif  // OOA_MARKETDATA_OPTIONS_ACTIVITY_H
