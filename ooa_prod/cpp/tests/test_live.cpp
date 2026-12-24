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
// Phase 4, offline: Alpaca snapshot parsing and the polling source (canned HTTP answers), open interest import,
// a live-clock session fed by the poller, the HTTP JSON API (router and a real loopback socket), and restart
// recovery from a journal. The one network test runs only when the Alpaca keys are in the environment.
// ----------------------------------------------------------- //
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>

#include <cmath>

#include "alpaca.h"
#include "calendar.h"
#include "gxdlcode.h"
#include "gxsocket.h"
#include "http_api.h"
#include "key_source.h"
#include "oi_import.h"
#include "options_activity.h"
#include "recovery.h"
#include "scenario.h"
#include "strategies.h"
#include "test_main.h"

using namespace scen;

#define CHECK_MONEY(a, s) CHECK_EQ(money_text(a), std::string(s))

namespace {

const char *kPage1 = R"({"snapshots": {
  "XYZ261218C00100000": {"latestQuote": {"ap": 2.10, "as": 12, "bp": 2.00, "bs": 7, "t": "2026-12-14T15:00:00Z"},
                         "latestTrade": {"p": 2.10, "s": 3, "t": "2026-12-14T14:59:00Z"}, "dailyBar": {"v": 512}},
  "XYZ261218P00095000": {"latestQuote": {"ap": 0.45, "as": 5, "bp": 0.40, "bs": 9},
                         "latestTrade": {"p": 0.40, "s": 1}, "dailyBar": {"v": 40}}
 }, "next_page_token": "abc"})";
const char *kPage2 = R"({"snapshots": {
  "XYZ261218C00105000": {"latestQuote": {"ap": 0.90, "as": 10, "bp": 0.95, "bs": 10},
                         "latestTrade": {"p": 0.92, "s": 2}}
 }, "next_page_token": null})";
const char *kStock = R"({"symbol": "XYZ", "latestTrade": {"p": 101.25}, "latestQuote": {"ap": 101.3, "bp": 101.2}})";

// A canned Alpaca: the stock snapshot, then two option pages; counts calls; checks the auth headers are sent
struct FakeAlpaca {
  std::atomic<int> calls{0};
  bool saw_headers = false;
  std::vector<std::string> urls;   // every URL asked, in order
  HttpGet get() {
    return [this](const std::string &url, const std::vector<std::pair<std::string, std::string>> &h, std::string &body,
                  std::string &why) -> int {
      calls++;
      urls.push_back(url);
      for(const auto &kv : h)
        if(kv.first == "APCA-API-KEY-ID" && kv.second == "test-key-id") saw_headers = true;
      // The multi-symbol stock snapshots: XYZ and ABC known, an index root refuses the whole batch
      if(url.find("/v2/stocks/snapshots?symbols=") != std::string::npos) {
        if(url.find("SPX") != std::string::npos) {
          body = R"({"message": "invalid symbol: SPX"})";
          return 400;
        }
        body = "{";
        if(url.find("XYZ") != std::string::npos) body += R"("XYZ": {"latestTrade": {"p": 101.25}, "latestQuote": {"ap": 101.3, "bp": 101.2}})";
        if(url.find("ABC") != std::string::npos) body += std::string(body.size() > 1 ? "," : "") + R"("ABC": {"latestTrade": {"p": 20}})";
        body += "}";
        return 200;
      }
      if(url.find("/v2/stocks/ABC/snapshot") != std::string::npos) {
        body = R"({"symbol": "ABC", "latestTrade": {"p": 20}})";
        return 200;
      }
      if(url.find("/v1beta1/options/snapshots/ABC?") != std::string::npos) {
        body = R"({"snapshots": {}, "next_page_token": null})";
        return 200;
      }
      if(url.find("/v2/stocks/XYZ/snapshot") != std::string::npos) {
        body = kStock;
        return 200;
      }
      if(url.find("/v1beta1/options/snapshots/XYZ?") != std::string::npos) {
        body = url.find("page_token=abc") != std::string::npos ? kPage2 : kPage1;
        return 200;
      }
      if(url.find("BAD") != std::string::npos) {
        why = "connection refused (key test-key-id)";
        return 0;
      }
      body = "{}";
      return 404;
    };
  }
};

void set_test_keys() {
  setenv("OOA_TEST_KEY_ID", "test-key-id", 1);
  setenv("OOA_TEST_SECRET", "test-secret", 1);
}

AlpacaConfig test_cfg() {
  AlpacaConfig c;
  c.underlyings = {"XYZ"};
  c.key_env = "OOA_TEST_KEY_ID";
  c.secret_env = "OOA_TEST_SECRET";
  c.poll_seconds = 1;
  return c;
}

}  // namespace

TEST(parse_alpaca_option_snapshots) {
  std::vector<MarketRecord> rows;
  std::string token, err;
  CHECK(parse_option_snapshots(kPage1, 123, rows, &token, &err));
  CHECK_EQ(token, std::string("abc"));
  CHECK_EQ(rows.size(), std::size_t(2));
  if(rows.size() == 2) {
    CHECK_EQ(rows[0].contract.to_compact(), std::string("XYZ261218C00100000"));
    CHECK_MONEY(rows[0].bid, "2");
    CHECK_MONEY(rows[0].ask, "2.1");
    CHECK_EQ(rows[0].ask_size, std::int64_t(12));
    CHECK_EQ(rows[0].volume, std::int64_t(512));
    CHECK_EQ(rows[0].open_interest, std::int64_t(-1));   // Alpaca has none
    CHECK_EQ(rows[0].aggressor, 'B');                      // traded at the ask
    CHECK_EQ(rows[1].aggressor, 'S');                      // traded at the bid
    CHECK_EQ(rows[0].ts, Timestamp(123));
  }
  rows.clear();
  CHECK(parse_option_snapshots(kPage2, 5, rows, &token, &err));
  CHECK(token.empty());
  if(rows.size() == 1) {
    CHECK(rows[0].bid < rows[0].ask);   // a crossed snapshot is uncrossed
    CHECK_EQ(rows[0].aggressor, 'M');
  }
  CHECK(!parse_option_snapshots("not json", 1, rows, &token, &err));
  CHECK_EQ(aggressor_side(usd("1.00"), usd("0.95"), usd("1.05")), 'M');
  CHECK_EQ(aggressor_side(usd("1.05"), usd("0.95"), usd("1.05")), 'B');
  CHECK_EQ(aggressor_side(0, usd("0.95"), usd("1.05")), char(0));
  MarketRecord u;
  CHECK(parse_stock_snapshot(kStock, "XYZ", 9, u, &err));
  CHECK_MONEY(u.last, "101.25");
  CHECK(!parse_stock_snapshot("{}", "XYZ", 9, u, &err));
}

// 12/22/2026 (simulator findings 1 and 3): the exchange's quote time is kept, so a frozen answer is seen as old
TEST(alpaca_quote_time_is_kept) {
  auto one = [](const char *t, Timestamp now) {
    std::vector<MarketRecord> rows;
    std::string token, err;
    std::string q = std::string(R"({"snapshots": {"XYZ261218C00100000": {"latestQuote": {"ap": 2.1, "bp": 2.0)") + t + "}}}}";
    CHECK(parse_option_snapshots(q, now, rows, &token, &err));
    return rows.at(0);
  };
  const Timestamp now = et("2026-12-17T14:05:00Z");
  MarketRecord r = one(R"(, "t": "2026-12-17T14:00:00Z")", now);
  CHECK_EQ(r.ts, now);
  CHECK_EQ(r.quote().ts, et("2026-12-17T14:00:00Z"));
  CHECK_EQ(one(R"(, "t": "2026-12-17T14:00:12.123456789Z")", now).quote().ts, et("2026-12-17T14:00:12Z") + 123456789);
  CHECK_EQ(one(R"(, "t": "2026-12-17T14:00:12.5Z")", now).quote().ts, et("2026-12-17T14:00:12Z") + 500000000);
  for(const char *bad : {"", R"(, "t": "soon")", R"(, "t": 5)", R"(, "t": "2026-12-17T14:00:12.Z")", R"(, "t": "2026-12-17T14:00:12.1x3Z")"})
    CHECK_EQ(one(bad, now).quote().ts, now);                                       // missing or malformed: the poll's time
  CHECK_EQ(one(R"(, "t": "2026-12-17T14:05:09Z")", now).quote().ts, now);   // an exchange clock ahead of ours
  // The recorder's CSV row is unchanged (the quote time stays out of it): read back, the record's time is used
  MarketRecord back;
  CHECK(parse_csv_record(r.csv(), back));
  CHECK_EQ(back.quote().ts, now);
  // A stock: the newer of the quote and the trade
  MarketRecord u;
  std::string err;
  CHECK(parse_stock_snapshot(R"({"latestTrade": {"p": 5, "t": "2026-12-17T14:01:00Z"}, "latestQuote": {"t": "2026-12-17T14:03:00Z"}})", "XYZ", now, u, &err));
  CHECK_EQ(u.underlying_quote().ts, et("2026-12-17T14:03:00Z"));
}

