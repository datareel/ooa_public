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
// Position analytics on the BSM model (dollars for the whole position: qty x multiplier):
//
//   Greek P&L attribution from state 0 to state 1 (spot, vol, time to expiry, rate):
//     delta x dS + 1/2 gamma x dS^2 + vega x dvol + theta x dt + rho x dr + vanna x dS x dvol + 1/2 volga x dvol^2
//     + residual, where the residual is the rest of the model's full repricing, so the parts always sum to the
//     total exactly; for small moves the residual is small (the test of the Greeks)
//   What-if scenarios: every position repriced at a shifted spot (percent), vol (points) and days forward
// Stock positions have delta 1 per share and no other Greeks.
// ----------------------------------------------------------- //
#ifndef OOA_PORTFOLIO_ANALYTICS_H
#define OOA_PORTFOLIO_ANALYTICS_H

#include <string>
#include <vector>

#include "occ.h"

namespace ooa {

struct ModelPosition {
  std::string name;          // e.g. the OCC id or "S:XYZ"
  bool stock = false;
  OptionRight right = OptionRight::Call;
  double strike = 0;
  double qty = 0;            // signed contracts or shares
  double multiplier = 100;
};

struct MarketState {
  double spot = 0;
  double vol = 0;            // the position's implied vol
  double t = 0;              // years to expiry
  double r = 0;
  double q = 0;
};

struct Attribution {
  double total = 0;          // model value change
  double delta = 0, gamma = 0, vega = 0, theta = 0, rho = 0, vanna = 0, volga = 0;
  double residual = 0;
  double explained() const { return delta + gamma + vega + theta + rho + vanna + volga; }
  Attribution &operator+=(const Attribution &o);
};

double model_value(const ModelPosition &p, const MarketState &m);
Attribution attribute(const ModelPosition &p, const MarketState &from, const MarketState &to);

struct Scenario {
  double spot_pct = 0;       // +5 = spot x 1.05
  double vol_points = 0;     // +2 = vol + 0.02
  double days = 0;           // calendar days forward
};

struct ScenarioResult {
  Scenario s;
  double pnl = 0;                    // the whole book
  std::vector<double> by_position;   // in the input order
};

// Every scenario of the grid (spot shifts x vol shifts) at `days` forward
std::vector<ScenarioResult> what_if(const std::vector<ModelPosition> &book, const std::vector<MarketState> &now,
                                    const std::vector<double> &spot_pcts, const std::vector<double> &vol_points,
                                    double days);

}  // namespace ooa

#endif  // OOA_PORTFOLIO_ANALYTICS_H
