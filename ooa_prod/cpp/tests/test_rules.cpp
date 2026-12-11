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
// Phase 3 trading rules in whole sessions, against hand-computed values: margin buying power and margin calls,
// stop / stop limit / GTC orders, multi-leg all-or-none fills, early assignment, the daily report.
// ----------------------------------------------------------- //
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "report.h"
#include "scenario.h"
#include "strategies.h"
#include "test_main.h"

using namespace scen;

#define CHECK_MONEY(a, s) CHECK_EQ(money_text(a), std::string(s))

namespace {
const char *P95 = "XYZ261218P00095000";
const char *P90 = "XYZ261218P00090000";
const char *C100 = "XYZ261218C00100000";
const char *C105 = "XYZ261218C00105000";
const char *C110 = "XYZ261218C00110000";
const char *C120 = "XYZ261218C00120000";
const char *C90 = "XYZ261218C00090000";
OccSymbol occ(const char *s) { return *parse_occ(s); }

SessionConfig margin_cfg(const char *cash) {
  SessionConfig c = base_config();
  c.account_type = "margin";
  c.starting_cash = usd(cash);
  return c;
}
}  // namespace

TEST(margin_naked_put_buying_power) {
  // $10,000 margin account; STO 1 95 put at the 2.00 bid, S = 100, mark = mid 2.05
  //   cash 10000 + 200 - 0.65 = 10199.35; equity 10199.35 - 205 = 9994.35
  //   requirement (2.05 + max(20 - 5, 9.50)) x 100 = 1705; buying power 9994.35 - 1705 = 8289.35
  Run r(margin_cfg("10000"), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("STO", P95, 1));
  r.session.schedule_order(et("2026-12-14T10:00:02"), order("STO", P95, 6));   // 6 more: 6 x ~1705 > 8289
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "100.00"), opt("2026-12-14T10:00:00", P95, "2.00", "2.10")});
  r.session.run(src, et("2026-12-14T12:00:00"));
  AccountSummary a = r.session.account();
  CHECK(r.session.order(1)->state == OrderState::Filled);
  CHECK_MONEY(a.cash, "10199.35");
  CHECK_MONEY(a.equity, "9994.35");
  CHECK_MONEY(a.initial_requirement, "1705");
  CHECK_MONEY(a.buying_power, "8289.35");
  CHECK(r.session.order(2)->state == OrderState::Rejected);
  CHECK(r.session.order(2)->reason.find("insufficient buying power (margin") == 0);
  CHECK(!a.margin_call);
  CHECK(r.session.violations().empty());
}

TEST(margin_call_when_the_underlying_falls) {
  // STO 5 puts (initial 5 x 1705 = 8525 fits: buying power 10996.75 - 1025 - 8525 = 1446.75); XYZ falls to 80,
  // the put marks at 15.10: maintenance 5 x (15.10 + 16) x 100 = 15550 > equity 10996.75 - 7550 = 3446.75
  Run r(margin_cfg("10000"), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("STO", P95, 5));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "100.00"), opt("2026-12-14T10:00:00", P95, "2.00", "2.10"),
                    und("2026-12-15T15:00:00", "XYZ", "80.00"), opt("2026-12-15T15:00:00", P95, "15.00", "15.20")});
  r.session.run(src, et("2026-12-15T17:00:00"));
  CHECK(r.session.order(1)->state == OrderState::Filled);
  AccountSummary a = r.session.account();
  CHECK_MONEY(a.equity, "3446.75");
  CHECK_MONEY(a.maintenance_requirement, "15550");
  CHECK_MONEY(a.excess, "-12103.25");
  CHECK(a.margin_call);
  CHECK_EQ(r.events("margin_call").size(), std::size_t(1));
  CHECK(r.session.violations().empty());
}

