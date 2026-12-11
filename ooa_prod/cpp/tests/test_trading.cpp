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
// The fill simulator, the liquidity floor, fees and the orders script.
// ----------------------------------------------------------- //
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "scenario.h"
#include "test_main.h"

using namespace scen;

namespace {
Order mk(Intent in, OrderType t, std::int64_t qty, const char *limit = "0") {
  Order o;
  o.contract = *parse_occ("XYZ261218C00100000");
  o.intent = in;
  o.type = t;
  o.quantity = qty;
  o.limit = usd(limit);
  return o;
}
QuoteUpdate q(const char *bid, const char *ask, std::int64_t bs = 10, std::int64_t as = 10) {
  QuoteUpdate u;
  u.contract = *parse_occ("XYZ261218C00100000");
  u.bid = usd(bid);
  u.ask = usd(ask);
  u.bid_size = bs;
  u.ask_size = as;
  return u;
}
}  // namespace

TEST(buys_at_ask_sells_at_bid_never_mid) {
  FillConfig c;
  FillDecision d = simulate_fill(mk(Intent::BTO, OrderType::Market, 5), q("2.00", "2.10"), c);
  CHECK_EQ(d.qty, std::int64_t(5));
  CHECK_EQ(d.price, usd("2.10"));
  d = simulate_fill(mk(Intent::STC, OrderType::Market, 5), q("2.00", "2.10"), c);
  CHECK_EQ(d.price, usd("2.00"));
}

TEST(slippage_and_limits) {
  FillConfig c;
  c.slippage_ticks = 2;
  FillDecision d = simulate_fill(mk(Intent::BTO, OrderType::Market, 1), q("2.00", "2.10"), c);
  CHECK_EQ(d.price, usd("2.12"));
  d = simulate_fill(mk(Intent::STO, OrderType::Market, 1), q("2.00", "2.10"), c);
  CHECK_EQ(d.price, usd("1.98"));
  // A limit caps the slipped price; no fill when the quote is through the limit
  d = simulate_fill(mk(Intent::BTO, OrderType::Limit, 1, "2.11"), q("2.00", "2.10"), c);
  CHECK_EQ(d.price, usd("2.11"));
  d = simulate_fill(mk(Intent::BTO, OrderType::Limit, 1, "2.05"), q("2.00", "2.10"), c);
  CHECK_EQ(d.qty, std::int64_t(0));
  CHECK_EQ(d.why_not, std::string("ask above limit"));
  d = simulate_fill(mk(Intent::STC, OrderType::Limit, 1, "1.99"), q("2.00", "2.10"), c);
  CHECK_EQ(d.price, usd("1.99"));
  d = simulate_fill(mk(Intent::STC, OrderType::Market, 1), q("0.01", "0.05"), c);   // 0.01 - 0.02 <= 0
  CHECK_EQ(d.qty, std::int64_t(0));
}

TEST(size_cap_by_displayed_size) {
  FillConfig c;
  CHECK_EQ(simulate_fill(mk(Intent::BTO, OrderType::Market, 25), q("2.00", "2.10", 10, 7), c).qty, std::int64_t(7));
  CHECK_EQ(simulate_fill(mk(Intent::STO, OrderType::Market, 25), q("2.00", "2.10", 4, 7), c).qty, std::int64_t(4));
  CHECK_EQ(simulate_fill(mk(Intent::BTO, OrderType::Market, 25), q("2.00", "2.10", 10, -1), c).qty, std::int64_t(25));
  c.cap_by_displayed_size = false;
  CHECK_EQ(simulate_fill(mk(Intent::BTO, OrderType::Market, 25), q("2.00", "2.10", 10, 7), c).qty, std::int64_t(25));
  CHECK_EQ(simulate_fill(mk(Intent::STO, OrderType::Market, 1), q("0", "0.05", 0, 7), c).why_not, std::string("zero bid"));
  CHECK_EQ(simulate_fill(mk(Intent::BTO, OrderType::Market, 1), q("0", "0", 0, 0), c).why_not, std::string("no ask"));
}

