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
// Market data for the virtual trader: one MarketRecord per option quote or underlying print, read in time order
// from a MarketDataSource.
//
//   CsvReplaySource   a CSV file (format below), rows in time order
//   SyntheticSource   a seeded random walk of an underlying and BSM-priced quotes for a strike/expiry grid:
//                     deterministic on every platform (own RNG and normal draws)
//   DbReplaySource    the DataReel chain store (store/chain_store.h)
//
// CSV format (header line required, '#' comment lines skipped):
//   time,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest
//   time:  as parse_time() (Eastern "2026-11-27T09:30:00", UTC "...Z", or integer ns)
//   kind:  O (option; symbol = OCC, either form) or U (underlying; symbol = ticker; price in last, bid/ask optional)
//   money: decimal dollars; sizes, volume, open_interest: integers, empty = unknown (-1)
// ----------------------------------------------------------- //
#ifndef OOA_MARKETDATA_MARKET_DATA_H
#define OOA_MARKETDATA_MARKET_DATA_H

#include <cstdint>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "event_queue.h"
#include "occ.h"
#include "types.h"

namespace ooa {

struct MarketRecord {
  enum class Kind : char { Option = 'O', Underlying = 'U' };
  Timestamp ts = 0;
  Kind kind = Kind::Option;
  OccSymbol contract;        // Option
  std::string underlying;    // Underlying: the ticker; Option: the contract's root
  Price bid = 0;
  Price ask = 0;
  Price last = 0;
  std::int64_t bid_size = -1;
  std::int64_t ask_size = -1;
  std::int64_t volume = -1;
  std::int64_t open_interest = -1;
  // Live sources only (not in the CSV): the last trade's size and its aggressor side against the quote at the
  // same snapshot: 'B' at or above the ask (a buyer lifted it), 'S' at or below the bid, 'M' between, 0 unknown
  std::int64_t last_size = -1;
  char aggressor = 0;
  // Live sources only (not in the CSV or the day stores; 12/22/2026): when the exchange made the quote (0: not known,
  // the record's time is used), and an underlying record's place in its poll (event_queue.h)
  Timestamp quote_ts = 0;
  UnderlyingQuote::Poll poll = UnderlyingQuote::Poll::None;
  // A quote of a core's far chain (12/23/2026; alpaca.h FarRange): only for the cores that asked for it
  bool far = false;

  QuoteUpdate quote() const;          // Option
  UnderlyingQuote underlying_quote() const;
  std::string csv() const;            // one CSV row (times as integer ns), the inverse of the CSV reader
};

const char *csv_header();

class MarketDataSource {
public:
  virtual ~MarketDataSource() = default;
  // The next record in time order; false at the end
  virtual bool next(MarketRecord &out) = 0;
  virtual std::string describe() const = 0;
  // A non-empty error() after next() returned false means the source failed (not just ended)
  const std::string &error() const { return error_; }

protected:
  std::string error_;
};

// Parse one CSV data row; false (and why) when malformed
bool parse_csv_record(const std::string &line, MarketRecord &out, std::string *why = nullptr);

class CsvReplaySource : public MarketDataSource {
public:
  explicit CsvReplaySource(const std::string &path);
  bool next(MarketRecord &out) override;
  std::string describe() const override { return "csv:" + path_; }

private:
  std::string path_;
  std::ifstream in_;
  bool header_seen_ = false;
  long line_no_ = 0;
  Timestamp last_ts_ = INT64_MIN;
};

// A deterministic 64-bit generator and normal draws (std::normal_distribution differs between standard
// libraries, so it is not used)
class SplitMix64 {
public:
  explicit SplitMix64(std::uint64_t seed) : s_(seed) {}
  std::uint64_t next();
  double uniform();   // (0, 1)
  double normal();    // standard normal, Box-Muller

private:
  std::uint64_t s_;
  bool has_spare_ = false;
  double spare_ = 0;
};

struct SyntheticConfig {
  std::string underlying = "SYN";
  double spot = 100.0;
  double vol = 0.30;           // the walk's volatility, and the quotes' pricing vol
  double drift = 0.0;          // annual
  double r = 0.04;
  std::vector<double> strikes = {90, 95, 100, 105, 110};
  std::vector<Date> expiries;  // option expirations (PM settled)
  Date start;                  // first session date
  int days = 5;                // trading days (weekdays) to generate
  int steps_per_day = 13;      // quotes per session: every 30 minutes from 9:30 to 16:00
  Price half_spread_min = 100; // $0.01
  double half_spread_pct = 0.02;   // of the option price
  std::int64_t size = 50;
  std::int64_t open_interest = 1000;
  std::uint64_t seed = 1;
  // Each day's option flow leans one way (calls 4x, puts 4x, or even), drawn from its own seeded generator (the
  // price path does not change): something for the options-flow strategies to read
  bool skew_flow = true;
};

class SyntheticSource : public MarketDataSource {
public:
  explicit SyntheticSource(SyntheticConfig cfg);
  bool next(MarketRecord &out) override;
  std::string describe() const override;

private:
  void fill_step();
  SyntheticConfig cfg_;
  SplitMix64 rng_;
  double spot_;
  int day_ = 0, step_ = 0;
  Date date_;
  std::vector<MarketRecord> pending_;
  std::size_t pos_ = 0;
  std::int64_t volume_ = 0;
  SplitMix64 flow_rng_{0};
  int call_mult_ = 1, put_mult_ = 1;
};

// Records held in memory (tests, strategies, recorded live sessions); sorted by time (stable) on construction
class VectorSource : public MarketDataSource {
public:
  explicit VectorSource(std::vector<MarketRecord> rows);
  bool next(MarketRecord &out) override;
  std::string describe() const override { return "memory"; }

private:
  std::vector<MarketRecord> rows_;
  std::size_t pos_ = 0;
};

// Read every record of a source into the event queue's form, for tests and small runs
std::vector<MarketRecord> read_all(MarketDataSource &src);

}  // namespace ooa

#endif  // OOA_MARKETDATA_MARKET_DATA_H
