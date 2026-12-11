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
// Black-Scholes-Merton for European options with a continuous dividend yield q:
//
//   call = S e^-qT N(d1) - K e^-rT N(d2)      put = K e^-rT N(-d2) - S e^-qT N(-d1)
//   d1 = (ln(S/K) + (r - q + sigma^2/2) T) / (sigma sqrt T),  d2 = d1 - sigma sqrt T
//
// Units: S, K and prices in dollars; T in years; r, q, sigma as decimals (0.05 = 5%). Greeks:
//   delta, gamma          per $1 of the underlying
//   theta_per_year        d(price)/d(calendar time) per year (negative for a long option, usually)
//   theta_per_day         theta_per_year / 365
//   vega_per_point        price change for +1 volatility point (sigma + 0.01)
//   rho_per_point         price change for +1 percentage point of r (r + 0.01)
// At T <= 0 the price is the intrinsic value; at sigma <= 0 it is the discounted forward intrinsic value. Greeks
// are 0 there except delta (0 or +/-e^-qT).
// ----------------------------------------------------------- //
#ifndef OOA_PRICING_BSM_H
#define OOA_PRICING_BSM_H

#include "occ.h"

namespace ooa {
namespace pricing {

struct BsmInputs {
  double spot = 0;
  double strike = 0;
  double t = 0;       // years to expiry
  double r = 0;       // continuously compounded risk-free rate
  double q = 0;       // continuous dividend yield
  double sigma = 0;   // volatility
  OptionRight right = OptionRight::Call;
};

struct Greeks {
  double price = 0;
  double delta = 0;
  double gamma = 0;
  double theta_per_year = 0;
  double theta_per_day = 0;
  double vega_per_point = 0;
  double rho_per_point = 0;
};

double norm_cdf(double x);
double norm_pdf(double x);

double bsm_price(const BsmInputs &in);
Greeks bsm_greeks(const BsmInputs &in);

// Arbitrage bounds of a European price (no-arbitrage, any sigma): lower = max(fwd intrinsic, 0) discounted,
// upper = S e^-qT for a call, K e^-rT for a put.
double european_lower_bound(const BsmInputs &in);
double european_upper_bound(const BsmInputs &in);

}  // namespace pricing
}  // namespace ooa

#endif  // OOA_PRICING_BSM_H
