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
// Alpaca market data (read only) for live paper trading: OPRA option snapshots and the underlying's latest trade,
// polled on a DataReel ThreadPool worker over DataReel's HTTPS client (gxsHTTPClient), pushed to the session as
// MarketRecords. Modeled on osa_prod's alpaca_contracts / options_flow snapshots() (same endpoints and query).
//
//   GET https://data.alpaca.markets/v1beta1/options/snapshots/<UNDERLYING>?feed=<feed>&limit=1000
//       &expiration_date_lte=<today + max_days>[&page_token=...]
//   GET https://data.alpaca.markets/v2/stocks/<TICKER>/snapshot        (the underlying's latest trade)
//
// Keys come from the environment (APCA_API_KEY_ID / APCA_API_SECRET_KEY, as a secrets loader such as
// drsecrets.sh sets them), else OOA's encrypted key store (the alpaca record; keys/key_source.h); they are sent as request headers and never logged, printed or written (errors are redacted).
// Each record's time is when the poll received it (the session clock is the wall clock in live mode).
// Aggressor side: each snapshot's latest trade against its latest quote ('B' at or above the ask, 'S' at or below
// the bid, 'M' between): an approximation, since the quote is the latest one rather than the quote at the trade.
// Open interest: Alpaca's snapshots carry none; load_open_interest() reads it from a JSON file (oi_import.h).
// ----------------------------------------------------------- //
#ifndef OOA_MARKETDATA_ALPACA_H
#define OOA_MARKETDATA_ALPACA_H

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "market_data.h"
#include "nlohmann/json.hpp"

namespace ooa {

// HTTP GET: returns the HTTP status (0 on a transport error, with why), the body in `body`
using HttpGet = std::function<int(const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers,
                                  std::string &body, std::string &why)>;
HttpGet datareel_https_get(int timeout_sec = 10);

struct AlpacaConfig {
  std::vector<std::string> underlyings;
  std::string feed = "indicative";   // indicative (free) or opra (subscription)
  int max_days = 30;                 // expirations within this many days
  int poll_seconds = 15;
  int max_polls = 0;                 // stop after this many polls (0 = until stopped)
  int max_pages = 10;
  std::string key_env = "APCA_API_KEY_ID";
  std::string secret_env = "APCA_API_SECRET_KEY";
  // OSA's live minute bar feed (osa_data/market/feed/<YYYY-MM-DD>/bars.jsonl, US Eastern day folders): when set, an
  // underlying's price is its latest bar close there (no more than bar_max_age_sec old) instead of an Alpaca stock
  // snapshot, so OOA does not poll a stock price OSA already streams (personal 12/03: no duplicate data feeds).
  std::string osa_bars_dir;
  int bar_max_age_sec = 180;
  // The shared options feed (personal 12/03: one live options fetcher for OOA and OSA): when set, every poll writes each
  // underlying's option snapshots, as Alpaca sent them (the "snapshots" objects of all pages merged), to
  // <shared_dir>/<YYYY-MM-DD ET>/<SYM>.json (temporary file + rename), and <shared_dir>/latest.json lists each
  // underlying's last write. Day folders older than shared_keep_days are removed. See docs/shared_options_feed.md.
  std::string shared_dir;
  int shared_keep_days = 5;
  // Fewer calls (personal 12/03: "keep the data calls to a min"):
  // strike_pct: option snapshots only for strikes within +/- this percent of the underlying's price this poll
  // (strike_price_gte / strike_price_lte, so the window moves with the market); 0, or no price for the name this
  // poll, asks for every strike as before. The AI context shows about +/- 6 strikes; 15% covers normal spreads and
  // condor wings on SPY and QQQ.
  double strike_pct = 15.0;
  // stock_batch: the names OSA's bar feed does not stream get their price from one multi-symbol stock snapshot call
  // (GET /v2/stocks/snapshots?symbols=A,B,...) per this many names, not one call per name
  int stock_batch = 100;
  // Requested names (other programs' requests/*.txt, for OSA's unusual options activity; not a core's own name): polled
  // once every request_poll_seconds instead of every poll (240: a poll inside the activity's 5 minute burst window),
  // with every strike when request_strike_pct is 0 (the activity flags read the OTM calls and the whole chain's call /
  // put volume). A core's own name keeps poll_seconds and strike_pct.
  int request_poll_seconds = 240;
  double request_strike_pct = 0;
};

// The strike window of an underlying price (dollars) and percent: {gte, lte} rounded outward to the cent;
// {0, 0} when there is none (no price or pct <= 0)
std::pair<double, double> strike_window(double spot, double pct);

// Parse one options snapshot page into records stamped `now` (aggressor tagged); next_page_token when present
bool parse_option_snapshots(const std::string &body, Timestamp now, std::vector<MarketRecord> &out,
                            std::string *next_page_token, std::string *error = nullptr);
// The same from a parsed page (the poller parses each page once and also moves its snapshots into the shared feed)
bool parse_option_snapshots_doc(const nlohmann::json &page, Timestamp now, std::vector<MarketRecord> &out,
                            std::string *next_page_token, std::string *error = nullptr);
// Parse a stock snapshot into an underlying record (latest trade price, else the quote's mid)
bool parse_stock_snapshot(const std::string &body, const std::string &ticker, Timestamp now, MarketRecord &out,
                          std::string *error = nullptr);
bool parse_stock_snapshot_doc(const nlohmann::json &snapshot, const std::string &ticker, Timestamp now, MarketRecord &out,
                          std::string *error = nullptr);
char aggressor_side(Price trade, Price bid, Price ask);

// True when both keys are in the environment (their values are never returned)
bool alpaca_keys_present(const AlpacaConfig &cfg);

class AlpacaLiveSource : public MarketDataSource {
public:
  // get: the HTTP client (datareel_https_get() for real; tests pass canned answers); clock: the wall clock
  AlpacaLiveSource(AlpacaConfig cfg, HttpGet get, std::function<Timestamp()> clock);
  ~AlpacaLiveSource() override;
  void start();   // the poller on a ThreadPool worker
  void stop();    // next() then returns false once the inbox is empty
  bool next(MarketRecord &out) override;
  std::string describe() const override { return "alpaca:" + cfg_.feed; }

