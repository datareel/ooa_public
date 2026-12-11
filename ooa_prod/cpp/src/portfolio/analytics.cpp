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
// Greek P&L attribution and what-if scenarios (see analytics.h).
// ----------------------------------------------------------- //
#include "analytics.h"

#include <algorithm>
#include <cmath>

#include "bsm.h"

namespace ooa {

Attribution &Attribution::operator+=(const Attribution &o) {
  total += o.total;
  delta += o.delta;
  gamma += o.gamma;
  vega += o.vega;
  theta += o.theta;
  rho += o.rho;
  vanna += o.vanna;
  volga += o.volga;
  residual += o.residual;
  return *this;
}

namespace {
pricing::BsmInputs inputs(const ModelPosition &p, const MarketState &m) {
  return pricing::BsmInputs{m.spot, p.strike, std::max(m.t, 0.0), m.r, m.q, m.vol, p.right};
}
}  // namespace

double model_value(const ModelPosition &p, const MarketState &m) {
  if(p.stock) return p.qty * m.spot;
  return p.qty * p.multiplier * pricing::bsm_price(inputs(p, m));
}

Attribution attribute(const ModelPosition &p, const MarketState &from, const MarketState &to) {
  Attribution a;
  a.total = model_value(p, to) - model_value(p, from);
  double ds = to.spot - from.spot;
  if(p.stock) {
    a.delta = p.qty * ds;
    a.residual = a.total - a.explained();
    return a;
  }
  const double n = p.qty * p.multiplier;
  pricing::Greeks g = pricing::bsm_greeks(inputs(p, from));
  double dv = to.vol - from.vol, dt = from.t - to.t, dr = to.r - from.r;   // dt: calendar time passed (years)
  // Vanna and volga by central differences of the closed-form vega
  auto vega_at = [&](double spot, double vol) {
    MarketState m = from;
    m.spot = spot;
    m.vol = vol;
    return pricing::bsm_greeks(inputs(p, m)).vega_per_point * 100.0;   // per 1.00 of vol
  };
  double hs = from.spot * 1e-4, hv = 1e-4;
  double vanna = (vega_at(from.spot + hs, from.vol) - vega_at(from.spot - hs, from.vol)) / (2 * hs);
  double volga = (vega_at(from.spot, from.vol + hv) - vega_at(from.spot, from.vol - hv)) / (2 * hv);
  a.delta = n * g.delta * ds;
  a.gamma = n * 0.5 * g.gamma * ds * ds;
  a.vega = n * g.vega_per_point * 100.0 * dv;
  a.theta = n * g.theta_per_year * dt;
  a.rho = n * g.rho_per_point * 100.0 * dr;
  a.vanna = n * vanna * ds * dv;
  a.volga = n * 0.5 * volga * dv * dv;
  a.residual = a.total - a.explained();
  return a;
}

std::vector<ScenarioResult> what_if(const std::vector<ModelPosition> &book, const std::vector<MarketState> &now,
                                    const std::vector<double> &spot_pcts, const std::vector<double> &vol_points,
                                    double days) {
  std::vector<ScenarioResult> out;
  for(double sp : spot_pcts)
    for(double vp : vol_points) {
      ScenarioResult r;
      r.s = Scenario{sp, vp, days};
      for(std::size_t i = 0; i < book.size() && i < now.size(); i++) {
        MarketState m = now[i];
        m.spot *= 1.0 + sp / 100.0;
        m.vol = std::max(m.vol + vp / 100.0, 1e-4);
        m.t = std::max(m.t - days / 365.0, 0.0);
        double pnl = model_value(book[i], m) - model_value(book[i], now[i]);
        r.by_position.push_back(pnl);
        r.pnl += pnl;
      }
      out.push_back(r);
    }
  return out;
}

}  // namespace ooa
