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
#include <cstdlib>
#include <map>
#include <thread>

#include <cmath>

#include "alpaca.h"
#include "calendar.h"
#include "gxdlcode.h"
#include "gxsocket.h"
#include "http_api.h"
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
  CHECK_EQ(rows.size(), std::size_t(4));   // the stock + 3 contracts over 2 pages
  CHECK(fake.saw_headers);
  CHECK_EQ(fake.calls.load(), 3);
  if(rows.size() == 4) {
    CHECK(rows[0].kind == MarketRecord::Kind::Underlying);
    CHECK_EQ(rows[1].open_interest, std::int64_t(1500));
  }
  auto again = src.poll_once();   // same wall time: still strictly later
  CHECK(!again.empty() && again[0].ts > rows[0].ts);
  // The polled underlyings change while it runs (model cores added / removed)
  src.set_underlyings({});
  CHECK(src.poll_once().empty());
  src.set_underlyings({"XYZ"});
  CHECK_EQ(src.poll_once().size(), std::size_t(4));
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
  AlpacaLiveSource src(cfg, fake.get(), [] { return SimClock::system_wall(); });
  SessionConfig sc = base_config();
  sc.live = true;
  std::ostringstream j;
  Session s(sc, j, SimClock::system_wall());
  ApiServer api(s, "");
  CHECK_EQ(api.start(0), 0);
  std::atomic<bool> ordered{false};
  s.set_hook([&](Session &ss, const Event &e, Timestamp) {
    if(!ordered && e.type() == EventType::Quote && std::get<QuoteUpdate>(e.payload).contract.to_compact() == "XYZ261218C00100000") {
      ss.submit(order("BTO", "XYZ261218C00100000", 2));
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
  CHECK_EQ(rows.size(), std::size_t(4));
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
    if(r.kind == MarketRecord::Kind::Underlying) under++;
  CHECK_EQ(under, 2);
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
  CHECK(src.last_error().find(std::getenv(cfg.key_env.c_str())) == std::string::npos);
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
