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
// Reg T strategy-based margin against hand-computed requirements (CBOE formulas, see portfolio/margin.h).
// ----------------------------------------------------------- //
#include "margin.h"
#include "scenario.h"
#include "test_main.h"

using namespace scen;

namespace {
MarginPosition pos(const char *occ, std::int64_t qty, const char *mark) {
  return MarginPosition{*parse_occ(occ), qty, 100, usd(mark)};
}
MarginInputs at(std::vector<MarginPosition> p, const char *spot, std::int64_t shares = 0) {
  MarginInputs in;
  in.options = std::move(p);
  in.spots["XYZ"] = usd(spot);
  if(shares) in.shares["XYZ"] = shares;
  return in;
}
std::string req(const MarginInputs &in) { return money_text(compute_margin(in).option_requirement); }
}  // namespace

TEST(naked_short_put) {
  // S=100, K=95, premium 2.00: 20% x 100 - 5 OTM = 15 vs 10% x 95 = 9.50 -> 15 + 2 = 17 x 100 = 1700
  CHECK_EQ(req(at({pos("XYZ261218P00095000", -1, "2.00")}, "100")), std::string("1700"));
  // Far OTM: K=70, premium 0.10: 20 - 30 < 0 -> 10% x 70 = 7 -> 7.10 x 100 = 710
  CHECK_EQ(req(at({pos("XYZ261218P00070000", -1, "0.10")}, "100")), std::string("710"));
  // Three contracts
  CHECK_EQ(req(at({pos("XYZ261218P00095000", -3, "2.00")}, "100")), std::string("5100"));
}

TEST(naked_short_call) {
  // S=100, K=110, premium 1.00: 20 - 10 = 10 vs 10% x 100 = 10 -> 11 x 100 = 1100
  CHECK_EQ(req(at({pos("XYZ261218C00110000", -1, "1.00")}, "100")), std::string("1100"));
  // ITM K=90, premium 11: 20 - 0 = 20 -> 31 x 100 = 3100
  CHECK_EQ(req(at({pos("XYZ261218C00090000", -1, "11.00")}, "100")), std::string("3100"));
}

TEST(broad_index_uses_15_percent) {
  // SPX 6000, short 5800 put at 20: 15% x 6000 - 200 = 700 vs 10% x 5800 = 580 -> 720 x 100 = 72000
  MarginInputs in;
  in.options = {MarginPosition{*parse_occ("SPXW261218P05800000"), -1, 100, usd("20")}};
  in.spots["SPX"] = usd("6000");
  CHECK_EQ(money_text(compute_margin(in).option_requirement), std::string("72000"));
}

TEST(vertical_spreads) {
  // Credit put spread: short 95, long 90: width 5 x 100 = 500
  CHECK_EQ(req(at({pos("XYZ261218P00095000", -1, "2.00"), pos("XYZ261218P00090000", 1, "0.80")}, "100")), std::string("500"));
  // Credit call spread: short 105, long 110: 500
  CHECK_EQ(req(at({pos("XYZ261218C00105000", -2, "2.00"), pos("XYZ261218C00110000", 2, "0.80")}, "100")), std::string("1000"));
  // Debit call spread: long 100, short 105: 0
  CHECK_EQ(req(at({pos("XYZ261218C00100000", 1, "4.00"), pos("XYZ261218C00105000", -1, "2.00")}, "100")), std::string("0"));
  // A long expiring before the short does not cover it: naked
  CHECK_EQ(req(at({pos("XYZ261218C00110000", -1, "1.00"), pos("XYZ261211C00120000", 1, "0.10")}, "100")), std::string("1100"));
}

TEST(calendar_spread) {
  // Short near 100 call, long far 100 call: risk 0 (long expires later, same strike)
  CHECK_EQ(req(at({pos("XYZ261218C00100000", -1, "3.00"), pos("XYZ270115C00100000", 1, "5.00")}, "100")), std::string("0"));
}

TEST(iron_condor_takes_the_larger_side) {
  // Put side 95/90 (5) and call side 110/120 (10): max = 10 x 100 = 1000
  MarginInputs in = at({pos("XYZ261218P00090000", 1, "0.50"), pos("XYZ261218P00095000", -1, "1.20"),
                        pos("XYZ261218C00110000", -1, "1.00"), pos("XYZ261218C00120000", 1, "0.20")},
                       "100");
  MarginResult m = compute_margin(in);
  CHECK_EQ(money_text(m.option_requirement), std::string("1000"));
  CHECK_EQ(m.lines.size(), std::size_t(1));
  if(!m.lines.empty()) CHECK_EQ(m.lines[0].kind, std::string("condor"));
}

TEST(short_straddle) {
  // S=100, K=100 call and put at 3.00 each: each 20 + 3 = 23 (2300); straddle = 2300 + the other premium 300 = 2600
  CHECK_EQ(req(at({pos("XYZ261218C00100000", -1, "3.00"), pos("XYZ261218P00100000", -1, "3.00")}, "100")), std::string("2600"));
  // Strangle 110 call 1.00 (1100) and 90 put 1.00 (20 - 10 = 10 vs 9 -> 11 -> 1100): 1100 + 100 = 1200
  CHECK_EQ(req(at({pos("XYZ261218C00110000", -1, "1.00"), pos("XYZ261218P00090000", -1, "1.00")}, "100")), std::string("1200"));
}

TEST(covered_call_and_stock) {
  // 100 shares cover one short call: option requirement 0; stock 50% initial of 10000, 25% maintenance
  MarginResult m = compute_margin(at({pos("XYZ261218C00110000", -1, "1.00")}, "100", 100));
  CHECK_EQ(money_text(m.option_requirement), std::string("0"));
  CHECK_EQ(money_text(m.stock_initial), std::string("5000"));
  CHECK_EQ(money_text(m.stock_maintenance), std::string("2500"));
  // 150 shares, two short calls: one covered, one naked (1100)
  CHECK_EQ(req(at({pos("XYZ261218C00110000", -2, "1.00")}, "100", 150)), std::string("1100"));
  // Short stock: 50% initial, 30% maintenance of 10000
  MarginResult s = compute_margin(at({}, "100", -100));
  CHECK_EQ(money_text(s.stock_initial), std::string("5000"));
  CHECK_EQ(money_text(s.stock_maintenance), std::string("3000"));
}

int main() { return ooa_test::run_all(); }
