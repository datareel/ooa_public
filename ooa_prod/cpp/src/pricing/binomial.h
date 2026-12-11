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
// Binomial tree pricer for American (and European) options.
//
//   Methods   CRR (Cox-Ross-Rubinstein, u = e^(sigma sqrt dt), d = 1/u) and LR (Leisen-Reimer with the Peizer-Pratt
//             method 2 inversion; an even step count is raised to the next odd one). LR converges far faster and
//             smoothly; CRR is the textbook reference.
//   Dividends a continuous yield q, and discrete cash dividends by the escrowed-dividend approach (Hull): the tree
//             is built on S* = S - PV(dividends before expiry); a node's stock price is its S* value plus the PV
//             at that node's time of the dividends still to come. Exercise is checked against that price.
//   Greeks    delta and gamma from the tree's first two steps (the nodes' real stock prices); theta, vega and rho
//             by repricing (theta: one calendar day less to expiry and to every dividend; vega and rho: central
//             differences of 1 point).
// ----------------------------------------------------------- //
#ifndef OOA_PRICING_BINOMIAL_H
#define OOA_PRICING_BINOMIAL_H

#include <vector>

#include "bsm.h"
#include "inputs.h"

namespace ooa {
namespace pricing {

enum class TreeMethod { CRR, LeisenReimer };

struct TreeInputs {
  double spot = 0;
  double strike = 0;
  double t = 0;       // years to expiry
  double r = 0;
  double q = 0;       // continuous dividend yield
  double sigma = 0;
  OptionRight right = OptionRight::Call;
  bool american = true;
  int steps = 201;
  TreeMethod method = TreeMethod::LeisenReimer;
  std::vector<CashDividend> dividends;   // cash dividends, t in years from now (only 0 < t <= expiry count)
};

double binomial_price(const TreeInputs &in);
Greeks binomial_greeks(const TreeInputs &in);

}  // namespace pricing
}  // namespace ooa

#endif  // OOA_PRICING_BINOMIAL_H
