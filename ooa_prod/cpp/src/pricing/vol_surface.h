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
// VolSurface: implied volatility by strike for each expiry of one underlying, and interpolation between them.
//
//   build      each two-sided quote's mid -> BSM implied vol (European approximation for American equity options:
//              the out-of-the-money side is used, put below the forward and call at or above it, where the early
//              exercise premium is small); quotes whose IV does not solve are skipped
//   smile      IV linear in log-moneyness k = ln(K / F) between strikes, flat beyond the ends
//   surface    total variance w = sigma^2 t interpolated linearly in t at the same k; before the first expiry the
//              first smile's vol, after the last the last smile's vol (flat vol extrapolation)
//   check      calendar arbitrage: total variance must not fall with t at any strike's k
// F = S e^((r - q) t). Times are ACT/365 years from `now` to each contract's expiry cutoff.
// ----------------------------------------------------------- //
#ifndef OOA_PRICING_VOL_SURFACE_H
#define OOA_PRICING_VOL_SURFACE_H

#include <cmath>
#include <string>
#include <vector>

#include "event_queue.h"
#include "occ.h"

namespace ooa {
namespace pricing {

struct SmilePoint {
  double strike = 0;
  double k = 0;     // ln(K / F)
  double iv = 0;
  char right = 'C'; // the side the IV came from
};

struct Smile {
  Date expiry;
  double t = 0;
  double forward = 0;
  std::vector<SmilePoint> points;   // by strike
  double iv_at_k(double k) const;
  double iv_at_strike(double strike) const { return iv_at_k(std::log(strike / forward)); }
  double total_variance(double k) const {
    double v = iv_at_k(k);
    return v * v * t;
  }
};

struct VolSurface {
  std::string underlying;
  double spot = 0, r = 0, q = 0;
  std::vector<Smile> smiles;   // by expiry
  double forward(double t) const { return spot * std::exp((r - q) * t); }
  // IV at a strike and a time (years)
  double iv(double strike, double t) const;
  // Calendar arbitrage violations ("" when total variance never falls with t)
  std::string calendar_check() const;
};

// Build from quotes (any order); now: the SimClock time; quotes without a two-sided market are skipped
VolSurface build_surface(const std::string &underlying, const std::vector<QuoteUpdate> &quotes, double spot, Timestamp now,
                         double r, double q = 0.0);

}  // namespace pricing
}  // namespace ooa

#endif  // OOA_PRICING_VOL_SURFACE_H