TEST(stop_and_stop_limit_orders) {
  Run r(base_config(), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 1));   // fills 2.10
  OrderSubmit sell_stop = order("STC", C100, 1);
  sell_stop.type = "stop";
  sell_stop.stop = usd("1.50");
  r.session.schedule_order(et("2026-12-14T10:00:02"), sell_stop);
  OrderSubmit buy_stop = order("BTO", C110, 1);
  buy_stop.type = "stop";
  buy_stop.stop = usd("3.00");
  r.session.schedule_order(et("2026-12-14T10:00:03"), buy_stop);
  OrderSubmit stop_limit = order("BTO", C105, 1, "3.05");
  stop_limit.type = "stop_limit";
  stop_limit.stop = usd("3.00");
  r.session.schedule_order(et("2026-12-14T10:00:04"), stop_limit);
  VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10"), opt("2026-12-14T10:00:00", C110, "2.80", "2.90"),
                    opt("2026-12-14T10:00:00", C105, "2.80", "2.90"),
                    opt("2026-12-14T11:00:00", C100, "1.80", "1.90"),    // above the sell stop
                    opt("2026-12-14T11:30:00", C100, "1.40", "1.50"),    // sell stop triggers: fills at the 1.40 bid
                    opt("2026-12-14T12:00:00", C110, "3.00", "3.10"),    // buy stop triggers: fills at the 3.10 ask
                    opt("2026-12-14T12:00:00", C105, "3.00", "3.10"),    // stop limit triggers, ask above 3.05: waits
                    opt("2026-12-14T13:00:00", C105, "2.95", "3.05")});  // fills at 3.05
  r.session.run(src, et("2026-12-14T15:00:00"));
  CHECK(r.session.order(2)->state == OrderState::Filled);
  CHECK_MONEY(r.session.order(2)->average_price(), "1.4");
  CHECK(r.session.order(3)->state == OrderState::Filled);
  CHECK_MONEY(r.session.order(3)->average_price(), "3.1");
  CHECK(r.session.order(4)->state == OrderState::Filled);
  CHECK_MONEY(r.session.order(4)->average_price(), "3.05");
  CHECK_EQ(r.events("stop_triggered").size(), std::size_t(3));
  CHECK_MONEY(r.session.account().realized, "-70");   // bought 2.10, stopped out 1.40
  CHECK(r.session.violations().empty());
}

TEST(gtc_survives_the_close) {
  Run r(base_config(), et("2026-12-14T09:30:00"));
  OrderSubmit gtc = order("BTO", C100, 1, "1.00");
  gtc.tif = "GTC";
  r.session.schedule_order(et("2026-12-14T10:00:01"), gtc);
  r.session.schedule_order(et("2026-12-14T10:00:02"), order("BTO", C100, 1, "1.00"));   // DAY
  VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10"), opt("2026-12-15T10:00:00", C100, "0.90", "0.95")});
  r.session.run(src, et("2026-12-15T12:00:00"));
  CHECK(r.session.order(1)->state == OrderState::Filled);
  CHECK_MONEY(r.session.order(1)->average_price(), "0.95");
  CHECK(r.session.order(2)->state == OrderState::Expired);
  CHECK(r.session.violations().empty());
}

