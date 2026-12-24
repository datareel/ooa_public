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
// Calendar and Eastern time; expiry cutoffs and time to expiry; rate curve and dividend schedule.
// ----------------------------------------------------------- //
#include <cmath>

#include "calendar.h"
#include "contract.h"
#include "inputs.h"
#include "test_main.h"

using namespace ooa;
using namespace ooa::pricing;

namespace {
Timestamp utc(int y, int m, int d, int hh, int mm) {
  return (days_from_civil(Date{y, m, d}) * 86400 + hh * 3600 + mm * 60) * kNsPerSecond;
}
bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
}  // namespace

TEST(civil_days_round_trip) {
  CHECK_EQ(days_from_civil(Date{1970, 1, 1}), std::int64_t(0));
  CHECK_EQ(days_from_civil(Date{2000, 3, 1}), std::int64_t(11017));
  for(std::int64_t z = 10000; z < 50000; z += 37) {
    Date d = civil_from_days(z);
    CHECK(valid_date(d));
    CHECK_EQ(days_from_civil(d), z);
  }
  CHECK_EQ(weekday(Date{2026, 11, 27}), 5);   // Friday
  CHECK_EQ(weekday(Date{1970, 1, 1}), 4);     // Thursday
  CHECK(add_days(Date{2028, 2, 28}, 1) == (Date{2028, 2, 29}));
}

TEST(eastern_time_and_dst) {
  CHECK_EQ(eastern_to_utc(Date{2026, 7, 1}, 16, 0), utc(2026, 7, 1, 20, 0));    // EDT
  CHECK_EQ(eastern_to_utc(Date{2026, 12, 1}, 16, 0), utc(2026, 12, 1, 21, 0));  // EST
  // 2026: DST from Sunday March 8 to Sunday November 1
  CHECK(!eastern_dst(Date{2026, 3, 7}, 12));
  CHECK(eastern_dst(Date{2026, 3, 8}, 3));
  CHECK(eastern_dst(Date{2026, 10, 31}, 12));
  CHECK(!eastern_dst(Date{2026, 11, 1}, 3));
  int sod = 0;
  Date d = utc_to_eastern_date(utc(2026, 11, 28, 2, 30), &sod);   // 9:30 PM ET Friday
  CHECK(d == (Date{2026, 11, 27}));
  CHECK_EQ(sod, 21 * 3600 + 30 * 60);
  d = utc_to_eastern_date(utc(2026, 7, 4, 13, 30), &sod);
  CHECK(d == (Date{2026, 7, 4}));
  CHECK_EQ(sod, 9 * 3600 + 30 * 60);
}

TEST(expiry_cutoffs) {
  Contract aapl = default_contract(*parse_occ("AAPL  261218C00200000"));
  Contract spx = default_contract(*parse_occ("SPX   261218C06000000"));
  Contract spxw = default_contract(*parse_occ("SPXW  261218C06000000"));
  CHECK_EQ(expiry_cutoff(aapl), utc(2026, 12, 18, 21, 0));   // 4:00 PM EST
  CHECK_EQ(expiry_cutoff(spxw), utc(2026, 12, 18, 21, 0));
  CHECK_EQ(expiry_cutoff(spx), utc(2026, 12, 18, 14, 30));   // 9:30 AM EST, the opening print
  // An early close (Christmas Eve 2026, 1:00 PM): the PM settlement is the 1:00 PM close; AM settlement unchanged
  Contract xmas = default_contract(*parse_occ("SPY   261224C00600000"));
  CHECK_EQ(expiry_cutoff(xmas), utc(2026, 12, 24, 18, 0));
  CHECK(early_close_day(Date{2026, 11, 27}) && early_close_day(Date{2026, 12, 24}) && early_close_day(Date{2027, 11, 26}));
  CHECK(!early_close_day(Date{2026, 12, 23}) && !early_close_day(Date{2027, 12, 24}));
  CHECK_EQ(market_close_minute(Date{2026, 12, 24}), 13 * 60);
  CHECK_EQ(market_close_minute(Date{2026, 12, 18}), 16 * 60);
  // From 9:30 AM ET on 12/11 to 4 PM ET on 12/18: 7 days 6.5 hours
  double y = years_to_expiry(utc(2026, 12, 11, 14, 30), aapl);
  CHECK(near(y, (7 * 24 + 6.5) / (365.0 * 24), 1e-12));
  CHECK_EQ(years_to_expiry(utc(2026, 12, 19, 0, 0), aapl), 0.0);
}

TEST(rate_curve) {
  RateCurve flat = RateCurve::flat(0.045);
  CHECK_EQ(flat.rate(0.1), 0.045);
  CHECK_EQ(flat.rate(30), 0.045);
  RateCurve c{{{0.25, 0.04}, {1.0, 0.05}, {2.0, 0.045}}};
  CHECK_EQ(c.rate(0.1), 0.04);                       // flat before the first tenor
  CHECK(near(c.rate(0.625), 0.045, 1e-15));          // halfway between 0.25 and 1.0
  CHECK(near(c.rate(1.5), 0.0475, 1e-15));
  CHECK_EQ(c.rate(5), 0.045);
  CHECK(near(c.discount(1.0), std::exp(-0.05), 1e-15));
  CHECK_EQ(RateCurve{}.rate(1), 0.0);
}

TEST(dividend_schedule) {
  Timestamp now = utc(2026, 1, 2, 15, 0);
  DividendSchedule s;
  s.entries = {{utc(2026, 5, 8, 13, 30), 0.26}, {utc(2026, 2, 6, 13, 30), 0.25}, {utc(2025, 11, 7, 13, 30), 0.24},
               {utc(2026, 8, 7, 13, 30), 0.26}};
  auto t = s.times(now, utc(2026, 6, 19, 21, 0));
  CHECK_EQ(t.size(), std::size_t(2));   // past one and the one after expiry dropped
  if(t.size() == 2) {
    CHECK(t[0].t < t[1].t);
    CHECK_EQ(t[0].amount, 0.25);
    CHECK(near(dividends_pv(t, 0.05, 0, 1), 0.25 * std::exp(-0.05 * t[0].t) + 0.26 * std::exp(-0.05 * t[1].t), 1e-15));
  }
}

int main() { return ooa_test::run_all(); }
