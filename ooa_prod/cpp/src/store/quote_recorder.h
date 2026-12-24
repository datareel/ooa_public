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
// The live quote recorder (the owner, 12/03/2026): one sample a minute of what the AI cores trade from, kept in
// a DataReel chain store per US Eastern day (<dir>/<YYYY-MM-DD>/, chain_store.h: gxDatabase + gxBtree), so a
// real day can be replayed (`ooa cores host --data db:<dir>/<day>`) and the validation can look at what the
// chain did. Each minute it writes:
//   - the latest price of every polled underlying
//   - of each underlying's first `expiries` expirations within `max_days`, the `strikes_each_side` strikes on each
//     side of the price, calls and puts
//   - every contract the cores hold, wherever it is
// DRCM's flat file list excludes db/: automate/ooa_db_backup.sh replicates it (docs/manager.md). Each node keeps its own `keep_days` (90) and stops writing
// when the disk has less than `min_free_gb` (50) free.
// ----------------------------------------------------------- //
#ifndef OOA_STORE_QUOTE_RECORDER_H
#define OOA_STORE_QUOTE_RECORDER_H

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "chain_store.h"
#include "market_data.h"

namespace ooa {

struct RecorderConfig {
  std::string dir;               // <data>/db
  int keep_days = 90;
  double min_free_gb = 50;
  int expiries = 4;
  int max_days = 45;
  int strikes_each_side = 8;
  int every_sec = 60;
};

class QuoteRecorder {
public:
  explicit QuoteRecorder(RecorderConfig cfg);
  // While it runs, from the thread that calls flush(): how long days are kept, the free space it leaves
  void set_keep(int keep_days, double min_free_gb) {
    cfg_.keep_days = keep_days;
    cfg_.min_free_gb = min_free_gb;
  }
  ~QuoteRecorder();
  // Every record the poller produced (thread safe; the feeder thread)
  void observe(const MarketRecord &r);
  // Write a sample when every_sec passed (the host's main loop): held = compact OCC of the contracts the cores hold.
  // Returns the rows written (0: not yet time, nothing new, or the disk guard); why = the last skip reason
  int flush(Timestamp now, const std::set<std::string> &held);
  std::int64_t rows_written() const { return rows_; }
  const std::string &last_note() const { return note_; }

private:
  bool open_day(const std::string &day);
  void prune(const std::string &today);
  RecorderConfig cfg_;
  std::mutex mu_;
  std::map<std::string, MarketRecord> latest_;   // compact OCC or "=TICKER" -> latest record
  std::map<std::string, double> spot_;
  Timestamp last_flush_ = 0, last_seen_ = 0, flushed_seen_ = 0;
  std::string day_;
  std::unique_ptr<ChainStore> store_;
  std::int64_t rows_ = 0;
  std::string note_;
};

}  // namespace ooa

#endif  // OOA_STORE_QUOTE_RECORDER_H
