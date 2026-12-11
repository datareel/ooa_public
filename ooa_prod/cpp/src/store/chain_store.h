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
// ChainStore: option quotes and underlying prints on DataReel 7.5.2, in a folder:
//
//   quotes.gxd        gxDatabase: one fixed-size record per MarketRecord
//   by_contract.btx   gxBtree: (symbol, time, seq) -> record address; symbol = the padded 21-character OCC id, or
//                     "=" + ticker for an underlying (so the two never collide and tickers sort apart)
//   by_time.btx       gxBtree: (time, seq) -> record address, for replay in time order
//
// seq is the insertion count, so records with the same time replay in the order they were imported.
// import_source() is the chain importer (any MarketDataSource -> store); DbReplaySource reads it back in time order.
// ----------------------------------------------------------- //
#ifndef OOA_STORE_CHAIN_STORE_H
#define OOA_STORE_CHAIN_STORE_H

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "market_data.h"

namespace ooa {

class ChainStore {
public:
  ChainStore();
  ~ChainStore();
  ChainStore(const ChainStore &) = delete;
  ChainStore &operator=(const ChainStore &) = delete;

  // Open the folder's store, creating it (and the folder) when create is true and it does not exist
  bool open(const std::string &dir, bool create, std::string *error = nullptr);
  void close();
  bool is_open() const;

  bool put(const MarketRecord &r);
  std::int64_t count() const;

  // The latest record at or before `at`
  std::optional<MarketRecord> quote_at(const OccSymbol &contract, Timestamp at);
  std::optional<MarketRecord> underlying_at(const std::string &ticker, Timestamp at);
  // The latest quote at or before `at` of every contract of an underlying (root == ticker), in OCC order
  std::vector<MarketRecord> chain_at(const std::string &ticker, Timestamp at);
  // Every record with from <= time <= to, in time (then import) order
  std::vector<MarketRecord> range(Timestamp from, Timestamp to);
  // The first and last record times (false when empty)
  bool time_span(Timestamp &first, Timestamp &last);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Import every record of a source; returns the number imported (-1 on a source or store error, with why)
std::int64_t import_source(MarketDataSource &src, ChainStore &store, std::string *error = nullptr);

class DbReplaySource : public MarketDataSource {
public:
  DbReplaySource(ChainStore &store, Timestamp from = INT64_MIN, Timestamp to = INT64_MAX);
  bool next(MarketRecord &out) override;
  std::string describe() const override { return "db"; }

private:
  std::vector<MarketRecord> rows_;
  std::size_t pos_ = 0;
};

}  // namespace ooa

#endif  // OOA_STORE_CHAIN_STORE_H
