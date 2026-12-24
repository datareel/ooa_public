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
// Pricing inputs (see inputs.h).
// ----------------------------------------------------------- //
#include "inputs.h"

#include <algorithm>
#include <cmath>

#include "calendar.h"

namespace ooa {
namespace pricing {

Timestamp expiry_cutoff(const Contract &c) {
  if(c.settle_time == SettlementTime::AM) return eastern_to_utc(c.id.expiry, 9, 30);
  int close = market_close_minute(c.id.expiry);   // 1:00 PM on an early close
  return eastern_to_utc(c.id.expiry, close / 60, close % 60);
}

double years_between(Timestamp from, Timestamp to) { return static_cast<double>(to - from) / kNsPerYear; }

double years_to_expiry(Timestamp now, const Contract &c) {
  return std::max(0.0, years_between(now, expiry_cutoff(c)));
}

double RateCurve::rate(double t) const {
  if(points.empty()) return 0.0;
  if(t <= points.front().first) return points.front().second;
  if(t >= points.back().first) return points.back().second;
  auto hi = std::lower_bound(points.begin(), points.end(), t,
                             [](const std::pair<double, double> &p, double v) { return p.first < v; });
  auto lo = hi - 1;
  double w = (t - lo->first) / (hi->first - lo->first);
  return lo->second + w * (hi->second - lo->second);
}

double RateCurve::discount(double t) const { return std::exp(-rate(t) * t); }

std::vector<CashDividend> DividendSchedule::times(Timestamp now, Timestamp until) const {
  std::vector<CashDividend> out;
  for(const Entry &e : entries)
    if(e.ex_date > now && e.ex_date <= until && e.amount > 0) out.push_back({years_between(now, e.ex_date), e.amount});
  std::sort(out.begin(), out.end(), [](const CashDividend &a, const CashDividend &b) { return a.t < b.t; });
  return out;
}

double dividends_pv(const std::vector<CashDividend> &divs, double r, double from, double to) {
  double pv = 0;
  for(const CashDividend &d : divs)
    if(d.t > from && d.t <= to) pv += d.amount * std::exp(-r * d.t);
  return pv;
}

}  // namespace pricing
}  // namespace ooa
