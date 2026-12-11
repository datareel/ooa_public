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
// Payoff at the horizon (see ticket.h).
// ----------------------------------------------------------- //
#include "ticket.h"

#include <algorithm>
#include <cmath>

#include "bsm.h"

namespace ooa {

namespace {
double leg_value(const PayoffLeg &l, double s) {
  if(l.stock) return s;
  if(l.t_after <= 0)
    return l.right == OptionRight::Call ? std::max(s - l.strike, 0.0) : std::max(l.strike - s, 0.0);
  return pricing::bsm_price(pricing::BsmInputs{std::max(s, 1e-9), l.strike, l.t_after, l.r, 0, l.iv, l.right});
}
}  // namespace

double payoff_at(const std::vector<PayoffLeg> &legs, double s) {
  double p = 0;
  for(const PayoffLeg &l : legs) p += l.qty * l.multiplier * (leg_value(l, s) - l.entry);
  return p;
}

PayoffSummary summarize(const std::vector<PayoffLeg> &legs, double lo, double hi, int steps) {
  PayoffSummary out;
  lo = std::max(lo, 0.0);
  if(hi <= lo || steps < 2) return out;
  // Include every strike exactly (the kinks of the curve)
  std::vector<double> xs;
  for(int i = 0; i <= steps; i++) xs.push_back(lo + (hi - lo) * i / steps);
  for(const PayoffLeg &l : legs)
    if(!l.stock && l.strike > lo && l.strike < hi) xs.push_back(l.strike);
  std::sort(xs.begin(), xs.end());
  xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
  out.max_profit = -1e300;
  out.max_loss = 1e300;
  for(double x : xs) {
    double p = payoff_at(legs, x);
    out.curve.emplace_back(x, p);
    out.max_profit = std::max(out.max_profit, p);
    out.max_loss = std::min(out.max_loss, p);
  }
  for(std::size_t i = 1; i < out.curve.size(); i++) {
    double a = out.curve[i - 1].second, b = out.curve[i].second;
    if(a == 0 && i == 1) out.breakevens.push_back(out.curve[0].first);
    if((a < 0 && b >= 0) || (a > 0 && b <= 0)) {
      double x0 = out.curve[i - 1].first, x1 = out.curve[i].first;
      double x = b == a ? x1 : x0 + (x1 - x0) * (0 - a) / (b - a);
      if(out.breakevens.empty() || std::fabs(out.breakevens.back() - x) > 1e-9) out.breakevens.push_back(x);
    }
  }
  // Beyond the top of the range: the slope of the expiring calls and the stock (later legs flatten to delta 1)
  double slope = 0;
  for(const PayoffLeg &l : legs)
    if(l.stock || l.right == OptionRight::Call) slope += l.qty * l.multiplier;
  if(slope > 1e-12) out.unbounded_profit = true;
  if(slope < -1e-12) out.unbounded_loss = true;
  return out;
}

}  // namespace ooa