// A name whose option pages keep failing is said once when its quotes pass the limit, and once when they are back
TEST(alpaca_poller_tells_stale_option_quotes) {
  set_test_keys();
  bool down = false;
  FakeAlpaca fake;
  HttpGet ok = fake.get();
  AlpacaConfig cfg = test_cfg();
  Timestamp t = et("2026-12-17T10:29:40");
  AlpacaLiveSource src(cfg, [&](const std::string &url, const std::vector<std::pair<std::string, std::string>> &h, std::string &body, std::string &why) {
    return down && url.find("/options/") != std::string::npos ? 500 : ok(url, h, body, why); }, [&] { return t; });
  src.poll_once();
  down = true;
  std::vector<std::string> seen;
  for(int i = 0; i < 10; i++) {
    t += 15 * kNsPerSecond;
    auto rows = src.poll_once();
    CHECK(!rows.empty() && rows.back().poll == UnderlyingQuote::Poll::Complete);   // the cores still run (their exits)
    for(auto &n : src.take_notices()) seen.push_back(n);
  }
  CHECK_EQ(seen.size(), std::size_t(1));
  if(!seen.empty()) CHECK(seen[0].find("XYZ option quotes stale since 2026-12-17T10:29:40") != std::string::npos && seen[0].find("HTTP 500") != std::string::npos);
  down = false;
  t += 15 * kNsPerSecond;
  src.poll_once();
  seen = src.take_notices();
  CHECK_EQ(seen.size(), std::size_t(1));
  if(!seen.empty()) CHECK(seen[0].find("XYZ option quotes are back") != std::string::npos);
}

TEST(open_interest_import) {
  std::map<std::string, std::int64_t> oi;
  CHECK(parse_open_interest(R"({"XYZ261218C00100000": 1500, "junk": 3})", oi));
  CHECK_EQ(oi["XYZ261218C00100000"], std::int64_t(1500));
  CHECK_EQ(oi.size(), std::size_t(1));
  oi.clear();
  CHECK(parse_open_interest(R"([{"calls": [{"contractSymbol": "XYZ261218C00105000", "openInterest": 700.0}],
                                "puts": [{"contractSymbol": "XYZ261218P00095000", "openInterest": 30}]}])", oi));
  CHECK_EQ(oi["XYZ261218C00105000"], std::int64_t(700));
  CHECK_EQ(oi["XYZ261218P00095000"], std::int64_t(30));
  CHECK(!parse_open_interest("{", oi));
}

TEST(alpaca_poller_pages_merges_oi_and_redacts) {
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  Timestamp t = 1000;
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  src.set_open_interest({{"XYZ261218C00100000", 1500}});
  auto rows = src.poll_once();
  CHECK_EQ(rows.size(), std::size_t(5));   // the stock + 3 contracts over 2 pages + the end of the poll
  CHECK(fake.saw_headers);
  CHECK_EQ(fake.calls.load(), 3);
  if(rows.size() == 5) {
    CHECK(rows[0].kind == MarketRecord::Kind::Underlying);
    // The first price says "wait, option quotes follow"; the repeat after them says "this poll is complete"
    CHECK(rows[0].poll == UnderlyingQuote::Poll::More);
    CHECK(rows[4].kind == MarketRecord::Kind::Underlying && rows[4].poll == UnderlyingQuote::Poll::Complete);
    CHECK_EQ(rows[4].last, rows[0].last);
    CHECK_EQ(rows[1].open_interest, std::int64_t(1500));
  }
  auto again = src.poll_once();   // same wall time: still strictly later
  CHECK(!again.empty() && again[0].ts > rows[0].ts);
  // The polled underlyings change while it runs (model cores added / removed)
  src.set_underlyings({});
  CHECK(src.poll_once().empty());
  src.set_underlyings({"XYZ"});
  CHECK_EQ(src.poll_once().size(), std::size_t(5));
  CHECK_EQ(src.underlyings().size(), std::size_t(1));
  // Errors never carry the key
  AlpacaConfig bad = cfg;
  bad.underlyings = {"BAD"};
  AlpacaLiveSource b(bad, fake.get(), [&] { return t; });
  b.poll_once();
  CHECK(b.errors() > 0);
  CHECK(b.last_error().find("test-key-id") == std::string::npos);
  CHECK(b.last_error().find("<redacted>") != std::string::npos);
  // No keys: start() refuses
  AlpacaConfig none = cfg;
  none.key_env = "OOA_TEST_NO_SUCH_KEY";
  AlpacaLiveSource n(none, fake.get(), [&] { return t; });
  CHECK(!alpaca_keys_present(none));
  n.start();
  CHECK(n.error().find("keys not set") != std::string::npos);
  MarketRecord r;
  CHECK(!n.next(r));
}

TEST(live_session_on_the_poller) {
  // The live clock and the ThreadPool poller (canned answers, 2 polls one second apart): a BTO fills at the ask,
  // the HTTP API serves the account over a real loopback socket while the session runs
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  cfg.max_polls = 2;
  // This test runs on today's clock: the canned contracts get a far expiry (XYZ261218 expired on 12/18/2026)
  HttpGet canned = fake.get();
  HttpGet far = [canned](const std::string &url, const std::vector<std::pair<std::string, std::string>> &h, std::string &body, std::string &why) {
    int st = canned(url, h, body, why);
    for(std::size_t p = 0; (p = body.find("XYZ261218", p)) != std::string::npos;) body.replace(p, 9, "XYZ991218");
    return st;
  };
  AlpacaLiveSource src(cfg, far, [] { return SimClock::system_wall(); });
  SessionConfig sc = base_config();
  sc.live = true;
  std::ostringstream j;
  Session s(sc, j, SimClock::system_wall());
  ApiServer api(s, "");
  CHECK_EQ(api.start(0), 0);
  std::atomic<bool> ordered{false};
  s.set_hook([&](Session &ss, const Event &e, Timestamp) {
    if(!ordered && e.type() == EventType::Quote && std::get<QuoteUpdate>(e.payload).contract.to_compact() == "XYZ991218C00100000") {
      ss.submit(order("BTO", "XYZ991218C00100000", 2));
      ordered = true;
    }
  });
  src.start();
  std::thread stopper([&] {
    while(src.polls() < 2) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::string body;
    int st = http_local_request(api.port(), "GET", "/api/account", "", body);
    CHECK_EQ(st, 200);
    CHECK(body.find("\"buying_power\"") != std::string::npos);
    src.stop();
  });
  s.run(src);
  stopper.join();
  api.stop();
  CHECK(ordered);
  const Order *o = s.order(1);
  CHECK(o && o->state == OrderState::Filled);
  if(o) CHECK_MONEY(o->average_price(), "2.1");
  CHECK(s.violations().empty());
  CHECK(j.str().find("\"event\": \"snapshot\"") != std::string::npos);
}

