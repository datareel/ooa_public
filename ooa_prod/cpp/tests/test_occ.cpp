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
// OCC symbol parse/format round trips, malformed input, contract defaults.
// ----------------------------------------------------------- //
#include <cstdio>
#include <string>

#include "contract.h"
#include "occ.h"
#include "test_main.h"

using namespace ooa;

TEST(parse_padded_21) {
  std::string err;
  auto o = parse_occ("AAPL  250117C00190000", &err);
  CHECK(o.has_value());
  if(!o) return;
  CHECK_EQ(o->root, std::string("AAPL"));
  CHECK_EQ(o->expiry.year, 2025);
  CHECK_EQ(o->expiry.month, 1);
  CHECK_EQ(o->expiry.day, 17);
  CHECK(o->right == OptionRight::Call);
  CHECK_EQ(o->strike_milli, 190000LL);
}

TEST(parse_compact_alpaca_form) {
  auto o = parse_occ("SPY261218P00512500");
  CHECK(o.has_value());
  if(!o) return;
  CHECK_EQ(o->root, std::string("SPY"));
  CHECK(o->right == OptionRight::Put);
  CHECK_EQ(o->strike_milli, 512500LL);   // $512.50
  CHECK_EQ(o->to_occ21(), std::string("SPY   261218P00512500"));
  CHECK_EQ(o->to_compact(), std::string("SPY261218P00512500"));
}

TEST(round_trip_both_forms) {
  const char *syms[] = {"AAPL  250117C00190000", "SPXW  261127P05900000", "X     270115C00000500",
                        "BRKB  260320C00450000", "AAPL1 260619P00095000", "GOOGL 280121C99999999",
                        "F     260102P00012345"};
  for(const char *s : syms) {
    auto o = parse_occ(s);
    CHECK(o.has_value());
    if(!o) continue;
    CHECK_EQ(o->to_occ21(), std::string(s));
    auto c = parse_occ(o->to_compact());
    CHECK(c.has_value());
    if(c) CHECK(*c == *o);
  }
}

TEST(round_trip_built_symbols) {
  // Every right, a spread of strikes and the leap day
  for(OptionRight r : {OptionRight::Call, OptionRight::Put})
    for(std::int64_t k : {0LL, 1LL, 500LL, 12345LL, 1000000LL, 99999999LL}) {
      OccSymbol o{"QQQ", Date{2028, 2, 29}, r, k};
      CHECK(o.valid());
      auto p = parse_occ(o.to_occ21());
      CHECK(p.has_value());
      if(p) CHECK(*p == o);
      CHECK_EQ(o.to_occ21().size(), std::size_t(21));
    }
}

TEST(rejects_malformed) {
  const char *bad[] = {
      "",                          // empty
      "AAPL250117C0019000",        // strike 7 digits
      "AAPL  250117X00190000",     // type
      "AAPL  251317C00190000",     // month 13
      "AAPL  250230C00190000",     // Feb 30
      "AAPL  270229C00190000",     // 2027 is not a leap year
      "aapl  250117C00190000",     // lower case root
      "AA PL 250117C00190000",     // space inside the root
      " AAPL 250117C00190000",     // leading space
      "AAPL 250117C00190000",      // padded but not 21 characters
      "ABCDEFG250117C00190000",    // root 7 characters
      "      250117C00190000",     // empty root
      "AAPL  25O117C00190000",     // letter O in the date
      "AAPL  250117C0019000A",     // letter in the strike
  };
  for(const char *s : bad) {
    std::string err;
    auto o = parse_occ(s, &err);
    if(o) ooa_test::fail(__FILE__, __LINE__, std::string("accepted \"") + s + "\"");
    else CHECK(!err.empty());
  }
}

TEST(format_rejects_invalid) {
  OccSymbol o{"TOOLONG", Date{2026, 1, 16}, OptionRight::Call, 1000};
  CHECK_EQ(o.to_occ21(), std::string(""));
  o.root = "OK";
  o.expiry = Date{2026, 2, 30};
  CHECK_EQ(o.to_compact(), std::string(""));
  o.expiry = Date{2026, 2, 27};
  o.strike_milli = 100000000;   // 9 digits
  CHECK(!o.valid());
}

TEST(ordering) {
  auto a = *parse_occ("AAPL  250117C00190000");
  auto b = *parse_occ("AAPL  250117P00190000");
  auto c = *parse_occ("AAPL  250117C00195000");
  auto d = *parse_occ("AAPL  250221C00100000");
  CHECK(a < b);   // C before P
  CHECK(a < c);   // strike
  CHECK(b < d);   // expiry before right
  CHECK(!(a < a));
}

TEST(contract_defaults) {
  Contract eq = default_contract(*parse_occ("AAPL  250117C00190000"));
  CHECK(eq.exercise == ExerciseStyle::American);
  CHECK(eq.settlement == Settlement::Physical);
  CHECK_EQ(eq.multiplier, 100);
  CHECK_EQ(eq.underlying, std::string("AAPL"));

  Contract adj = default_contract(*parse_occ("AAPL1 250117C00190000"));
  CHECK_EQ(adj.underlying, std::string("AAPL"));

  Contract ix = default_contract(*parse_occ("SPXW  261127P05900000"));
  CHECK(ix.exercise == ExerciseStyle::European);
  CHECK(ix.settlement == Settlement::Cash);
  CHECK_EQ(std::string(to_string(ix.settlement)), std::string("cash"));
  CHECK(ix.settle_time == SettlementTime::PM);   // SPXW: PM settled
  CHECK_EQ(ix.underlying, std::string("SPX"));
  Contract spx = default_contract(*parse_occ("SPX   261218C06000000"));
  CHECK(spx.settle_time == SettlementTime::AM);  // SPX standard monthly: AM settled
  CHECK(spx.exercise == ExerciseStyle::European);
  CHECK(eq.settle_time == SettlementTime::PM);
  CHECK(default_contract(*parse_occ("OEX   261218C02800000")).exercise == ExerciseStyle::American);
}

int main() { return ooa_test::run_all(); }

// to_compact / to_occ21 are formatted by hand (the quote caches' hot path): the same text as the printf form
TEST(occ_format_matches_printf) {
  std::uint64_t x = 88172645463325252ULL;
  for(int i = 0; i < 20000; i++) {
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    OccSymbol o;
    o.root = std::string("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123").substr(x % 20, 1 + (x >> 8) % 6);
    o.expiry = Date{2000 + static_cast<int>((x >> 12) % 100), 1 + static_cast<int>((x >> 20) % 12), 1 + static_cast<int>((x >> 24) % 28)};
    o.right = (x >> 30) & 1 ? OptionRight::Put : OptionRight::Call;
    o.strike_milli = static_cast<std::int64_t>((x >> 32) % 100000000ULL);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%02d%02d%02d%c%08lld", o.expiry.year - 2000, o.expiry.month, o.expiry.day,
                  static_cast<char>(o.right), static_cast<long long>(o.strike_milli));
    std::string padded = o.root;
    padded.resize(6, ' ');
    CHECK_EQ(o.to_compact(), o.root + buf);
    CHECK_EQ(o.to_occ21(), padded + buf);
  }
}
