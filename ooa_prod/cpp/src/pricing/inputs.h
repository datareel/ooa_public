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
// Pricing inputs from ooa's core types:
//
//   expiry_cutoff()        when a contract's value is fixed: 4:00 PM ET (1:00 PM on an early close) on the expiration date (PM settled), or
//                          9:30 AM ET, the opening print (AM settled: SPX/NDX/RUT/DJX/VIX standard monthlies)
//   years_to_expiry()      calendar time from a SimClock time to that cutoff, ACT/365 (0 once past)
//   RateCurve              a flat rate, or zero rates at tenors (years) interpolated linearly, flat beyond the ends
//   DividendSchedule       discrete cash dividends by ex-date; times() turns them into years from now for the
//                          binomial pricer (only those after now and on or before expiry)
// ----------------------------------------------------------- //
#ifndef OOA_PRICING_INPUTS_H
#define OOA_PRICING_INPUTS_H

#include <utility>
#include <vector>

#include "contract.h"
#include "types.h"

namespace ooa {
namespace pricing {

constexpr double kNsPerYear = 365.0 * 86400.0 * 1e9;

Timestamp expiry_cutoff(const Contract &c);
double years_between(Timestamp from, Timestamp to);   // ACT/365, may be negative
double years_to_expiry(Timestamp now, const Contract &c);

struct RateCurve {
  std::vector<std::pair<double, double>> points;   // (tenor years, zero rate), sorted by tenor

  static RateCurve flat(double r) { return RateCurve{{{0.0, r}}}; }
  double rate(double t) const;                       // zero rate for tenor t (0 when empty)
  double discount(double t) const;                   // e^(-rate(t) t)
};

struct CashDividend {
  double t = 0;        // years from now to the ex-date
  double amount = 0;   // dollars per share
};

struct DividendSchedule {
  struct Entry {
    Timestamp ex_date = 0;
    double amount = 0;
  };
  std::vector<Entry> entries;

  // The dividends with now < ex_date <= until, as years from now, in date order
  std::vector<CashDividend> times(Timestamp now, Timestamp until) const;
};

// Present value at time 0 of the dividends with t in (from, to] (years), at a flat rate r
double dividends_pv(const std::vector<CashDividend> &divs, double r, double from, double to);

}  // namespace pricing
}  // namespace ooa

#endif  // OOA_PRICING_INPUTS_H