TEST(alpaca_poller_takes_prices_from_osa_bars) {
  // OSA streams the stock's minute bars: the poller takes the price from there and does not ask Alpaca for it
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  std::string dir = "/tmp/ooa_test_osa_bars_" + std::to_string(::getpid());
  Timestamp t = eastern_to_utc(Date{2026, 12, 14}, 10, 5);
  std::string day = date_text(Date{2026, 12, 14});
  std::filesystem::create_directories(dir + "/" + day);
  std::int64_t bar = t / kNsPerSecond - 120;   // a bar that closed a minute ago
  std::ofstream(dir + "/" + day + "/bars.jsonl") << "{\"k\": \"m\", \"s\": \"XYZ\", \"ts\": " << bar << ", \"c\": 101.25}\n"
                                                  << "{\"k\": \"m\", \"s\": \"OTHER\", \"ts\": " << bar << ", \"c\": 5}\n";
  cfg.osa_bars_dir = dir;
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  auto rows = src.poll_once();
  CHECK_EQ(rows.size(), std::size_t(5));
  CHECK_EQ(fake.calls.load(), 2);   // the option pages only: no stock snapshot
  if(!rows.empty()) CHECK_EQ(rows[0].last, Price(1012500));
  CHECK_EQ(src.prices_from_osa(), 1);
  // A stale bar (OSA stopped streaming it): back to Alpaca's snapshot
  t += 10 * 60 * kNsPerSecond;
  rows = src.poll_once();
  CHECK_EQ(fake.calls.load(), 5);
  std::filesystem::remove_all(dir);
}

TEST(strike_window_moves_with_the_price) {
  auto w = strike_window(100.0, 15);
  CHECK(std::fabs(w.first - 85.0) < 1e-9 && std::fabs(w.second - 115.0) < 1e-9);
  w = strike_window(601.37, 15);   // rounded outward to the cent
  CHECK(w.first <= 601.37 * 0.85 && w.first > 601.37 * 0.85 - 0.011);
  CHECK(w.second >= 601.37 * 1.15 && w.second < 601.37 * 1.15 + 0.011);
  w = strike_window(0, 15);        // no price: no window
  CHECK(w.first == 0 && w.second == 0);
  w = strike_window(100, 0);       // 0: every strike
  CHECK(w.second == 0);
}

TEST(alpaca_poller_asks_near_the_money_strikes) {
  // The option query carries the strike window around this poll's price; without a price it asks every strike
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  Timestamp t = 1000;
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  src.poll_once();
  bool windowed = false;
  for(const auto &u : fake.urls)
    if(u.find("/v1beta1/options/snapshots/XYZ?") != std::string::npos)
      windowed = u.find("&strike_price_gte=86.06&strike_price_lte=116.44") != std::string::npos;   // 101.25 +/- 15%
  CHECK(windowed);
  CHECK_EQ(src.stock_calls(), 1);
  CHECK_EQ(src.option_calls(), 2);
  // A held leg far outside the window (the price ran away from it) keeps its quote: the window widens to it
  FakeAlpaca held;
  AlpacaLiveSource sh(cfg, held.get(), [&] { return t; });
  sh.set_keep_strikes({{"XYZ", {60.0, 105.0}}});
  sh.poll_once();
  bool widened = false;
  for(const auto &u : held.urls)
    if(u.find("/v1beta1/options/snapshots/XYZ?") != std::string::npos)
      widened = u.find("&strike_price_gte=60.00&strike_price_lte=116.44") != std::string::npos;
  CHECK(widened);
  // strike_pct 0: every strike
  FakeAlpaca all;
  cfg.strike_pct = 0;
  AlpacaLiveSource s0(cfg, all.get(), [&] { return t; });
  s0.poll_once();
  for(const auto &u : all.urls) CHECK(u.find("strike_price") == std::string::npos);
  // No price this poll (the stock snapshot failed): every strike, the options still polled
  FakeAlpaca nop;
  AlpacaConfig c2 = test_cfg();
  c2.underlyings = {"NOPX"};
  AlpacaLiveSource s2(c2, nop.get(), [&] { return t; });
  s2.poll_once();
  for(const auto &u : nop.urls) CHECK(u.find("strike_price") == std::string::npos);
  CHECK(s2.errors() > 0);
}

TEST(alpaca_poller_batches_the_stock_fallback) {
  // The names OSA's bars do not cover: one multi-symbol stock call, not one per name
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  cfg.underlyings = {"XYZ", "ABC"};
  Timestamp t = 1000;
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  auto rows = src.poll_once();
  CHECK_EQ(src.stock_calls(), 1);
  CHECK_EQ(src.errors(), 0);
  int under = 0;
  for(const auto &r : rows)
    if(r.kind == MarketRecord::Kind::Underlying && r.poll == UnderlyingQuote::Poll::More) under++;
  CHECK_EQ(under, 2);
  // XYZ's price again closes the poll, after every name's options
  CHECK(rows.back().underlying == "XYZ" && rows.back().poll == UnderlyingQuote::Poll::Complete);
  CHECK_EQ(std::count_if(rows.begin(), rows.end(), [](const MarketRecord &r) { return r.poll == UnderlyingQuote::Poll::Complete; }), 1);
  if(!rows.empty()) CHECK(rows[0].kind == MarketRecord::Kind::Underlying && rows[0].underlying == "XYZ");
  // chunks of stock_batch names
  FakeAlpaca f1;
  cfg.stock_batch = 1;
  AlpacaLiveSource s1(cfg, f1.get(), [&] { return t; });
  s1.poll_once();
  CHECK_EQ(s1.stock_calls(), 2);
  // A batch refused as a whole (an index root among the names): each name on its own, the good ones keep their price
  FakeAlpaca f2;
  cfg.stock_batch = 100;
  cfg.underlyings = {"XYZ", "SPX"};
  AlpacaLiveSource s2(cfg, f2.get(), [&] { return t; });
  rows = s2.poll_once();
  CHECK_EQ(s2.stock_calls(), 3);   // the batch, then XYZ and SPX alone
  CHECK(!rows.empty() && rows[0].kind == MarketRecord::Kind::Underlying && rows[0].underlying == "XYZ");
  CHECK(s2.errors() > 0);
}

TEST(alpaca_poller_polls_requested_names_on_the_slow_cycle) {
  // A requested name (OSA's, not a core's own) is polled every request_poll_seconds with every strike; a core's own
  // name every poll with the strike window
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  cfg.underlyings = {"XYZ", "ABC"};
  std::string dir = "/tmp/ooa_test_request_cycle_" + std::to_string(::getpid());
  cfg.shared_dir = dir;
  Timestamp t = eastern_to_utc(Date{2026, 12, 14}, 10, 5);
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  src.set_requested({"ABC"});
  src.poll_once();
  auto option_urls = [&](const std::string &sym) {
    std::vector<std::string> v;
    for(const auto &u : fake.urls)
      if(u.find("/v1beta1/options/snapshots/" + sym + "?") != std::string::npos) v.push_back(u);
    return v;
  };
  CHECK_EQ(option_urls("ABC").size(), std::size_t(1));
  if(!option_urls("ABC").empty()) CHECK(option_urls("ABC")[0].find("strike_price") == std::string::npos);   // every strike
  if(!option_urls("XYZ").empty()) CHECK(option_urls("XYZ")[0].find("strike_price_gte") != std::string::npos);
  std::ifstream f(dir + "/2026-12-14/ABC.json");
  nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
  CHECK(j.is_object() && j.value("cycle", "") == std::string("request") && j["strike_pct"].is_null());
  // 15 s later: XYZ again, ABC not yet (no option or stock call for it)
  t += 15 * kNsPerSecond;
  int stock_before = src.stock_calls();
  src.poll_once();
  CHECK_EQ(option_urls("ABC").size(), std::size_t(1));
  CHECK_EQ(option_urls("XYZ").size(), std::size_t(4));   // 2 pages a poll
  CHECK_EQ(src.skipped_requested(), 1);
  CHECK_EQ(src.stock_calls(), stock_before + 1);   // XYZ alone
  // 240 s after its last poll: ABC again
  t += 230 * kNsPerSecond;
  src.poll_once();
  CHECK_EQ(option_urls("ABC").size(), std::size_t(2));
  // No longer requested: a core's own name again, every poll
  src.set_requested({});
  t += 1 * kNsPerSecond;
  src.poll_once();
  CHECK_EQ(option_urls("ABC").size(), std::size_t(3));
  std::filesystem::remove_all(dir);
}

