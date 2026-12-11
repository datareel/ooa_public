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
// The implied volatility surface (see vol_surface.h).
// ----------------------------------------------------------- //
#include "vol_surface.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "bsm.h"
#include "contract.h"
#include "inputs.h"
#include "iv.h"

namespace ooa {
namespace pricing {

double Smile::iv_at_k(double k) const {
  if(points.empty()) return 0;
  if(k <= points.front().k) return points.front().iv;
  if(k >= points.back().k) return points.back().iv;
  for(std::size_t i = 1; i < points.size(); i++)
    if(k <= points[i].k) {
      const SmilePoint &a = points[i - 1], &b = points[i];
      double w = (k - a.k) / (b.k - a.k);
      return a.iv + w * (b.iv - a.iv);
    }
  return points.back().iv;
}

double VolSurface::iv(double strike, double t) const {
  if(smiles.empty() || t <= 0) return smiles.empty() ? 0 : smiles.front().iv_at_strike(strike);
  double k = std::log(strike / forward(t));
  if(t <= smiles.front().t) return smiles.front().iv_at_k(k);
  if(t >= smiles.back().t) return smiles.back().iv_at_k(k);
  for(std::size_t i = 1; i < smiles.size(); i++)
    if(t <= smiles[i].t) {
      const Smile &a = smiles[i - 1], &b = smiles[i];
      double wa = a.total_variance(k), wb = b.total_variance(k);
      double w = wa + (wb - wa) * (t - a.t) / (b.t - a.t);
      return std::sqrt(std::max(w, 0.0) / t);
    }
  return smiles.back().iv_at_k(k);
}

std::string VolSurface::calendar_check() const {
  for(std::size_t i = 1; i < smiles.size(); i++)
    for(const SmilePoint &p : smiles[i].points) {
      double before = smiles[i - 1].total_variance(p.k), after = smiles[i].total_variance(p.k);
      if(after + 1e-12 < before)
        return "total variance falls from " + std::to_string(before) + " to " + std::to_string(after) + " at strike " +
               std::to_string(p.strike);
    }
  return "";
}

VolSurface build_surface(const std::string &underlying, const std::vector<QuoteUpdate> &quotes, double spot, Timestamp now,
                         double r, double q) {
  VolSurface s;
  s.underlying = underlying;
  s.spot = spot;
  s.r = r;
  s.q = q;
  std::map<std::string, Smile> by_exp;   // keyed YYYYMMDD so they sort by date
  for(const QuoteUpdate &u : quotes) {
    if(u.bid <= 0 || u.ask <= 0 || spot <= 0) continue;
    Contract c = default_contract(u.contract);
    if(c.underlying != underlying) continue;
    double t = years_to_expiry(now, c);
    if(t <= 0) continue;
    double f = s.forward(t), strike = u.contract.strike_milli / 1000.0;
    bool call = u.contract.right == OptionRight::Call;
    if(call != (strike >= f)) continue;   // the out-of-the-money side only
    double mid = (u.bid + u.ask) / 2.0 / 10000.0;
    BsmInputs in{spot, strike, t, r, q, 0, u.contract.right};
    IvResult res = bsm_implied_vol(mid, in);
    if(res.status != IvStatus::Ok) continue;
    char key[16];
    std::snprintf(key, sizeof(key), "%04d%02d%02d", u.contract.expiry.year, u.contract.expiry.month, u.contract.expiry.day);
    Smile &sm = by_exp[key];
    sm.expiry = u.contract.expiry;
    sm.t = t;
    sm.forward = f;
    sm.points.push_back(SmilePoint{strike, std::log(strike / f), res.sigma, call ? 'C' : 'P'});
  }
  for(auto &kv : by_exp) {
    Smile sm = kv.second;
    std::sort(sm.points.begin(), sm.points.end(), [](const SmilePoint &a, const SmilePoint &b) { return a.strike < b.strike; });
    s.smiles.push_back(sm);
  }
  return s;
}

}  // namespace pricing
}  // namespace ooa
