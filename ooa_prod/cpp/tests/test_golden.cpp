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
// Golden scenarios: hand-computed cash, positions and P&L for whole sessions. The session checks the ledger
// invariants after every event (check_invariants); every scenario also requires no violations.
// ----------------------------------------------------------- //
#include <cstdlib>
#include <filesystem>
#include <memory>

#include <unistd.h>

#include "chain_store.h"
#include "scenario.h"
#include "test_main.h"

using namespace scen;

#define CHECK_MONEY(a, s) CHECK_EQ(money_text(a), std::string(s))

namespace {
const char *C100 = "XYZ261218C00100000";
const char *P95 = "XYZ261218P00095000";
}  // namespace

TEST(long_call_held_to_itm_expiry_is_exercised) {
  // BTO 2 at the 2.10 ask (fees 2 x 0.65); XYZ closes 104.50 on expiry day: exercise 200 shares at 100.
  //   cash 100000 - 420 - 1.30 - 20000 = 79578.70; option realized (4.50 - 2.10) x 200 = 480
  //   shares 200, basis 104.50 x 200 = 20900; equity 79578.70 + 20900 = 100478.70 = 100000 + 480 - 1.30
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 2));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "101.00"), opt("2026-12-14T10:00:00", C100, "2.00", "2.10"),
                    und("2026-12-18T15:59:00", "XYZ", "104.50"), und("2026-12-18T16:00:00", "XYZ", "104.50")});
  r.session.run(src);
  AccountSummary a = r.session.account();
  CHECK_MONEY(a.cash, "79578.7");
  CHECK_MONEY(a.realized, "480");
  CHECK_MONEY(a.fees, "1.3");
  CHECK_EQ(r.session.ledger().position("S:XYZ"), std::int64_t(200));
  CHECK_EQ(r.session.ledger().position(std::string("O:") + C100), std::int64_t(0));
  CHECK_MONEY(r.session.ledger().basis("S:XYZ"), "20900");
  CHECK_MONEY(a.equity, "100478.7");
  CHECK_EQ(r.events("exercise").size(), std::size_t(1));
  CHECK(r.session.violations().empty());
}

TEST(short_put_is_assigned) {
  // STO 1 95 put at the 1.50 bid: cash +150 - 0.65; collateral 9500 while open. XYZ settles 92: assigned,
  // buy 100 at 95 net (close the put at its 3.00 intrinsic, buy shares at 92).
  //   cash 100000 + 149.35 - 9500 = 90649.35; realized 150 - 300 = -150; shares 100 at 92 (basis 9200)
  //   equity 90649.35 + 9200 = 99849.35 = 100000 - 150 - 0.65
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("STO", P95, 1));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "97.00"), opt("2026-12-14T10:00:00", P95, "1.50", "1.60"),
                    und("2026-12-16T10:00:00", "XYZ", "94.00"), und("2026-12-18T16:00:00", "XYZ", "92.00")});
  Price collateral_mid = 0, bp_mid = 0;
  r.session.set_hook([&](Session &s, const Event &e, Timestamp) {
    if(e.ts == et("2026-12-16T10:00:00")) {
      collateral_mid = s.account().collateral;
      bp_mid = s.account().buying_power;
    }
  });
  r.session.run(src);
  AccountSummary a = r.session.account();
  CHECK_MONEY(collateral_mid, "9500");
  CHECK_MONEY(bp_mid, "90649.35");
  CHECK_MONEY(a.cash, "90649.35");
  CHECK_MONEY(a.realized, "-150");
  CHECK_EQ(r.session.ledger().position("S:XYZ"), std::int64_t(100));
  CHECK_MONEY(r.session.ledger().basis("S:XYZ"), "9200");
  CHECK_MONEY(a.collateral, "0");
  CHECK_MONEY(a.equity, "99849.35");
  CHECK_EQ(r.events("assignment").size(), std::size_t(1));
  CHECK(r.session.violations().empty());
}

TEST(partial_fill_then_cancel) {
  // BTO 5 limit 2.10; 3 shown at the ask: 3 fill (fees 1.95); the ask moves to 2.20 (over the limit): nothing
  // more; cancel at 11:00: cancelled with 3 filled, 2 unfilled, nothing held back.
  //   cash 100000 - 630 - 1.95 = 99368.05
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 5, "2.10"));
  r.session.schedule_cancel(et("2026-12-14T11:00:00"), 1);
  Price reserved_mid = -1;
  r.session.set_hook([&](Session &s, const Event &e, Timestamp) {
    if(e.ts == et("2026-12-14T10:30:00")) reserved_mid = s.account().reserved;
  });
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "101.00"), opt("2026-12-14T10:00:00", C100, "2.00", "2.10", 10, 3),
                    opt("2026-12-14T10:30:00", C100, "2.10", "2.20", 10, 10)});
  r.session.run(src, et("2026-12-14T12:00:00"));   // stop before the expiry settles the 3 calls
  const Order *o = r.session.order(1);
  CHECK(o != nullptr);
  if(!o) return;
  CHECK(o->state == OrderState::Cancelled);
  CHECK_EQ(o->filled, std::int64_t(3));
  CHECK_EQ(o->remaining(), std::int64_t(2));
  CHECK_MONEY(reserved_mid, "421.3");   // 2 x 210 + 2 x 0.65 held for the rest
  CHECK_MONEY(r.session.account().reserved, "0");
  CHECK_MONEY(r.session.account().cash, "99368.05");
  CHECK_EQ(r.session.ledger().position(std::string("O:") + C100), std::int64_t(3));
  CHECK_EQ(r.events("fill").size(), std::size_t(1));
  CHECK_EQ(r.events("cancelled").size(), std::size_t(1));
  CHECK(r.session.violations().empty());
}

