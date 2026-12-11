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
// Payoff math for an order ticket or a book of positions (no GUI; the Manual Trader window and the preview
// endpoint both use it).
//
// A payoff is valued at a horizon: the first expiry among the legs. Legs expiring then are worth their intrinsic
// value; legs expiring later (a calendar's far leg) are valued with BSM at their implied vol for the time they
// have left; stock is worth the price. P&L(S) = sum over legs of qty x multiplier x (value(S) - entry).
// summarize() scans a price range and reports the largest profit and loss, whether either is unbounded (the
// slope beyond the range: net long calls / stock make profit unbounded on the way up, net short ones loss), and
// the breakevens.
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_TICKET_H
#define OOA_TRADING_TICKET_H

#include <vector>

#include "occ.h"

namespace ooa {

struct PayoffLeg {
  bool stock = false;
  OptionRight right = OptionRight::Call;
  double strike = 0;
  double qty = 0;          // signed contracts (or shares)
  double multiplier = 100; // 1 for stock
  double entry = 0;        // per share: the price paid (long) or received (short)
  double t_after = 0;      // years left at the horizon (0: expires at the horizon)
  double iv = 0.3;         // for legs that outlive the horizon
  double r = 0.04;
};

double payoff_at(const std::vector<PayoffLeg> &legs, double s);

struct PayoffSummary {
  double max_profit = 0, max_loss = 0;   // max_loss <= 0
  bool unbounded_profit = false, unbounded_loss = false;
  std::vector<double> breakevens;
  std::vector<std::pair<double, double>> curve;   // (price, P&L)
};

PayoffSummary summarize(const std::vector<PayoffLeg> &legs, double lo, double hi, int steps = 400);

}  // namespace ooa

#endif  // OOA_TRADING_TICKET_H