  void set_open_interest(std::map<std::string, std::int64_t> oi) {   // by compact OCC; thread safe (the poller reads it)
    std::lock_guard<std::mutex> g(oi_mu_);
    oi_ = std::move(oi);
  }
  // Strikes that must stay in the window whatever the price does: the cores' open positions, by underlying
  // ({lowest strike, highest strike}), so a held leg keeps its quote, its mark and its exits (thread safe)
  void set_keep_strikes(std::map<std::string, std::pair<double, double>> keep) {
    std::lock_guard<std::mutex> g(oi_mu_);
    keep_strikes_ = std::move(keep);
  }
  // The requested names among the underlyings (polled on the slower request cycle; thread safe)
  void set_requested(std::set<std::string> r) {
    std::lock_guard<std::mutex> g(oi_mu_);
    requested_ = std::move(r);
  }
  int skipped_requested() const { return skipped_requested_; }
  // Change the polled underlyings while running (model cores added / removed); takes effect at the next poll
  void set_underlyings(std::vector<std::string> u);
  std::vector<std::string> underlyings() const;
  void set_recorder(std::function<void(const MarketRecord &)> r) { recorder_ = std::move(r); }
  int polls() const { return polls_; }
  int errors() const { return errors_; }
  std::string last_error() const;

  // One poll of every underlying (the poller's body; public for tests)
  std::vector<MarketRecord> poll_once();

private:
  void loop();
  std::string redact(std::string s) const;
  AlpacaConfig cfg_;
  HttpGet get_;
  std::function<Timestamp()> clock_;
  std::map<std::string, std::int64_t> oi_;
  std::map<std::string, std::pair<double, double>> keep_strikes_;
  std::set<std::string> requested_;
  std::map<std::string, std::int64_t> requested_polled_;   // the poller thread only: last poll (Unix s)
  std::atomic<int> skipped_requested_{0};
  std::mutex oi_mu_;
  // OSA bar feed: the day file being read, how far, and each symbol's latest bar (start time, close)
  bool osa_price(const std::string &u, Timestamp now, MarketRecord &out);
  std::string bars_day_;
  std::uint64_t bars_offset_ = 0;
  Timestamp bars_read_at_ = -1;   // the poll time the file was last read
  std::map<std::string, std::pair<std::int64_t, double>> bars_;
  int from_osa_ = 0;
  void share(const std::string &u, Timestamp now, nlohmann::json snapshots, int pages, double spot,
             std::pair<double, double> window, double pct, bool requested);
  void share_latest(Timestamp now);
  std::atomic<int> stock_calls_{0}, option_calls_{0};
public:
  // HTTP calls made, by kind (stock snapshots, option snapshot pages), since the start
  int stock_calls() const { return stock_calls_; }
  int option_calls() const { return option_calls_; }
private:
  std::map<std::string, std::int64_t> shared_latest_;
  std::string shared_day_;
public:
  int prices_from_osa() const { return from_osa_; }
private:
  std::function<void(const MarketRecord &)> recorder_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::deque<MarketRecord> inbox_;
  std::atomic<bool> stopping_{false};
  std::atomic<bool> done_{false};
  std::atomic<int> polls_{0}, errors_{0};
  std::string last_error_;
  std::string key_, secret_;
  Timestamp last_ts_ = 0;
  struct Pool;
  std::unique_ptr<Pool> pool_;
};

}  // namespace ooa

#endif  // OOA_MARKETDATA_ALPACA_H
