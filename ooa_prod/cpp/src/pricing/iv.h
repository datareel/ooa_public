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
// Implied volatility: the sigma at which a model price matches a market price.
//
//   bsm_implied_vol()       European (BSM): Newton-Raphson on vega, kept inside a shrinking bracket; Brent's
//                           method on the bracket when a Newton step leaves it, vega is tiny, or it stalls
//   american_implied_vol()  binomial tree: Brent's method only (the tree's vega is a finite difference)
//   solve_vol()             the generic Brent solver both use
//
// Status: Ok; BelowIntrinsic (price under the no-arbitrage lower bound: intrinsic for American, discounted
// forward intrinsic for European); AboveUpperBound (price over the model price at sigma_max, or over the
// no-arbitrage upper bound); BelowMinVol (between the lower bound and the model price at sigma_min: sigma is
// set to sigma_min); NoConvergence; BadInput (non-positive spot/strike/time or a non-finite price).
// ----------------------------------------------------------- //
#ifndef OOA_PRICING_IV_H
#define OOA_PRICING_IV_H

#include <functional>

#include "binomial.h"
#include "bsm.h"

namespace ooa {
namespace pricing {

enum class IvStatus { Ok, BelowIntrinsic, AboveUpperBound, BelowMinVol, NoConvergence, BadInput };
const char *to_string(IvStatus s);

struct IvOptions {
  double sigma_min = 0.001;
  double sigma_max = 5.0;
  double price_tol = 1e-8;   // dollars
  int max_iter = 100;
};

struct IvResult {
  IvStatus status = IvStatus::BadInput;
  double sigma = 0;
  int iterations = 0;
  bool used_brent = false;
};

// Generic: find sigma in [lo, hi] with price_of(sigma) == target (price_of increasing in sigma)
IvResult solve_vol(const std::function<double(double)> &price_of, double target, const IvOptions &opt);

// in.sigma is ignored (it is the starting guess when > 0)
IvResult bsm_implied_vol(double price, const BsmInputs &in, const IvOptions &opt = IvOptions());
IvResult american_implied_vol(double price, const TreeInputs &in, const IvOptions &opt = IvOptions());

}  // namespace pricing
}  // namespace ooa

#endif  // OOA_PRICING_IV_H