TEST(alpaca_poller_writes_the_shared_options_feed) {
  // One live options fetcher for OOA and OSA: every complete poll of an underlying is written for other readers
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  std::string dir = "/tmp/ooa_test_shared_feed_" + std::to_string(::getpid());
  cfg.shared_dir = dir;
  Timestamp t = eastern_to_utc(Date{2026, 12, 14}, 10, 5);
  std::filesystem::create_directories(dir + "/2026-12-01");   // older than the 5 days kept
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  src.poll_once();
  std::ifstream f(dir + "/2026-12-14/XYZ.json");
  nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
  CHECK(j.is_object());
  CHECK_EQ(j.value("schema", ""), std::string("ooa_shared_options/1"));
  CHECK_EQ(j["snapshots"].size(), std::size_t(3));   // both pages merged
  CHECK_EQ(j.value("pages", 0), 2);
  // the strike window the poll asked for
  CHECK(j["strike_pct"].is_number() && j["strike_pct"].get<double>() == 15.0);
  CHECK(j["strike_price_gte"].is_number() && std::fabs(j["strike_price_gte"].get<double>() - 86.06) < 1e-9);
  CHECK(j["strike_price_lte"].is_number() && std::fabs(j["strike_price_lte"].get<double>() - 116.44) < 1e-9);
  CHECK(j["underlying_price"].is_number() && std::fabs(j["underlying_price"].get<double>() - 101.25) < 1e-9);
  std::ifstream l(dir + "/latest.json");
  nlohmann::json lj = nlohmann::json::parse(l, nullptr, false);
  CHECK(lj.is_object() && lj["underlyings"].contains("XYZ"));
  CHECK(!std::filesystem::exists(dir + "/2026-12-01"));
  std::filesystem::remove_all(dir);
}

TEST(unusual_options_activity_for_osa) {
  ActivityTracker a;
  Timestamp t = eastern_to_utc(Date{2026, 12, 14}, 10, 0);
  MarketRecord u;
  u.ts = t;
  u.kind = MarketRecord::Kind::Underlying;
  u.underlying = "XYZ";
  u.last = 1000000;   // 100
  a.observe(u);
  auto opt = [&](const char *occ, std::int64_t vol, std::int64_t oi, char side, Timestamp ts) {
    MarketRecord r;
    r.ts = ts;
    r.kind = MarketRecord::Kind::Option;
    r.contract = *parse_occ(occ);
    r.underlying = "XYZ";
    r.volume = vol;
    r.open_interest = oi;
    r.aggressor = side;
    r.bid = 10000;
    r.ask = 11000;
    r.last = 11000;
    a.observe(r);
  };
  // OTM calls bought at the ask, far above their open interest; quiet puts
  opt("XYZ261218C00110000", 400, 5000, 'B', t);
  opt("XYZ261218C00110000", 3000, 500, 'B', t + 240 * kNsPerSecond);
  opt("XYZ261218C00105000", 900, 300, 'B', t + 240 * kNsPerSecond);
  opt("XYZ261218P00090000", 40, 1000, 'S', t + 240 * kNsPerSecond);
  opt("XYZ261218P00095000", 30, 1000, 'S', t + 240 * kNsPerSecond);
  nlohmann::json s = a.snapshot(t + 240 * kNsPerSecond);
  CHECK(s.contains("XYZ"));
  auto has = [&](const char *f) {
    for(const auto &x : s["XYZ"]["flags"]) if(x == f) return true;
    return false;
  };
  CHECK(has("heavy_call_volume"));
  CHECK(has("call_buying_at_ask"));
  CHECK(has("otm_call_buying"));
  CHECK(has("volume_over_open_interest"));
  CHECK(!has("heavy_put_volume"));
  CHECK_EQ(s["XYZ"]["unusual"][0]["contract"].get<std::string>(), std::string("XYZ261218C00110000"));
  CHECK_EQ(s["XYZ"]["unusual"][0]["volume_5m"].get<std::int64_t>(), std::int64_t(2600));   // the burst
  std::string dir = "/tmp/ooa_test_activity_" + std::to_string(::getpid());
  CHECK(a.write(dir, t + 240 * kNsPerSecond));
  CHECK(!a.write(dir, t + 250 * kNsPerSecond));   // nothing new
  CHECK(std::filesystem::exists(dir + "/activity/2026-12-14/XYZ.json"));
  CHECK(std::filesystem::exists(dir + "/activity_latest.json"));
  std::filesystem::remove_all(dir);
}

TEST(api_router) {
  std::ostringstream j;
  Session s(base_config(), j, et("2026-12-14T09:30:00"));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "101"), opt("2026-12-14T10:00:00", "XYZ261218C00100000", "2.00", "2.10"),
                    opt("2026-12-14T10:00:00", "XYZ261218C00105000", "0.90", "1.00")});
  s.run(src, et("2026-12-14T11:00:00"));
  auto call = [&](const char *method, const char *target, const std::string &body = "") {
    HttpRequest r;
    r.method = method;
    r.target = target;
    std::string t = target;
    auto q = t.find('?');
    r.path = t.substr(0, q);
    r.query = q == std::string::npos ? "" : t.substr(q + 1);
    r.body = body;
    return api_handle(s, r, "");
  };
  HttpResponse a = call("GET", "/api/account");
  CHECK_EQ(a.status, 200);
  CHECK(a.body.find("\"cash\": 100000") != std::string::npos);
  HttpResponse o = call("POST", "/api/order", R"({"intent": "BTO", "symbol": "XYZ261218C00100000", "qty": 1, "decision": {"why": "api"}})");
  CHECK_EQ(o.status, 200);
  CHECK(o.body.find("\"state\": \"filled\"") != std::string::npos);
  HttpResponse rej = call("POST", "/api/order", R"({"intent": "STC", "symbol": "XYZ261218C00105000", "qty": 1})");
  CHECK_EQ(rej.status, 422);
  CHECK(rej.body.find("not enough long contracts") != std::string::npos);
  HttpResponse combo = call("POST", "/api/order", R"({"legs": [{"intent": "BTO", "symbol": "XYZ261218C00100000"}, {"intent": "STO", "symbol": "XYZ261218C00105000"}], "qty": 1})");
  CHECK_EQ(combo.status, 422);   // a short leg in a cash account
  HttpResponse lim = call("POST", "/api/order", R"({"intent": "BTO", "symbol": "XYZ261218C00105000", "qty": 1, "limit": "0.50", "tif": "GTC"})");
  CHECK(lim.body.find("\"state\": \"accepted\"") != std::string::npos);
  HttpResponse cancel = call("POST", "/api/cancel", R"({"order_id": 4})");
  CHECK_EQ(cancel.status, 200);
  HttpResponse pos = call("GET", "/api/positions");
  CHECK(pos.body.find("O:XYZ261218C00100000") != std::string::npos);
  HttpResponse orders = call("GET", "/api/orders");
  CHECK(orders.body.find("\"state\": \"cancelled\"") != std::string::npos);
  HttpResponse q = call("GET", "/api/quote?symbol=XYZ261218C00100000");
  CHECK(q.body.find("\"mark\": 2.05") != std::string::npos);
  HttpResponse ch = call("GET", "/api/chain?underlying=XYZ");
  CHECK(ch.body.find("\"spot\": 101") != std::string::npos);
  CHECK(ch.body.find("XYZ261218C00105000") != std::string::npos);
  CHECK_EQ(call("GET", "/api/nothing").status, 404);
  CHECK_EQ(call("POST", "/api/order", "not json").status, 400);
  CHECK_EQ(call("GET", "/../etc/passwd").status, 404);   // no web folder
  CHECK(s.violations().empty());
}