TEST(vertical_spread_all_or_none) {
  // Margin account: BTO 100 call at the 4.10 ask, STO 105 call at the 2.00 bid: net debit 2.10 per combo.
  // 2 combos: the first quote shows only 1 at the 105 bid (all or none: no fill); then 5: fills both.
  //   cash 100000 - 2 x 210 - 4 x 0.65 = 99577.40; requirement 0 (debit spread)
  Run r(margin_cfg("100000"), et("2026-12-14T09:30:00"));
  OrderSubmit v = vertical(occ(C100), occ(C105), 2);
  v.decision = {{"setup", "bull call"}};
  r.session.schedule_order(et("2026-12-14T10:00:01"), v);
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "101"), opt("2026-12-14T10:00:00", C100, "4.00", "4.10"),
                    opt("2026-12-14T10:00:00", C105, "2.00", "2.10", 1, 10), opt("2026-12-14T10:30:00", C105, "2.00", "2.10", 5, 10)});
  r.session.run(src, et("2026-12-14T12:00:00"));
  const Order *o = r.session.order(1);
  CHECK(o && o->state == OrderState::Filled);
  CHECK_EQ(r.events("fill").size(), std::size_t(1));
  CHECK(r.events("fill")[0].find("\"time\": \"2026-12-14T10:30:00\"") != std::string::npos);
  CHECK(r.events("fill")[0].find("\"net\": 2.1") != std::string::npos);
  CHECK_MONEY(r.session.account().cash, "99577.4");
  CHECK_MONEY(r.session.account().initial_requirement, "0");
  CHECK_EQ(r.session.ledger().position(std::string("O:") + C105), std::int64_t(-2));
  // The same order in a cash account is refused (a short leg)
  Run c(base_config(), et("2026-12-14T09:30:00"));
  c.session.schedule_order(et("2026-12-14T10:00:01"), vertical(occ(C100), occ(C105), 1));
  VectorSource src2({opt("2026-12-14T10:00:00", C100, "4.00", "4.10"), opt("2026-12-14T10:00:00", C105, "2.00", "2.10")});
  c.session.run(src2, et("2026-12-14T12:00:00"));
  CHECK_EQ(c.session.order(1)->reason, std::string("multi-leg orders with short legs need a margin account"));
  CHECK(r.session.violations().empty() && c.session.violations().empty());
}

TEST(iron_condor_credit_limit) {
  // Legs: buy 90 put 0.60 ask, sell 95 put 1.20 bid, sell 110 call 1.00 bid, buy 120 call 0.20 ask: net -1.40.
  // Limit -1.50 (a credit of at least 1.50): waits; the 110 call bid rises to 1.10: net -1.50 fills.
  //   cash 100000 + 150 - 4 x 0.65 = 100147.40; requirement max(5, 10) x 100 = 1000
  Run r(margin_cfg("100000"), et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), iron_condor(occ(P90), occ(P95), occ(C110), occ(C120), 1, usd("-1.50")));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "101"), opt("2026-12-14T10:00:00", P90, "0.50", "0.60"),
                    opt("2026-12-14T10:00:00", P95, "1.20", "1.30"), opt("2026-12-14T10:00:00", C110, "1.00", "1.10"),
                    opt("2026-12-14T10:00:00", C120, "0.10", "0.20"), opt("2026-12-14T11:00:00", C110, "1.10", "1.20")});
  r.session.run(src, et("2026-12-14T12:00:00"));
  CHECK(r.session.order(1)->state == OrderState::Filled);
  CHECK(r.events("fill").size() == 1 && r.events("fill")[0].find("\"net\": -1.5") != std::string::npos);
  CHECK_MONEY(r.session.account().cash, "100147.4");
  CHECK_MONEY(r.session.account().initial_requirement, "1000");
  CHECK(r.session.violations().empty());
}

TEST(early_assignment_before_a_dividend) {
  // Short 90 call (S = 100) sold at the 10.05 bid, marked 10.10: time value 0.10 < the 0.50 dividend going ex
  // the next day: assigned at the close (p = 1). Cash: +1005 - 0.65, then -1000 (call at intrinsic) + 10000
  // (100 shares sold at 100) = net strike 9000; option realized 1005 - 1000 = 5; short 100 shares
  SessionConfig cfg = margin_cfg("100000");
  cfg.early.enabled = true;
  cfg.early.p_dividend = 1.0;
  cfg.early.p_deep_itm = 0.0;
  cfg.dividends = {{"XYZ", Date{2026, 12, 15}, usd("0.50")}};
  Run r(cfg, et("2026-12-14T09:30:00"));
  r.session.schedule_order(et("2026-12-14T10:00:01"), order("STO", C90, 1));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "100"), opt("2026-12-14T10:00:00", C90, "10.05", "10.15")});
  r.session.run(src, et("2026-12-14T17:00:00"));
  CHECK_EQ(r.events("early_assignment").size(), std::size_t(1));
  CHECK_EQ(r.session.ledger().position(std::string("O:") + C90), std::int64_t(0));
  CHECK_EQ(r.session.ledger().position("S:XYZ"), std::int64_t(-100));
  CHECK_MONEY(r.session.account().cash, "110004.35");   // 100000 + 1004.35 + 9000
  CHECK_MONEY(r.session.account().realized, "5");
  CHECK(r.session.violations().empty());
  // No dividend and a probability of 0: no assignment
  cfg.dividends.clear();
  Run n(cfg, et("2026-12-14T09:30:00"));
  n.session.schedule_order(et("2026-12-14T10:00:01"), order("STO", C90, 1));
  VectorSource src2({und("2026-12-14T10:00:00", "XYZ", "100"), opt("2026-12-14T10:00:00", C90, "10.05", "10.15")});
  n.session.run(src2, et("2026-12-14T17:00:00"));
  CHECK(n.events("early_assignment").empty());
}

