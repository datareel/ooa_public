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
// Implied volatility (see iv.h).
// ----------------------------------------------------------- //
#include "iv.h"

#include <algorithm>
#include <cmath>

namespace ooa {
namespace pricing {

const char *to_string(IvStatus s) {
  switch(s) {
  case IvStatus::Ok: return "ok";
  case IvStatus::BelowIntrinsic: return "below_intrinsic";
  case IvStatus::AboveUpperBound: return "above_upper_bound";
  case IvStatus::BelowMinVol: return "below_min_vol";
  case IvStatus::NoConvergence: return "no_convergence";
  case IvStatus::BadInput: return "bad_input";
  }
  return "?";
}

namespace {

// Brent's method on f(x) = price_of(x) - target over [a, b] with f(a) <= 0 <= f(b)
IvResult brent(const std::function<double(double)> &price_of, double target, double a, double b, double fa, double fb,
               const IvOptions &opt) {
  IvResult res;
  res.used_brent = true;
  double c = a, fc = fa, d = b - a, e = d;
  for(int it = 1; it <= opt.max_iter; it++) {
    res.iterations = it;
    if((fb > 0 && fc > 0) || (fb < 0 && fc < 0)) {
      c = a;
      fc = fa;
      d = e = b - a;
    }
    if(std::fabs(fc) < std::fabs(fb)) {
      a = b; b = c; c = a;
      fa = fb; fb = fc; fc = fa;
    }
    double tol = 2e-15 * std::fabs(b) + 1e-12;
    double m = 0.5 * (c - b);
    if(std::fabs(fb) <= opt.price_tol || std::fabs(m) <= tol) {
      res.status = IvStatus::Ok;
      res.sigma = b;
      return res;
    }
    if(std::fabs(e) >= tol && std::fabs(fa) > std::fabs(fb)) {
      double s = fb / fa, p, q;
      if(a == c) {
        p = 2 * m * s;
        q = 1 - s;
      } else {
        double qq = fa / fc, r = fb / fc;
        p = s * (2 * m * qq * (qq - r) - (b - a) * (r - 1));
        q = (qq - 1) * (r - 1) * (s - 1);
      }
      if(p > 0) q = -q;
      else p = -p;
      if(2 * p < std::min(3 * m * q - std::fabs(tol * q), std::fabs(e * q))) {
        e = d;
        d = p / q;
      } else {
        d = m;
        e = m;
      }
    } else {
      d = m;
      e = m;
    }
    a = b;
    fa = fb;
    b += std::fabs(d) > tol ? d : (m > 0 ? tol : -tol);
    fb = price_of(b) - target;
    if(!std::isfinite(fb)) break;
  }
  res.status = IvStatus::NoConvergence;
  res.sigma = b;
  return res;
}

bool bracket(const std::function<double(double)> &price_of, double target, const IvOptions &opt, IvResult &res,
             double &flo, double &fhi) {
  flo = price_of(opt.sigma_min) - target;
  fhi = price_of(opt.sigma_max) - target;
  if(!std::isfinite(flo) || !std::isfinite(fhi)) {
    res.status = IvStatus::BadInput;
    return false;
  }
  if(fhi < -opt.price_tol) {
    res.status = IvStatus::AboveUpperBound;
    res.sigma = opt.sigma_max;
    return false;
  }
  if(flo > opt.price_tol) {
    res.status = IvStatus::BelowMinVol;
    res.sigma = opt.sigma_min;
    return false;
  }
  return true;
}

}  // namespace

IvResult solve_vol(const std::function<double(double)> &price_of, double target, const IvOptions &opt) {
  IvResult res;
  double flo, fhi;
  if(!bracket(price_of, target, opt, res, flo, fhi)) return res;
  if(std::fabs(flo) <= opt.price_tol) return IvResult{IvStatus::Ok, opt.sigma_min, 0, false};
  if(std::fabs(fhi) <= opt.price_tol) return IvResult{IvStatus::Ok, opt.sigma_max, 0, false};
  return brent(price_of, target, opt.sigma_min, opt.sigma_max, flo, fhi, opt);
}

IvResult bsm_implied_vol(double price, const BsmInputs &in, const IvOptions &opt) {
  IvResult res;
  if(!(in.spot > 0) || !(in.strike > 0) || !(in.t > 0) || !std::isfinite(price)) return res;
  if(price < european_lower_bound(in) - opt.price_tol) {
    res.status = IvStatus::BelowIntrinsic;
    return res;
  }
  if(price > european_upper_bound(in) + opt.price_tol) {
    res.status = IvStatus::AboveUpperBound;
    return res;
  }
  BsmInputs x = in;
  auto price_of = [&](double s) {
    x.sigma = s;
    return bsm_price(x);
  };
  double flo, fhi;
  if(!bracket(price_of, price, opt, res, flo, fhi)) return res;

  // Newton from the guess (or the Brenner-Subrahmanyam at-the-money estimate), inside [lo, hi]
  double lo = opt.sigma_min, hi = opt.sigma_max;
  double s = in.sigma > 0 ? in.sigma : std::sqrt(2 * 3.14159265358979323846 / in.t) * price / in.spot;
  s = std::clamp(s, lo, hi);
  for(int it = 1; it <= opt.max_iter; it++) {
    x.sigma = s;
    Greeks g = bsm_greeks(x);
    double f = g.price - price;
    res.iterations = it;
    if(std::fabs(f) <= opt.price_tol) {
      res.status = IvStatus::Ok;
      res.sigma = s;
      return res;
    }
    if(f > 0) hi = s;
    else lo = s;
    double vega = g.vega_per_point * 100.0;   // per 1.00 of sigma
    double next = vega > 1e-10 ? s - f / vega : -1;
    if(!(next > lo && next < hi) || it > 20) {
      // Newton left the bracket (or is slow): finish with Brent on what is left of it
      x.sigma = lo;
      double fl = bsm_price(x) - price;
      x.sigma = hi;
      double fh = bsm_price(x) - price;
      IvResult b = brent(price_of, price, lo, hi, fl, fh, opt);
      b.iterations += it;
      return b;
    }
    s = next;
  }
  res.status = IvStatus::NoConvergence;
  res.sigma = s;
  return res;
}

IvResult american_implied_vol(double price, const TreeInputs &in, const IvOptions &opt) {
  IvResult res;
  if(!(in.spot > 0) || !(in.strike > 0) || !(in.t > 0) || !std::isfinite(price)) return res;
  const bool call = in.right == OptionRight::Call;
  double intrinsic = std::max(call ? in.spot - in.strike : in.strike - in.spot, 0.0);
  if(!in.american) {
    BsmInputs b{in.spot, in.strike, in.t, in.r, in.q, 0, in.right};
    intrinsic = european_lower_bound(b);
  }
  if(price < intrinsic - opt.price_tol) {
    res.status = IvStatus::BelowIntrinsic;
    return res;
  }
  double upper = call ? in.spot : in.strike;
  if(price > upper + opt.price_tol) {
    res.status = IvStatus::AboveUpperBound;
    return res;
  }
  TreeInputs x = in;
  IvOptions o = opt;
  o.price_tol = std::max(opt.price_tol, 1e-7);
  return solve_vol(
      [&](double s) {
        x.sigma = s;
        return binomial_price(x);
      },
      price, o);
}

}  // namespace pricing
}  // namespace ooa
