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
// Binomial tree pricer (see binomial.h).
// ----------------------------------------------------------- //
#include "binomial.h"

#include <algorithm>
#include <cmath>

namespace ooa {
namespace pricing {

namespace {

// Peizer-Pratt method 2 inversion (Leisen and Reimer 1996)
double peizer_pratt(double z, int n) {
  double a = z / (n + 1.0 / 3.0 + 0.1 / (n + 1.0));
  double v = 0.5 + std::copysign(0.5, z) * std::sqrt(1.0 - std::exp(-a * a * (n + 1.0 / 6.0)));
  return v;
}

struct TreeOut {
  double price = 0;
  double delta = 0;
  double gamma = 0;
};

// PV at time `at` of the dividends after `at` (and on or before expiry)
double remaining_div_pv(const std::vector<CashDividend> &divs, double r, double at, double expiry) {
  double pv = 0;
  for(const CashDividend &d : divs)
    if(d.t > at && d.t <= expiry) pv += d.amount * std::exp(-r * (d.t - at));
  return pv;
}

TreeOut run_tree(const TreeInputs &in) {
  TreeOut out;
  const bool call = in.right == OptionRight::Call;
  auto payoff = [&](double s) { return std::max(call ? s - in.strike : in.strike - s, 0.0); };
  if(in.t <= 0 || in.sigma <= 0) {
    BsmInputs b{in.spot, in.strike, in.t, in.r, in.q, in.sigma, in.right};
    Greeks g = bsm_greeks(b);
    out.price = in.american ? std::max(g.price, payoff(in.spot)) : g.price;
    out.delta = g.delta;
    return out;
  }
  int n = std::max(in.steps, 3);
  if(in.method == TreeMethod::LeisenReimer && n % 2 == 0) n++;
  const double dt = in.t / n;
  const double growth = std::exp((in.r - in.q) * dt);
  const double disc = std::exp(-in.r * dt);
  const double s_star = in.spot - remaining_div_pv(in.dividends, in.r, 0.0, in.t);

  double u, d, p;
  if(in.method == TreeMethod::CRR) {
    u = std::exp(in.sigma * std::sqrt(dt));
    d = 1.0 / u;
    p = (growth - d) / (u - d);
  } else {
    double vs = in.sigma * std::sqrt(in.t);
    double d1 = (std::log(s_star / in.strike) + (in.r - in.q + 0.5 * in.sigma * in.sigma) * in.t) / vs;
    double d2 = d1 - vs;
    p = peizer_pratt(d2, n);
    double pbar = peizer_pratt(d1, n);
    u = growth * pbar / p;
    d = (growth - p * u) / (1.0 - p);
  }
  // Degenerate parameters (very low vol, where the drift per step outruns the vol per step and p leaves (0, 1),
  // or LR's inversion saturates): use the drift-centred CRR tree, whose p stays near 1/2
  if(!(p > 1e-12 && p < 1 - 1e-12) || !(u > d) || !(d > 0) || !std::isfinite(u)) {
    double c = (in.r - in.q) * dt, w = in.sigma * std::sqrt(dt);
    u = std::exp(c + w);
    d = std::exp(c - w);
    p = (growth - d) / (u - d);
  }
  const double lu = std::log(u), ld = std::log(d), ls = std::log(s_star);
  auto node_star = [&](int i, int j) { return std::exp(ls + j * lu + (i - j) * ld); };

  std::vector<double> v(n + 1);
  for(int j = 0; j <= n; j++) v[j] = payoff(node_star(n, j));
  double v1[2] = {0, 0}, v2[3] = {0, 0, 0};
  for(int i = n - 1; i >= 0; i--) {
    double extra = in.american ? remaining_div_pv(in.dividends, in.r, i * dt, in.t) : 0.0;
    for(int j = 0; j <= i; j++) {
      double cont = disc * (p * v[j + 1] + (1 - p) * v[j]);
      v[j] = in.american ? std::max(cont, payoff(node_star(i, j) + extra)) : cont;
    }
    if(i == 2) std::copy(v.begin(), v.begin() + 3, v2);
    if(i == 1) std::copy(v.begin(), v.begin() + 2, v1);
  }
  out.price = v[0];
  // Real stock prices at the first two steps
  auto real = [&](int i, int j) { return node_star(i, j) + remaining_div_pv(in.dividends, in.r, i * dt, in.t); };
  out.delta = (v1[1] - v1[0]) / (real(1, 1) - real(1, 0));
  double s20 = real(2, 0), s21 = real(2, 1), s22 = real(2, 2);
  double du = (v2[2] - v2[1]) / (s22 - s21), dd = (v2[1] - v2[0]) / (s21 - s20);
  out.gamma = (du - dd) / (0.5 * (s22 - s20));
  return out;
}

TreeInputs shifted_time(const TreeInputs &in, double h) {
  TreeInputs x = in;
  x.t = std::max(in.t - h, 0.0);
  x.dividends.clear();
  for(const CashDividend &d : in.dividends)
    if(d.t - h > 0) x.dividends.push_back({d.t - h, d.amount});
  return x;
}

}  // namespace

double binomial_price(const TreeInputs &in) { return run_tree(in).price; }

Greeks binomial_greeks(const TreeInputs &in) {
  Greeks g;
  TreeOut base = run_tree(in);
  g.price = base.price;
  g.delta = base.delta;
  g.gamma = base.gamma;
  const double day = 1.0 / 365.0;
  if(in.t > day) {
    g.theta_per_day = run_tree(shifted_time(in, day)).price - base.price;
    g.theta_per_year = g.theta_per_day * 365.0;
  }
  TreeInputs up = in, dn = in;
  up.sigma = in.sigma + 0.01;
  dn.sigma = std::max(in.sigma - 0.01, 1e-6);
  g.vega_per_point = (run_tree(up).price - run_tree(dn).price) / ((up.sigma - dn.sigma) / 0.01);
  up = in;
  dn = in;
  up.r = in.r + 0.01;
  dn.r = in.r - 0.01;
  g.rho_per_point = (run_tree(up).price - run_tree(dn).price) / 2.0;
  return g;
}

}  // namespace pricing
}  // namespace ooa