namespace {
std::string deep_itm_session(std::uint64_t seed) {
  SessionConfig cfg = margin_cfg("1000000");
  cfg.early.enabled = true;
  cfg.early.p_deep_itm = 0.5;
  cfg.early.seed = seed;
  std::ostringstream j;
  Session s(cfg, j, et("2026-12-14T09:30:00"));
  s.schedule_order(et("2026-12-14T10:00:01"), order("STO", "XYZ261218P00120000", 20));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "100"), opt("2026-12-14T10:00:00", "XYZ261218P00120000", "20.00", "20.06", 50, 50)});
  s.run(src, et("2026-12-16T17:00:00"));
  return j.str();
}
}  // namespace

TEST(early_assignment_is_seeded) {
  // Deep ITM puts (time value 0.03 < 0.05), p = 0.5 per contract per close: the same seed gives the same journal
  std::string a = deep_itm_session(11), b = deep_itm_session(11);
  CHECK(a == b);
  CHECK(a.find("\"event\": \"early_assignment\"") != std::string::npos);
}

TEST(daily_report) {
  const char *t = std::getenv("TMPDIR");
  std::string path = std::string(t && *t ? t : "/tmp") + "/ooa_test_report_" + std::to_string(::getpid()) + ".jsonl";
  {
    std::ofstream j(path);
    Session s(base_config(), j, et("2026-12-14T09:30:00"));
    s.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 2));
    s.schedule_order(et("2026-12-15T10:00:01"), order("STC", C100, 1));
    s.schedule_order(et("2026-12-15T10:00:02"), order("BTO", C100, 1, "0.01"));   // never fills: expires
    VectorSource src({opt("2026-12-14T10:00:00", C100, "2.00", "2.10"), opt("2026-12-15T10:00:00", C100, "1.50", "1.60"),
                      opt("2026-12-16T10:00:00", C100, "2.50", "2.60")});
    s.run(src, et("2026-12-16T17:00:00"));
  }
  RunReport r;
  CHECK(build_report(path, r));
  CHECK_EQ(r.days.size(), std::size_t(3));
  if(r.days.size() == 3) {
    CHECK_EQ(r.days[0].date, std::string("2026-12-14"));
    CHECK_EQ(r.days[0].fills, 1);
    CHECK_MONEY(r.days[0].equity, "99988.7");    // 100000 - 421.30 + 2 x 2.05 x 100
    CHECK_MONEY(r.days[1].equity, "99883.05");   // sold 1 at 1.50 (+149.35), 1 marked 1.55
    CHECK_MONEY(r.days[2].equity, "99983.05");   // 1 marked 2.55
  }
  CHECK_MONEY(r.max_drawdown, "105.65");   // peak 99988.70 to 99883.05
  CHECK_EQ(r.orders_by_outcome["filled"], 2);
  CHECK_EQ(r.orders_by_outcome["expired"], 1);
  CHECK(format_report(r).find("max drawdown 105.65") != std::string::npos);
  std::filesystem::remove(path);
}

int main() { return ooa_test::run_all(); }