TEST(market_order_rejections) {
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T09:45:00"), order("BTO", C100, 1));   // no quote yet
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 1));   // fills at 0.10
  r.session.schedule_order(et("2026-12-14T10:30:01"), order("STC", C100, 1));   // zero bid
  VectorSource src({opt("2026-12-14T10:00:00", C100, "0.05", "0.10"), opt("2026-12-14T10:30:00", C100, "0", "0.05", 0, 10)});
  r.session.run(src);
  CHECK(r.session.order(1)->state == OrderState::Rejected);
  CHECK_EQ(r.session.order(1)->reason, std::string("no quote (market order)"));
  CHECK(r.session.order(2)->state == OrderState::Filled);
  CHECK(r.session.order(3)->state == OrderState::Rejected);
  CHECK_EQ(r.session.order(3)->reason, std::string("zero bid (market order)"));
  CHECK(r.session.violations().empty());
}

TEST(liquidity_floor_and_position_rules) {
  SessionConfig cfg = base_config();
  cfg.fill.min_open_interest = 1000;
  cfg.fill.min_volume = 100;
  Run r(cfg, et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 1));   // OI 500 < 1000: rejected
  r.session.schedule_order(et("2026-12-14T10:30:01"), order("BTO", C100, 1));   // OI 1500, vol 50 < 100: rejected
  r.session.schedule_order(et("2026-12-14T11:00:01"), order("BTO", C100, 1));   // passes
  r.session.schedule_order(et("2026-12-14T11:30:01"), order("STC", C100, 2));   // only 1 long
  r.session.schedule_order(et("2026-12-14T11:30:02"), order("BTC", C100, 1));   // not short
  r.session.schedule_order(et("2026-12-14T11:30:03"), order("STO", C100, 1));   // long: must STC
  r.session.schedule_order(et("2026-12-14T12:00:01"), order("STC", C100, 1));   // a close ignores the floor
  VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10", 10, 10, 500, 500),
                    opt("2026-12-14T10:30:00", C100, "2.00", "2.10", 10, 10, 1500, 50),
                    opt("2026-12-14T11:00:00", C100, "2.00", "2.10", 10, 10, 1500, 500),
                    opt("2026-12-14T12:00:00", C100, "2.20", "2.30", 10, 10, 10, 10)});
  r.session.run(src);
  CHECK(r.session.order(1)->reason.find("open interest 500 below floor 1000") != std::string::npos);
  CHECK(r.session.order(2)->reason.find("volume 50 below floor 100") != std::string::npos);
  CHECK(r.session.order(3)->state == OrderState::Filled);
  CHECK_EQ(r.session.order(4)->reason, std::string("not enough long contracts to close"));
  CHECK_EQ(r.session.order(5)->reason, std::string("not enough short contracts to close"));
  CHECK_EQ(r.session.order(6)->reason, std::string("position is long: close it with STC"));
  CHECK(r.session.order(7)->state == OrderState::Filled);
  // bought 2.10, sold 2.20: realized +10, fees 1.30
  CHECK_MONEY(r.session.account().realized, "10");
  CHECK_MONEY(r.session.account().cash, "100008.7");
  CHECK(r.session.violations().empty());
}

TEST(day_limit_order_expires_at_close) {
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 1, "1.50"));
  VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10"), opt("2026-12-14T15:00:00", C100, "1.80", "1.90"),
                    opt("2026-12-15T10:00:00", C100, "1.20", "1.30")});   // next day: too late
  r.session.run(src);
  CHECK(r.session.order(1)->state == OrderState::Expired);
  CHECK_EQ(r.session.order(1)->filled, std::int64_t(0));
  CHECK_EQ(r.events("expired").size(), std::size_t(1));
  CHECK_EQ(r.events("end_of_day").size(), std::size_t(1));
  CHECK_MONEY(r.session.account().cash, "100000");
  CHECK(r.session.violations().empty());
}