namespace {
// A session with fills, an exercise, a combo and a working GTC order; returns its journal
std::string recovery_journal(Session **keep = nullptr) {
  static std::ostringstream j;
  j.str("");
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  static std::unique_ptr<Session> s;
  s.reset(new Session(cfg, j, et("2026-12-14T09:30:00")));
  s->schedule_order(et("2026-12-14T10:00:01"), order("BTO", "XYZ261218C00100000", 3));
  s->schedule_order(et("2026-12-14T10:00:02"), vertical(*parse_occ("XYZ270115C00100000"), *parse_occ("XYZ270115C00110000"), 2));
  OrderSubmit gtc = order("BTO", "XYZ270115C00120000", 4, "0.30");
  gtc.tif = "GTC";
  s->schedule_order(et("2026-12-15T10:00:01"), gtc);
  s->schedule_order(et("2026-12-16T10:00:01"), order("STC", "XYZ261218C00100000", 1));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "101"), opt("2026-12-14T10:00:00", "XYZ261218C00100000", "2.00", "2.10"),
                    opt("2026-12-14T10:00:00", "XYZ270115C00100000", "5.00", "5.10"), opt("2026-12-14T10:00:00", "XYZ270115C00110000", "2.00", "2.10"),
                    opt("2026-12-15T10:00:00", "XYZ270115C00120000", "0.50", "0.60"),
                    opt("2026-12-16T10:00:00", "XYZ261218C00100000", "2.50", "2.60"), und("2026-12-18T16:00:00", "XYZ", "104.00")});
  s->run(src, et("2026-12-21T12:00:00"));
  if(keep) *keep = s.get();
  return j.str();
}
}  // namespace

TEST(restart_recovery_rebuilds_the_books) {
  Session *orig = nullptr;
  std::string journal = recovery_journal(&orig);
  CHECK(orig && orig->violations().empty());
  Recovered r;
  std::string err;
  CHECK(recover_journal_text(journal, r, &err));
  CHECK(r.ok());
  for(const auto &m : r.mismatches) ooa_test::fail(__FILE__, __LINE__, m);
  CHECK_EQ(money_text(r.ledger.cash()), money_text(orig->ledger().cash()));
  CHECK_EQ(money_text(r.ledger.realized_pnl()), money_text(orig->ledger().realized_pnl()));
  CHECK_EQ(money_text(r.ledger.fees_paid()), money_text(orig->ledger().fees_paid()));
  CHECK(r.ledger.open_instruments() == orig->ledger().open_instruments());
  for(const std::string &i : r.ledger.open_instruments()) {
    CHECK_EQ(r.ledger.position(i), orig->ledger().position(i));
    CHECK_EQ(r.ledger.basis(i), orig->ledger().basis(i));
  }
  CHECK_EQ(r.ledger.position("S:XYZ"), std::int64_t(200));   // the 2 left calls were exercised
  CHECK_EQ(r.working.size(), std::size_t(1));                 // the GTC limit order still works
  if(r.working.size() == 1) CHECK_EQ(r.working[0].tif, std::string("GTC"));

  // Resume: a new session on the recovered books fills the GTC order on new quotes
  std::ostringstream j2;
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  Session s(cfg, j2, et("2026-12-22T09:30:00"));
  s.restore(r.ledger, r.working, r.next_order_id, r.check_json());
  VectorSource more({opt("2026-12-22T10:00:00", "XYZ270115C00120000", "0.20", "0.30")});
  s.run(more, et("2026-12-22T12:00:00"));
  const Order *g = s.order(r.working.empty() ? 0 : r.working[0].id);
  CHECK(g && g->state == OrderState::Filled);
  CHECK(s.violations().empty());
  CHECK(j2.str().find("\"event\": \"restart\"") != std::string::npos);
  CHECK(j2.str().find("\"matches\": true") != std::string::npos);

  // A tampered snapshot is caught
  std::string bad = journal;
  auto p = bad.rfind("\"cash\": ");
  bad.replace(p, 8, "\"cash\": 1");
  Recovered r2;
  CHECK(recover_journal_text(bad, r2, &err));
  CHECK(!r2.ok());
  CHECK(!r2.mismatches.empty() && r2.mismatches[0].find("cash") == 0);
  // Killed after a fill and before the next snapshot (12/23/2026): the fill is replayed on top of the snapshot and
  // is not a mismatch; the snapshot itself is still checked, also with fills after it
  const std::string fill =
      "{\"time\": \"2026-12-21T12:01:00\", \"event\": \"fill\", \"ts\": 1797872460000000000, \"order_id\": 99, \"symbol\": "
      "\"XYZ270115C00100000\", \"intent\": \"BTO\", \"qty\": 1, \"price\": 5, \"fee\": 0.65, \"filled\": 1, \"remaining\": 0}\n";
  Recovered r4;
  CHECK(recover_journal_text(journal + fill, r4, &err));
  CHECK(r4.ok());
  CHECK_EQ(r4.ledger.position("O:XYZ270115C00100000"), r.ledger.position("O:XYZ270115C00100000") + 1);
  Price paid = 0;
  CHECK(parse_money("500.65", paid));
  CHECK_EQ(money_text(r4.ledger.cash()), money_text(r.ledger.cash() - paid));
  Recovered r5;
  CHECK(recover_journal_text(bad + fill, r5, &err));
  CHECK(!r5.ok());
  // A torn last line (a crash mid-write) is skipped
  Recovered r3;
  CHECK(recover_journal_text(journal + "{\"time\": \"2026-12-2", r3, &err));
  CHECK(r3.ok());
}

TEST(live_alpaca_optional) {
  AlpacaConfig cfg;
  cfg.underlyings = {"SPY"};
  cfg.max_days = 3;
  cfg.max_pages = 1;
  if(!alpaca_keys_present(cfg)) {
    std::printf("    skipped: no Alpaca keys in the environment\n");
    return;
  }
  AlpacaLiveSource src(cfg, datareel_https_get(15), [] { return SimClock::system_wall(); });
  auto rows = src.poll_once();
  std::printf("    live poll: %zu records, %d errors\n", rows.size(), src.errors());
  CHECK(!rows.empty());
  const std::string key = keys::secret(cfg.key_env);   // the environment or OOA's key store (getenv alone crashed here)
  CHECK(!key.empty() && src.last_error().find(key) == std::string::npos);
  // Alpaca's own quote times are read: every option record has one, never after the poll
  std::size_t options = 0, timed = 0;
  for(const auto &r : rows)
    if(r.kind == MarketRecord::Kind::Option) options++, timed += r.quote_ts > 0 && r.quote_ts <= r.ts;
  std::printf("    options %zu, with a quote time %zu\n", options, timed);
  CHECK(options > 0 && timed == options);
}

int main() { return ooa_test::run_all(); }

// The API takes requests from this host's own programs only: a browser page (another Origin, a rebound Host name,
// a form POST) is refused before it reaches the session
TEST(api_refuses_cross_site_requests) {
  SessionConfig sc;
  std::ostringstream j;
  Session s(sc, j, SimClock::system_wall());
  ApiServer api(s, "");
  CHECK_EQ(api.start(0), 0);
  auto raw = [&](const std::string &req) {
    gxSocket c;
    if(c.Connect("127.0.0.1", api.port(), 5) != 0) return std::string();
    c.Send(req);
    std::string data;
    char buf[4096];
    for(int n; (n = c.RecvSome(buf, sizeof(buf), 5)) > 0;) data.append(buf, n);
    return data;
  };
  std::string order = "{\"intent\": \"BTO\", \"symbol\": \"XYZ261218C00100000\", \"qty\": 1}";
  auto post = [&](const std::string &headers) {
    return raw("POST /api/order HTTP/1.1\r\n" + headers + "Content-Length: " + std::to_string(order.size()) + "\r\n\r\n" + order);
  };
  std::string p = std::to_string(api.port());
  CHECK(post("Host: 127.0.0.1:" + p + "\r\nContent-Type: text/plain\r\n").rfind("HTTP/1.1 403", 0) == 0);
  CHECK(post("Host: 127.0.0.1:" + p + "\r\nOrigin: http://evil.example\r\nContent-Type: application/json\r\n").rfind("HTTP/1.1 403", 0) == 0);
  CHECK(raw("GET /api/account HTTP/1.1\r\nHost: rebound.example:" + p + "\r\n\r\n").rfind("HTTP/1.1 403", 0) == 0);
  CHECK(raw("GET /api/account HTTP/1.1\r\nHost: localhost:" + p + "\r\nOrigin: http://127.0.0.1:" + p + "\r\n\r\n").rfind("HTTP/1.1 200", 0) == 0);
  std::string body;
  CHECK_EQ(http_local_request(api.port(), "GET", "/api/account", "", body), 200);
  api.stop();
  CHECK(s.orders().empty());   // no refused order reached the session
}