TEST(liquidity_floor_rules) {
  FillConfig c;
  QuoteUpdate u = q("2.00", "2.10");
  CHECK_EQ(liquidity_floor(u, c), std::string(""));   // no floor
  c.min_open_interest = 100;
  CHECK(liquidity_floor(u, c).find("unknown") != std::string::npos);   // OI unknown (-1)
  c.unknown_passes = true;
  CHECK_EQ(liquidity_floor(u, c), std::string(""));
  u.open_interest = 99;
  CHECK(liquidity_floor(u, c).find("below floor") != std::string::npos);
  u.open_interest = 100;
  c.min_volume = 10;
  u.volume = 9;
  CHECK(liquidity_floor(u, c).find("volume 9") != std::string::npos);
}

TEST(fee_schedule_from_config) {
  const char *t = std::getenv("TMPDIR");
  std::string path = std::string(t && *t ? t : "/tmp") + "/ooa_test_fees_" + std::to_string(::getpid()) + ".cfg";
  std::ofstream(path) << "# fees\nper_contract = 0.50\nmin_per_order = 1.00\nregulatory_per_contract = 0.03\n"
                         "assignment_fee = 5\n";
  FeeSchedule f;
  std::string err;
  CHECK(f.load(path, &err));
  CHECK_EQ(f.per_contract, usd("0.50"));
  CHECK_EQ(f.assignment_fee, usd("5"));
  CHECK_EQ(f.exercise_fee, Price(0));
  CHECK_EQ(money_text(f.fill_fee(1, true)), std::string("1.03"));    // floor 1.00 + 0.03
  CHECK_EQ(money_text(f.fill_fee(1, false)), std::string("0.53"));   // later fills: no floor
  CHECK_EQ(money_text(f.fill_fee(4, true)), std::string("2.12"));
  std::ofstream(path) << "per_contract = abc\n";
  FeeSchedule g;
  CHECK(!g.load(path, &err));
  CHECK(!g.load(path + ".missing", &err));
  std::filesystem::remove(path);
}

TEST(orders_script_round_trip) {
  const char *t = std::getenv("TMPDIR");
  std::string path = std::string(t && *t ? t : "/tmp") + "/ooa_test_orders_" + std::to_string(::getpid()) + ".csv";
  OrderSubmit a = order("BTO", "XYZ261218C00100000", 2, "2.10");
  a.tag = "t1";
  a.decision = {{"call_put_ratio", "3.2"}, {"tag", "heavy_calls"}};
  OrderSubmit b = order("STC", "XYZ261218C00100000", 1);
  b.decision.clear();
  std::ofstream(path) << orders_csv_header() << "\n"
                      << orders_csv_row(et("2026-12-14T10:00:00"), a) << "\n"
                      << "# comment\n"
                      << orders_csv_row(et("2026-12-14T11:00:00"), b) << "\n";
  std::vector<std::pair<Timestamp, OrderSubmit>> got;
  std::string err;
  CHECK(load_orders_csv(path, got, &err));
  CHECK_EQ(got.size(), std::size_t(2));
  if(got.size() == 2) {
    CHECK_EQ(got[0].first, et("2026-12-14T10:00:00"));
    CHECK_EQ(got[0].second.limit, usd("2.10"));
    CHECK_EQ(got[0].second.tag, std::string("t1"));
    CHECK_EQ(got[0].second.decision.size(), std::size_t(2));
    CHECK_EQ(got[0].second.decision[0].second, std::string("3.2"));
    CHECK_EQ(got[1].second.limit, Price(0));
    CHECK_EQ(got[1].second.intent, std::string("STC"));
  }
  std::ofstream(path) << "2026-12-14T10:00:00,BUY,XYZ261218C00100000,1\n";
  got.clear();
  CHECK(!load_orders_csv(path, got, &err));
  CHECK(err.find("intent") != std::string::npos);
  std::filesystem::remove(path);
}

int main() { return ooa_test::run_all(); }