TEST(index_option_cash_settles) {
  // SPXW (PM, cash): BTO 1 6000 call at 10.00; settles 6012.34: cash +12.34 x 100 = 1234; realized 234
  const char *SPXW = "SPXW261218C06000000";
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", SPXW, 1));
  VectorSource src({opt("2026-12-14T10:00:00", SPXW, "9.80", "10.00"), und("2026-12-18T16:00:00", "SPX", "6012.34")});
  r.session.run(src);
  AccountSummary a = r.session.account();
  CHECK_MONEY(a.realized, "234");
  CHECK_MONEY(a.cash, "100233.35");   // 100000 - 1000 - 0.65 + 1234
  CHECK_EQ(r.events("cash_settlement").size(), std::size_t(1));
  CHECK(r.session.ledger().open_instruments().empty());
  CHECK(r.session.violations().empty());
}

TEST(otm_long_expires_worthless_and_buying_power) {
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 3));
  r.session.schedule_order(et("2026-12-14T10:00:02"), order("BTO", C100, 5000));   // 5000 x 210 > cash
  VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10", 10, 10000), und("2026-12-18T16:00:00", "XYZ", "99.99")});
  r.session.run(src);
  CHECK(r.session.order(2)->reason.find("insufficient buying power") == 0);
  CHECK_MONEY(r.session.account().realized, "-630");
  CHECK_MONEY(r.session.account().cash, "99368.05");
  CHECK_EQ(r.events("expired_worthless").size(), std::size_t(1));
  CHECK(r.session.violations().empty());
}

TEST(covered_call_after_exercise) {
  // Exercise leaves 200 shares; STO 2 calls is then covered (a third is not)
  const char *C110 = "XYZ270115C00110000";
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 2));
  r.session.schedule_order(et("2026-12-21T10:00:01"), order("STO", C110, 2));
  r.session.schedule_order(et("2026-12-21T10:00:02"), order("STO", C110, 1));
  VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10"), und("2026-12-18T16:00:00", "XYZ", "104.50"),
                    opt("2026-12-21T10:00:00", C110, "1.00", "1.10")});
  r.session.run(src);
  CHECK(r.session.order(2)->state == OrderState::Filled);
  CHECK_EQ(r.session.order(3)->reason, std::string("naked short call not allowed in a cash account"));
  CHECK(r.session.violations().empty());
}

namespace {
std::string synthetic_journal(std::uint64_t seed) {
  SyntheticConfig cfg;
  cfg.seed = seed;
  cfg.start = Date{2026, 12, 7};
  cfg.expiries = {Date{2026, 12, 11}, Date{2026, 12, 18}};
  cfg.days = 5;
  SyntheticSource src(cfg);
  std::ostringstream j;
  Session s(base_config(), j, et("2026-12-07T09:30:00"));
  s.schedule_order(et("2026-12-07T10:00:00"), order("BTO", "SYN261211C00100000", 2));
  s.schedule_order(et("2026-12-07T10:00:00"), order("STO", "SYN261218P00095000", 1));
  s.schedule_order(et("2026-12-08T11:00:00"), order("BTO", "SYN261218C00105000", 3, "0.50"));
  s.schedule_order(et("2026-12-09T14:00:00"), order("STC", "SYN261211C00100000", 1));
  s.run(src);
  if(!s.violations().empty()) return "violations";
  return j.str();
}
}  // namespace

TEST(replay_determinism_byte_identical) {
  std::string a = synthetic_journal(7), b = synthetic_journal(7), c = synthetic_journal(8);
  CHECK(a.size() > 1000);
  CHECK(a == b);
  CHECK(a != c);   // a different seed is a different session
}

TEST(csv_and_db_replays_match) {
  // The same records replayed from a CSV round trip and from the DataReel store give the same journal
  SyntheticConfig cfg;
  cfg.start = Date{2026, 12, 7};
  cfg.expiries = {Date{2026, 12, 11}};
  cfg.days = 3;
  SyntheticSource syn(cfg);
  std::vector<MarketRecord> rows = read_all(syn);
  std::vector<MarketRecord> parsed;
  for(const auto &rec : rows) {
    MarketRecord p;
    CHECK(parse_csv_record(rec.csv(), p));
    parsed.push_back(p);
  }
  auto run_with = [&](MarketDataSource &src) {
    std::ostringstream j;
    Session s(base_config(), j, rows.front().ts);
    s.schedule_order(et("2026-12-07T10:00:00"), order("BTO", "SYN261211C00100000", 2));
    s.run(src);
    return j.str();
  };
  VectorSource mem(rows), csv(parsed);
  std::string a = run_with(mem), b = run_with(csv);
  CHECK(a == b);
  const char *t = std::getenv("TMPDIR");
  std::string dir = std::string(t && *t ? t : "/tmp") + "/ooa_test_golden_db_" + std::to_string(::getpid());
  {
    ChainStore store;
    CHECK(store.open(dir, true));
    VectorSource again(rows);
    CHECK_EQ(import_source(again, store), std::int64_t(rows.size()));
    DbReplaySource db(store);
    std::string c = run_with(db);
    CHECK(a == c);
  }
  std::filesystem::remove_all(dir);
}

int main() { return ooa_test::run_all(); }