// A field of the wrong type is a 400, and the API keeps serving after it; the web folder serves only its own files
// (12/09/2026 release review: "//etc/passwd" read any file, and a wrong-typed "intent" stopped the accept loop)
TEST(api_bad_requests_and_web_paths) {
  SessionConfig sc;
  std::ostringstream j;
  Session s(sc, j, SimClock::system_wall());
  std::string web = "/tmp/ooa_test_web_" + std::to_string(::getpid());
  std::filesystem::create_directories(web + "/sub");
  std::ofstream(web + "/index.html") << "<html>ok</html>";
  std::ofstream(web + "/sub/a.js") << "var a;";
  ApiServer api(s, web);
  CHECK_EQ(api.start(0), 0);
  std::string body;
  CHECK_EQ(http_local_request(api.port(), "POST", "/api/order", R"({"intent": 5, "symbol": "XYZ261218C00100000", "qty": 1})", body), 400);
  CHECK_EQ(http_local_request(api.port(), "POST", "/api/order", R"({"legs": [5, 6], "qty": 1})", body), 400);
  CHECK_EQ(http_local_request(api.port(), "POST", "/api/replace", R"({"order_id": 1, "qty": "two"})", body), 400);
  CHECK_EQ(http_local_request(api.port(), "GET", "/api/account", "", body), 200);   // still serving
  CHECK_EQ(http_local_request(api.port(), "GET", "/", "", body), 200);
  CHECK(body.find("ok") != std::string::npos);
  CHECK_EQ(http_local_request(api.port(), "GET", "/sub/a.js", "", body), 200);
  CHECK_EQ(http_local_request(api.port(), "GET", "//etc/passwd", "", body), 400);
  CHECK(body.find("root:") == std::string::npos);
  CHECK_EQ(http_local_request(api.port(), "GET", "/../etc/passwd", "", body), 400);
  CHECK_EQ(http_local_request(api.port(), "GET", "/sub", "", body), 404);   // a folder is not a file
  CHECK_EQ(http_local_request(api.port(), "GET", "/api/whatif?spot=" + std::string(4000, '1') + ",2", "", body), 200);
  api.stop();
  CHECK(s.orders().empty());
  std::filesystem::remove_all(web);
}

// OSA's bars file is read once a poll: the second and later underlyings of the poll take their price from that read
TEST(alpaca_poller_reads_osa_bars_once_a_poll) {
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  cfg.underlyings = {"XYZ", "OTHER"};
  std::string dir = "/tmp/ooa_test_osa_bars2_" + std::to_string(::getpid());
  Timestamp t = eastern_to_utc(Date{2026, 12, 14}, 10, 5);
  std::string day = date_text(Date{2026, 12, 14});
  std::filesystem::create_directories(dir + "/" + day);
  std::int64_t bar = t / kNsPerSecond - 120;
  std::ofstream(dir + "/" + day + "/bars.jsonl") << "{\"k\": \"m\", \"s\": \"XYZ\", \"ts\": " << bar << ", \"c\": 101.25}\n"
                                                  << "{\"k\": \"m\", \"s\": \"OTHER\", \"ts\": " << bar << ", \"c\": 5}\n";
  cfg.osa_bars_dir = dir;
  AlpacaLiveSource src(cfg, fake.get(), [&] { return t; });
  src.poll_once();
  CHECK_EQ(src.prices_from_osa(), 2);
  t += 15 * kNsPerSecond;
  src.poll_once();
  CHECK_EQ(src.prices_from_osa(), 4);
  std::filesystem::remove_all(dir);
}

// OSA V2 writes five minute bars (12/24/2026): the price time is the bar's own end, not one minute after its start, and
// a bar still forming is never stamped later than it was seen. Scratch files only, never the live feed.
TEST(alpaca_osa_five_minute_bars_have_the_right_price_time) {
  set_test_keys();
  FakeAlpaca fake;
  AlpacaConfig cfg = test_cfg();
  cfg.underlyings = {"XYZ"};
  const std::string dir = "/tmp/ooa_test_osa_bars5_" + std::to_string(::getpid());
  std::filesystem::remove_all(dir);
  const Timestamp t0 = eastern_to_utc(Date{2026, 12, 14}, 10, 0);
  const std::string path = dir + "/2026-12-14/bars.jsonl";
  std::filesystem::create_directories(dir + "/2026-12-14");
  auto sec = [&](int s) { return t0 + static_cast<Timestamp>(s) * kNsPerSecond; };
  auto add = [&](int start, double c, int f) {   // one feed line, its start in seconds from 10:00
    std::ofstream o(path, std::ios::app);
    o << "{\"k\": \"m\", \"s\": \"XYZ\", \"ts\": " << (t0 / kNsPerSecond + start) << ", \"c\": " << c << ", \"f\": " << f << "}\n";
  };
  cfg.osa_bars_dir = dir;
  Timestamp now = 0;
  AlpacaLiveSource src(cfg, fake.get(), [&] { return now; });
  auto price = [&](int at, int from_osa) {   // the stock record of a poll at this second
    now = sec(at);
    auto rows = src.poll_once();
    CHECK(!rows.empty());
    CHECK_EQ(src.prices_from_osa(), from_osa);
    return rows.empty() ? MarketRecord() : rows[0];
  };
  for(int start = -6600; start <= -600; start += 300) add(start, 100.0, 1);   // 20 steps and more: the interval is known
  add(-300, 100.5, 1);   // 9:55 to 10:00, finished
  MarketRecord r = price(20, 1);
  CHECK_EQ(r.last, Price(1005000));
  CHECK_EQ(r.quote_ts, sec(0));          // its end (it was 9:56: 4 minutes too old)
  r = price(170, 2);
  CHECK_EQ(r.quote_ts, sec(0));          // 170 s old and still used: one minute bars would have been refused
  add(0, 101.0, 0);                      // 10:00 to 10:05, forming, written between the polls at 170 and 190
  r = price(190, 3);
  CHECK_EQ(r.last, Price(1010000));
  CHECK_EQ(r.quote_ts, sec(170));        // seen since the last read, never later than its writing
  r = price(210, 4);
  CHECK_EQ(r.quote_ts, sec(170));        // nothing new was written: the same price keeps its time
  add(0, 101.2, 0);
  r = price(230, 5);
  CHECK_EQ(r.quote_ts, sec(210));
  add(0, 101.3, 1);                      // the same bar, finished
  r = price(330, 6);
  CHECK_EQ(r.last, Price(1013000));
  CHECK_EQ(r.quote_ts, sec(300));
  add(300, 101.4, 0);                    // the first line of the next bar, seconds after it began
  r = price(332, 7);
  CHECK_EQ(r.quote_ts, sec(330));
  CHECK(r.quote_ts <= r.ts);
  const int asked = src.stock_calls();
  now = sec(332 + 181 + 60);             // older than bar_max_age_sec: Alpaca is asked instead
  src.poll_once();
  CHECK_EQ(src.prices_from_osa(), 7);
  CHECK_EQ(src.stock_calls(), asked + 1);
  std::filesystem::remove_all(dir);
}

