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
// Black-Scholes-Merton (see bsm.h).
// ----------------------------------------------------------- //
#include "bsm.h"

#include <algorithm>
#include <cmath>

namespace ooa {
namespace pricing {

namespace {
constexpr double kInvSqrt2 = 0.70710678118654752440;
constexpr double kInvSqrt2Pi = 0.39894228040143267794;
}  // namespace

double norm_cdf(double x) { return 0.5 * std::erfc(-x * kInvSqrt2); }
double norm_pdf(double x) { return kInvSqrt2Pi * std::exp(-0.5 * x * x); }

double european_lower_bound(const BsmInputs &in) {
  double t = std::max(in.t, 0.0);
  double fs = in.spot * std::exp(-in.q * t), fk = in.strike * std::exp(-in.r * t);
  return in.right == OptionRight::Call ? std::max(fs - fk, 0.0) : std::max(fk - fs, 0.0);
}

double european_upper_bound(const BsmInputs &in) {
  double t = std::max(in.t, 0.0);
  return in.right == OptionRight::Call ? in.spot * std::exp(-in.q * t) : in.strike * std::exp(-in.r * t);
}

double bsm_price(const BsmInputs &in) { return bsm_greeks(in).price; }

Greeks bsm_greeks(const BsmInputs &in) {
  Greeks g;
  const bool call = in.right == OptionRight::Call;
  if(in.t <= 0) {
    double iv = call ? in.spot - in.strike : in.strike - in.spot;
    g.price = std::max(iv, 0.0);
    g.delta = iv > 0 ? (call ? 1.0 : -1.0) : 0.0;
    return g;
  }
  const double dq = std::exp(-in.q * in.t), dr = std::exp(-in.r * in.t);
  if(in.sigma <= 0 || in.spot <= 0 || in.strike <= 0) {
    g.price = european_lower_bound(in);
    g.delta = g.price > 0 ? (call ? dq : -dq) : 0.0;
    return g;
  }
  const double sqt = std::sqrt(in.t);
  const double vs = in.sigma * sqt;
  const double d1 = (std::log(in.spot / in.strike) + (in.r - in.q + 0.5 * in.sigma * in.sigma) * in.t) / vs;
  const double d2 = d1 - vs;
  const double pdf1 = norm_pdf(d1);
  if(call) {
    const double n1 = norm_cdf(d1), n2 = norm_cdf(d2);
    g.price = in.spot * dq * n1 - in.strike * dr * n2;
    g.delta = dq * n1;
    g.theta_per_year = -in.spot * dq * pdf1 * in.sigma / (2 * sqt) - in.r * in.strike * dr * n2 + in.q * in.spot * dq * n1;
    g.rho_per_point = 0.01 * in.strike * in.t * dr * n2;
  } else {
    const double n1 = norm_cdf(-d1), n2 = norm_cdf(-d2);
    g.price = in.strike * dr * n2 - in.spot * dq * n1;
    g.delta = -dq * n1;
    g.theta_per_year = -in.spot * dq * pdf1 * in.sigma / (2 * sqt) + in.r * in.strike * dr * n2 - in.q * in.spot * dq * n1;
    g.rho_per_point = -0.01 * in.strike * in.t * dr * n2;
  }
  g.gamma = dq * pdf1 / (in.spot * vs);
  g.vega_per_point = 0.01 * in.spot * dq * pdf1 * sqt;
  g.theta_per_day = g.theta_per_year / 365.0;
  return g;
}

}  // namespace pricing
}  // namespace ooa