// The time rule itself: some intervals, a first read, an unknown interval, a clock behind the bar
TEST(alpaca_osa_bar_price_time_is_never_later_than_seen) {
  auto s = [](std::int64_t v) { return v * kNsPerSecond; };
  OsaBar b;
  b.start = 6000;
  b.close = 1;
  b.final = true;
  b.seen = s(6400);
  CHECK_EQ(osa_bar_price_time(b, 60, s(6400)), s(6060));    // one minute bars, as before
  CHECK_EQ(osa_bar_price_time(b, 300, s(6400)), s(6300));
  CHECK_EQ(osa_bar_price_time(b, 600, s(6500)), s(6400));   // an interval too long: not later than it was seen
  CHECK_EQ(osa_bar_price_time(b, 0, s(6400)), s(6000));     // not known: the older time
  b.start = 6120;
  CHECK_EQ(osa_bar_price_time(b, 300, s(6400)), s(6120));   // a stray bar off the 5 minute grid: its length is not known
  b.start = 6000;
  b.final = false;
  b.after = 0;
  b.seen = s(6100);
  CHECK_EQ(osa_bar_price_time(b, 300, s(6100)), s(6000));   // forming at the first read of the file: its start
  b.after = s(6080);
  CHECK_EQ(osa_bar_price_time(b, 300, s(6200)), s(6080));
  CHECK_EQ(osa_bar_price_time(b, 0, s(6200)), s(6080));     // forming, interval not known: the read before is still sure
  b.after = s(6350);
  b.seen = s(6370);
  CHECK_EQ(osa_bar_price_time(b, 300, s(6370)), s(6300));   // a forming line read late: not after the bar's end
  b.after = s(5990);
  CHECK_EQ(osa_bar_price_time(b, 300, s(6370)), s(6000));   // the read before was before the bar
  CHECK_EQ(osa_bar_price_time(b, 300, s(5900)), s(5900));   // never in the future
}

// The file's one interval (12/24/2026): a symbol with gaps, a file with one bar only, one minute bars, a stray bar off
// the grid and a replaced file. A price may look older than it is, never newer. Scratch files only.
TEST(alpaca_osa_bar_interval_from_the_steps) {
  using Steps = std::map<std::int64_t, std::int64_t>;
  CHECK_EQ(osa_bar_interval(Steps{}), 0);
  CHECK_EQ(osa_bar_interval(Steps{{600, 1}}), 0);                       // the first steps of a day can all be gaps
  CHECK_EQ(osa_bar_interval(Steps{{300, 19}}), 0);
  CHECK_EQ(osa_bar_interval(Steps{{300, 20}}), 300);
  CHECK_EQ(osa_bar_interval(Steps{{60, 500}, {120, 40}}), 60);          // one minute bars
  CHECK_EQ(osa_bar_interval(Steps{{300, 60}, {600, 90}}), 300);         // more gaps than steps of the real interval
  CHECK_EQ(osa_bar_interval(Steps{{60, 3}, {240, 3}, {300, 5000}, {600, 80}}), 300);   // strays, as on 12/11/2026
  CHECK_EQ(osa_bar_interval(Steps{{120, 1}, {300, 19}}), 0);            // a stray in a young file: nothing is known yet
  CHECK_EQ(osa_bar_interval(Steps{{120, 1}, {300, 21}}), 300);
  CHECK_EQ(osa_bar_interval(Steps{{900, 12}, {600, 9}}), 0);            // 20 steps and more, but all of them gaps
  CHECK_EQ(osa_bar_interval(Steps{{600, 2}, {2700, 2}, {3300, 2}, {7500, 13}, {11400, 1}}), 0);   // as on 11/22/2026
}

TEST(alpaca_osa_bars_have_one_interval_for_the_file) {
  set_test_keys();
  const std::string dir = "/tmp/ooa_test_osa_bars_iv_" + std::to_string(::getpid());
  const std::string path = dir + "/2026-12-14/bars.jsonl";
  const Timestamp t0 = eastern_to_utc(Date{2026, 12, 14}, 10, 0);
  auto sec = [&](int s) { return t0 + static_cast<Timestamp>(s) * kNsPerSecond; };
  auto line = [&](const char *sym, int start, double c, int f) {   // the start in seconds from 10:00
    std::ostringstream o;
    o << "{\"k\": \"m\", \"s\": \"" << sym << "\", \"ts\": " << (t0 / kNsPerSecond + start) << ", \"c\": " << c << ", \"f\": " << f << "}\n";
    return o.str();
  };
  auto write = [&](const std::string &text, bool more) {
    std::ofstream o(path, more ? std::ios::app : std::ios::trunc);
    o << text;
  };
  FakeAlpaca fake;
  Timestamp now = 0;
  // A new poller on a new file of this text; the price time of GAP or XYZ at a second of the day (0: not from the file)
  std::unique_ptr<AlpacaLiveSource> src;
  auto open = [&](const std::string &text) {
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir + "/2026-12-14");
    write(text, false);
    AlpacaConfig cfg = test_cfg();
    cfg.underlyings = {"GAP", "XYZ"};
    cfg.osa_bars_dir = dir;
    src = std::make_unique<AlpacaLiveSource>(cfg, fake.get(), [&] { return now; });
  };
  auto at = [&](const std::string &sym, int s) {
    now = sec(s);
    const int before = src->prices_from_osa();
    auto rows = src->poll_once();
    if(src->prices_from_osa() == before) return Timestamp(0);
    for(const MarketRecord &r : rows)
      if(r.kind == MarketRecord::Kind::Underlying && r.underlying == sym) return r.quote_ts;
    return Timestamp(0);
  };
  auto bars = [&](const char *sym, int step, int n) {   // n finished bars of this length, the last one ends at 10:00
    std::string o;
    for(int i = n; i >= 1; i--) o += line(sym, -i * step, 50, 1);
    return o;
  };
  const std::string five = bars("XYZ", 300, 25);
  // GAP trades seldom: its own steps are 30 and 10 minutes, the file's bars are 5 minutes long
  open(line("GAP", -2700, 9.0, 1) + line("GAP", -900, 9.1, 1) + line("GAP", -300, 9.2, 1) + five);
  CHECK_EQ(at("GAP", 100), sec(0));     // by its own steps: 10 minutes long, stamped "now"
  CHECK_EQ(at("XYZ", 101), sec(0));
  open(line("GAP", -900, 9.1, 1) + five);   // its last bar ended 10 minutes ago: too old, Alpaca is asked for GAP only
  now = sec(20);
  src->poll_once();
  CHECK_EQ(src->prices_from_osa(), 1);
  // Too few bars in the file: the interval is not known, the bar's start counts
  open(bars("XYZ", 300, 2) + line("XYZ", 0, 50, 1));
  CHECK_EQ(at("XYZ", 130), sec(0));
  // One minute bars
  open(line("GAP", -600, 9, 1) + bars("XYZ", 60, 25) + line("GAP", -60, 9.1, 1));
  CHECK_EQ(at("XYZ", 5), sec(0));
  CHECK_EQ(at("GAP", 6), sec(0));
  // A stray bar of another symbol, 4 minutes after the one before: nothing is known while the file is young (older,
  // never newer), and no effect once the file has more bars
  const std::string stray = line("ODD", -600, 1, 1) + line("ODD", -360, 1, 1);
  open(stray + bars("XYZ", 300, 20));      // 19 steps of 5 minutes, 1 of 4: the bar's start counts, 9:55
  CHECK_EQ(at("XYZ", 20), Timestamp(0));   // over 3 minutes old: Alpaca is asked instead
  open(stray + bars("XYZ", 300, 25) + bars("ABC", 300, 25));
  CHECK_EQ(at("XYZ", 20), sec(0));
  // A stray bar of the symbol itself, 9:58: its length is not known, its start counts and not 10:03 or the time it was seen
  open(five + bars("ABC", 300, 25) + line("XYZ", -120, 60, 1));
  CHECK_EQ(at("XYZ", 20), sec(-120));
  // The file is replaced by a shorter one: read from its start, and what was there at that first read is not taken as new
  open(five + line("XYZ", 0, 53, 0));
  CHECK_EQ(at("XYZ", 70), sec(0));
  write(line("XYZ", 0, 54, 0), false);
  CHECK_EQ(at("XYZ", 90), sec(0));      // not 70: when this line was written is not known
  write(line("XYZ", 0, 55, 0), true);
  CHECK_EQ(at("XYZ", 130), sec(90));    // written since the last read
  write(line("XYZ", 0, 56, 1), true);
  CHECK_EQ(at("XYZ", 310), sec(300));   // the interval known before is kept
  std::filesystem::remove_all(dir);
}

// 12/23/2026: the poller's settings and keys change while it runs, at a poll's start; a key Alpaca refuses is told
TEST(alpaca_poller_changes_settings_and_keys_live) {
  set_test_keys();
  std::vector<std::string> keys_seen, urls;
  std::mutex mu;   // the poller asks from several threads
  FakeAlpaca fake;
  HttpGet inner = fake.get();
  HttpGet get = [&](const std::string &url, const std::vector<std::pair<std::string, std::string>> &h, std::string &body, std::string &why) {
    std::lock_guard<std::mutex> g(mu);
    for(const auto &kv : h)
      if(kv.first == "APCA-API-KEY-ID") keys_seen.push_back(kv.second);
    urls.push_back(url);
    if(h[0].second == "fake-refused") return 403;
    if(url.find("/v2/stocks/SPY/snapshot") != std::string::npos) return 200;
    return inner(url, h, body, why);
  };
  AlpacaConfig c = test_cfg();
  c.feed = "opra";
  AlpacaLiveSource src(c, get, [] { return et("2026-12-14T10:00:00"); });
  src.poll_once();
  CHECK(!keys_seen.empty());
  for(const std::string &k : keys_seen) CHECK_EQ(k, std::string("test-key-id"));
  bool ind = false;
  for(const std::string &u : urls) ind = ind || u.find("feed=indicative") != std::string::npos;
  CHECK(!ind);
  CHECK_EQ(alpaca_key_error("fake-refused", "x", get), std::string("Alpaca answered HTTP 403"));
  CHECK_EQ(alpaca_key_error("fake-new", "x", get), std::string(""));
  CHECK(!alpaca_key_error("", "x", get).empty());
  keys_seen.clear();
  urls.clear();
  AlpacaConfig n = c;
  n.feed = "indicative";
  n.underlyings.clear();   // not one of the settings it takes
  src.set_poll_settings(n);
  src.set_keys("fake-new", "fake-new-secret");
  CHECK(!src.poll_once().empty());
  CHECK(!keys_seen.empty());
  for(const std::string &k : keys_seen) CHECK_EQ(k, std::string("fake-new"));
  for(const std::string &u : urls) ind = ind || u.find("feed=indicative") != std::string::npos;
  CHECK(ind);
  CHECK_EQ(src.underlyings().size(), std::size_t(1));
}

// 12/23/2026: the far chain has its own request, marks its quotes, and its failure is not the common poll's
TEST(alpaca_far_chain) {
  set_test_keys();
  std::vector<std::string> urls;
  std::mutex mu;
  bool down = false;
  FakeAlpaca fake;
  HttpGet inner = fake.get();
  HttpGet get = [&](const std::string &url, const std::vector<std::pair<std::string, std::string>> &h, std::string &body, std::string &why) {
    std::lock_guard<std::mutex> g(mu);
    urls.push_back(url);
    if(url.find("&type=put") != std::string::npos) {
      if(down) return 500;
      body = R"({"snapshots": {"XYZ270416P00080000": {"latestQuote": {"ap": 2.10, "as": 12, "bp": 2.00, "bs": 7, "t": "2026-12-14T14:59:50Z"}}}, "next_page_token": null})";
      return 200;
    }
    return inner(url, h, body, why);
  };
  AlpacaLiveSource src(test_cfg(), get, [] { return et("2026-12-14T10:00:00"); });
  FarRange f;
  f.min_days = 60;
  f.max_days = 180;
  f.min_otm_pct = 10;
  f.max_otm_pct = 40;
  src.set_far({{"XYZ", f}});
  CHECK(src.far_once().empty());   // no price known yet: nothing asked
  CHECK(urls.empty());
  for(const MarketRecord &r : src.poll_once()) CHECK(!r.far);
  for(const std::string &u : urls) CHECK(u.find("&type=") == std::string::npos);
  auto rows = src.far_once();
  CHECK_EQ(rows.size(), std::size_t(1));
  CHECK(rows[0].far && rows[0].quote_ts == et("2026-12-14T09:59:50"));
  CHECK(urls.back().find("&type=put&expiration_date_gte=2027-02-12&expiration_date_lte=2027-06-12&strike_price_gte=60.75&strike_price_lte=91.13") != std::string::npos);
  f.keep_lo = f.keep_hi = 105;   // held, and in the money after a fall: still asked for
  src.set_far({{"XYZ", f}});
  src.far_once();
  CHECK(urls.back().find("&strike_price_lte=105.00") != std::string::npos);
  down = true;
  const int errors = src.errors();
  CHECK(src.far_once().empty());
  CHECK_EQ(src.errors(), errors + 1);
  CHECK(src.last_error().find("far chain: HTTP 500") != std::string::npos);
  CHECK(!src.poll_once().empty());
  CHECK(src.take_notices().empty());
}

// 12/23/2026: the far chain is asked after every common poll, on its own thread: an answer that hangs costs the common
// poll nothing (its polls go on, each complete), one round is out at a time, and record times never go back
TEST(alpaca_far_chain_never_holds_up_the_common_poll) {
  set_test_keys();
  std::mutex mu;
  std::condition_variable cv;
  bool hang = false;
  int far_asked = 0, far_out = 0, far_most = 0;
  FakeAlpaca fake;
  HttpGet inner = fake.get();
  HttpGet get = [&](const std::string &url, const std::vector<std::pair<std::string, std::string>> &h, std::string &body, std::string &why) {
    std::unique_lock<std::mutex> g(mu);
    if(url.find("&type=put") == std::string::npos) return inner(url, h, body, why);
    far_asked++;
    far_most = std::max(far_most, ++far_out);
    cv.notify_all();
    cv.wait(g, [&] { return !hang; });
    far_out--;
    body = R"({"snapshots": {"XYZ270416P00080000": {"latestQuote": {"ap": 2.10, "as": 12, "bp": 2.00, "bs": 7, "t": "2026-12-14T14:59:50Z"}}}, "next_page_token": null})";
    return 200;
  };
  AlpacaConfig c = test_cfg();
  c.poll_seconds = 1;
  c.max_polls = 0;
  std::atomic<Timestamp> now{et("2026-12-14T10:00:00")};
  AlpacaLiveSource src(c, get, [&] { return now.fetch_add(kNsPerSecond / 100) + kNsPerSecond / 100; });
  FarRange f;
  f.min_days = 60;
  src.set_far({{"XYZ", f}});
  Timestamp last = 0;
  int complete = 0, far_rows = 0;
  // Reads records until n polls are complete (more: also until a far record came)
  const auto read = [&](int n, bool want_far) {
    complete = far_rows = 0;
    MarketRecord r;
    while((complete < n || (want_far && !far_rows)) && src.next(r)) {
      CHECK(r.ts >= last);
      last = std::max(last, r.ts);
      if(r.poll == UnderlyingQuote::Poll::Complete) complete++;
      if(r.far) {
        far_rows++;
        CHECK_EQ(r.quote_ts, et("2026-12-14T09:59:50"));   // its own Alpaca time, whatever time it was handed out
      }
    }
  };
  src.start();
  read(4, true);
  {
    std::lock_guard<std::mutex> g(mu);
    CHECK(far_asked >= 3 && far_asked <= src.polls());   // once a poll, not every second one
    hang = true;
  }
  {
    std::unique_lock<std::mutex> g(mu);
    CHECK(cv.wait_for(g, std::chrono::seconds(30), [&] { return far_out == 1; }));
  }
  MarketRecord r;
  int asked = 0;
  {
    std::lock_guard<std::mutex> g(mu);
    asked = far_asked;
  }
  read(4, false);
  CHECK_EQ(complete, 4);   // the common poll went on, complete, while the far answer hung
  {
    std::lock_guard<std::mutex> g(mu);
    CHECK_EQ(far_asked, asked);   // no second round on top of the one that hangs
    hang = false;
  }
  cv.notify_all();
  read(2, true);
  CHECK(far_rows > 0);
  CHECK_EQ(far_most, 1);
  CHECK_EQ(src.errors(), 0);
  src.stop();   // also with a round on its way: the source ends
  while(src.next(r)) {}
}
