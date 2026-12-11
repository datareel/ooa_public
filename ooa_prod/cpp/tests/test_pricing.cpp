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
// Pricing: Black-Scholes-Merton (Hull reference values, parity, Greeks against finite differences), the binomial
// tree (Hull's American examples, convergence to BSM, early exercise), implied volatility (round trips, statuses).
// Reference values: J. Hull, Options, Futures, and Other Derivatives (examples cited by name below).
// ----------------------------------------------------------- //
#include <cmath>
#include <cstdio>
#include <utility>

#include "binomial.h"
#include "bsm.h"
#include "iv.h"
#include "test_main.h"

using namespace ooa;
using namespace ooa::pricing;

namespace {
bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
#define CHECK_NEAR(a, b, tol)                                                                    \
  do {                                                                                           \
    double _a = (a), _b = (b);                                                                   \
    if(!near(_a, _b, (tol))) {                                                                   \
      char _m[256];                                                                              \
      std::snprintf(_m, sizeof(_m), "%s ~ %s (%.10g vs %.10g, tol %g)", #a, #b, _a, _b, double(tol)); \
      ooa_test::fail(__FILE__, __LINE__, _m);                                                    \
    }                                                                                            \
  } while(0)

BsmInputs call(double s, double k, double t, double r, double q, double v) {
  return BsmInputs{s, k, t, r, q, v, OptionRight::Call};
}
BsmInputs put(double s, double k, double t, double r, double q, double v) {
  return BsmInputs{s, k, t, r, q, v, OptionRight::Put};
}
}  // namespace

// ---- BSM ----

TEST(bsm_hull_reference) {
  // Hull: S=42, K=40, r=10%, sigma=20%, T=0.5 -> call 4.76, put 0.81
  CHECK_NEAR(bsm_price(call(42, 40, 0.5, 0.10, 0, 0.20)), 4.7594, 5e-4);
  CHECK_NEAR(bsm_price(put(42, 40, 0.5, 0.10, 0, 0.20)), 0.8086, 5e-4);
}

TEST(bsm_hull_greeks) {
  // Hull's Greeks example: S=49, K=50, r=5%, sigma=20%, T=20 weeks (0.3846): call 2.40, delta 0.522,
  // gamma 0.066, theta -4.31 per year, vega 12.1 per 1.00 of sigma, rho 8.91 per 1.00 of r
  Greeks g = bsm_greeks(call(49, 50, 0.3846, 0.05, 0, 0.20));
  CHECK_NEAR(g.price, 2.40, 5e-3);
  CHECK_NEAR(g.delta, 0.522, 1e-3);
  CHECK_NEAR(g.gamma, 0.066, 1e-3);
  CHECK_NEAR(g.theta_per_year, -4.31, 1e-2);
  CHECK_NEAR(g.theta_per_day, -4.31 / 365, 1e-4);
  CHECK_NEAR(g.vega_per_point, 0.121, 1e-3);
  CHECK_NEAR(g.rho_per_point, 0.0891, 1e-3);
}

TEST(bsm_put_call_parity_grid) {
  int n = 0;
  for(double s : {50.0, 90.0, 100.0, 110.0, 200.0})
    for(double t : {0.01, 0.25, 1.0, 3.0})
      for(double r : {0.0, 0.05})
        for(double q : {0.0, 0.03})
          for(double v : {0.05, 0.3, 1.2}) {
            double c = bsm_price(call(s, 100, t, r, q, v)), p = bsm_price(put(s, 100, t, r, q, v));
            CHECK_NEAR(c - p, s * std::exp(-q * t) - 100 * std::exp(-r * t), 1e-9 * s);
            n++;
          }
  CHECK_EQ(n, 240);
}

TEST(bsm_greeks_match_finite_differences) {
  for(OptionRight right : {OptionRight::Call, OptionRight::Put})
    for(double s : {80.0, 100.0, 125.0})
      for(double t : {0.1, 1.0}) {
        BsmInputs in{s, 100, t, 0.04, 0.02, 0.35, right};
        Greeks g = bsm_greeks(in);
        auto bump_spot = [&](double h) {
          BsmInputs u = in, d = in;
          u.spot += h;
          d.spot -= h;
          return std::make_pair(bsm_price(u), bsm_price(d));
        };
        auto [du, dd] = bump_spot(1e-5 * s);
        CHECK_NEAR(g.delta, (du - dd) / (2e-5 * s), 1e-6);
        const double hs = 1e-3 * s;
        auto [pu, pd] = bump_spot(hs);
        CHECK_NEAR(g.gamma, (pu - 2 * g.price + pd) / (hs * hs), 1e-4);
        BsmInputs up = in, dn = in;
        up.sigma += 1e-4; dn.sigma -= 1e-4;
        CHECK_NEAR(g.vega_per_point, (bsm_price(up) - bsm_price(dn)) / 2e-4 * 0.01, 1e-7);
        up = in; dn = in;
        up.r += 1e-5; dn.r -= 1e-5;
        CHECK_NEAR(g.rho_per_point, (bsm_price(up) - bsm_price(dn)) / 2e-5 * 0.01, 1e-6);
        up = in; dn = in;
        up.t += 1e-5; dn.t -= 1e-5;   // theta is minus the derivative in time to expiry
        CHECK_NEAR(g.theta_per_year, -(bsm_price(up) - bsm_price(dn)) / 2e-5, 1e-4);
      }
}

TEST(bsm_edges) {
  CHECK_EQ(bsm_price(call(110, 100, 0, 0.05, 0, 0.3)), 10.0);   // expired: intrinsic
  CHECK_EQ(bsm_price(put(110, 100, 0, 0.05, 0, 0.3)), 0.0);
  CHECK_NEAR(bsm_price(call(110, 100, 1, 0.05, 0, 0)), 110 - 100 * std::exp(-0.05), 1e-12);   // zero vol
}

// ---- binomial ----

TEST(binomial_hull_american_put) {
  // Hull: S=50, K=50, r=10%, sigma=40%, T=5 months, 5-step CRR tree -> 4.49 (converges to about 4.28)
  TreeInputs in;
  in.spot = 50; in.strike = 50; in.t = 5.0 / 12; in.r = 0.10; in.sigma = 0.40;
  in.right = OptionRight::Put; in.american = true; in.method = TreeMethod::CRR; in.steps = 5;
  CHECK_NEAR(binomial_price(in), 4.49, 5e-3);
  in.steps = 500;
  CHECK_NEAR(binomial_price(in), 4.283, 2e-3);   // Hull: 500 steps 4.283
  in.method = TreeMethod::LeisenReimer; in.steps = 201;
  CHECK_NEAR(binomial_price(in), 4.284, 2e-3);
}

TEST(binomial_hull_cash_dividend) {
  // Hull: S=52, K=50, r=10%, sigma=40%, T=5 months, dividend $2.06 in 3.5 months, 5-step CRR tree,
  // escrowed dividend -> American put 4.44
  TreeInputs in;
  in.spot = 52; in.strike = 50; in.t = 5.0 / 12; in.r = 0.10; in.sigma = 0.40;
  in.right = OptionRight::Put; in.method = TreeMethod::CRR; in.steps = 5;
  in.dividends = {{3.5 / 12, 2.06}};
  CHECK_NEAR(binomial_price(in), 4.44, 5e-3);
}

TEST(binomial_converges_to_bsm_european) {
  for(double s : {80.0, 100.0, 120.0})
    for(double t : {0.1, 1.0})
      for(double q : {0.0, 0.03}) {
        BsmInputs b = call(s, 100, t, 0.05, q, 0.25);
        double ref = bsm_price(b);
        TreeInputs in;
        in.spot = s; in.strike = 100; in.t = t; in.r = 0.05; in.q = q; in.sigma = 0.25;
        in.american = false;
        in.method = TreeMethod::CRR; in.steps = 2000;
        CHECK_NEAR(binomial_price(in), ref, 5e-3);
        in.method = TreeMethod::LeisenReimer; in.steps = 201;
        CHECK_NEAR(binomial_price(in), ref, 1e-4);
        Greeks tg = binomial_greeks(in), bg = bsm_greeks(b);
        CHECK_NEAR(tg.delta, bg.delta, 2e-3);
        CHECK_NEAR(tg.gamma, bg.gamma, 2e-3);
        CHECK_NEAR(tg.vega_per_point, bg.vega_per_point, 2e-3);
        CHECK_NEAR(tg.rho_per_point, bg.rho_per_point, 2e-3);
        CHECK_NEAR(tg.theta_per_day, bg.theta_per_day, 2e-3);
      }
}

TEST(american_put_at_least_european) {
  for(double s : {60.0, 90.0, 100.0, 110.0, 150.0})
    for(double t : {0.1, 0.5, 2.0})
      for(double r : {0.01, 0.05, 0.10}) {
        TreeInputs in;
        in.spot = s; in.strike = 100; in.t = t; in.r = r; in.sigma = 0.3; in.right = OptionRight::Put;
        double am = binomial_price(in);
        in.american = false;
        double eu = binomial_price(in);
        CHECK(am >= eu - 1e-12);
        CHECK(am >= std::max(100 - s, 0.0) - 1e-12);
      }
}

TEST(early_exercise_premium_deep_itm_put) {
  TreeInputs in;
  in.spot = 60; in.strike = 100; in.t = 1.0; in.r = 0.05; in.sigma = 0.25; in.right = OptionRight::Put;
  double am = binomial_price(in);
  double eu = bsm_price(put(60, 100, 1.0, 0.05, 0, 0.25));
  CHECK(am - eu > 1.0);       // the European put is below intrinsic (40); the American is worth at least 40
  CHECK_NEAR(am, 40.0, 1e-9); // deep enough that exercising now is optimal
  CHECK(eu < 40.0);
  // An American call on a stock with no dividends is never exercised early
  in.right = OptionRight::Call; in.spot = 140;
  double ac = binomial_price(in);
  CHECK_NEAR(ac, bsm_price(call(140, 100, 1.0, 0.05, 0, 0.25)), 1e-3);
}

TEST(american_call_dividend_early_exercise) {
  // A deep ITM call just before a large dividend is worth more American than European
  TreeInputs in;
  in.spot = 100; in.strike = 70; in.t = 0.25; in.r = 0.03; in.sigma = 0.2; in.right = OptionRight::Call;
  in.dividends = {{0.1, 5.0}};
  double am = binomial_price(in);
  in.american = false;
  double eu = binomial_price(in);
  CHECK(am > eu + 0.5);
}

// ---- implied volatility ----

TEST(iv_round_trip_grid) {
  int solved = 0, skipped = 0, newton_only = 0, total = 0;
  for(OptionRight right : {OptionRight::Call, OptionRight::Put})
    for(double k : {50.0, 70.0, 90.0, 100.0, 110.0, 130.0, 160.0})
      for(double t : {0.02, 0.1, 0.5, 1.0, 2.0})
        for(double v : {0.08, 0.2, 0.5, 1.0, 2.5}) {
          BsmInputs in{100, k, t, 0.04, 0.01, v, right};
          double p = bsm_price(in);
          total++;
          // Vol is not identifiable when the time value is below a hundredth of a cent
          if(p - european_lower_bound(in) < 1e-4) {
            skipped++;
            continue;
          }
          BsmInputs guess = in;
          guess.sigma = 0;
          IvResult r = bsm_implied_vol(p, guess);
          CHECK(r.status == IvStatus::Ok);
          CHECK_NEAR(r.sigma, v, 1e-5);
          if(r.status == IvStatus::Ok) solved++;
          if(!r.used_brent) newton_only++;
        }
  std::printf("    iv grid: %d solved, %d skipped (no time value), %d by Newton alone\n", solved, skipped, newton_only);
  CHECK_EQ(total, 350);
  CHECK_EQ(solved, total - skipped);   // every case with time value solved
  CHECK(skipped < 100);
}

TEST(iv_statuses) {
  BsmInputs in = call(100, 80, 0.5, 0.05, 0, 0.3);
  CHECK(bsm_implied_vol(15.0, in).status == IvStatus::BelowIntrinsic);   // under S - K e^-rT = 21.98
  CHECK(bsm_implied_vol(100.5, in).status == IvStatus::AboveUpperBound); // over S
  IvOptions narrow;
  narrow.sigma_max = 0.5;
  CHECK(bsm_implied_vol(bsm_price(call(100, 80, 0.5, 0.05, 0, 0.9)), in, narrow).status == IvStatus::AboveUpperBound);
  CHECK(bsm_implied_vol(std::nan(""), in).status == IvStatus::BadInput);
  BsmInputs expired = in;
  expired.t = 0;
  CHECK(bsm_implied_vol(21, expired).status == IvStatus::BadInput);
  CHECK_EQ(std::string(to_string(IvStatus::BelowIntrinsic)), std::string("below_intrinsic"));
}

TEST(iv_american_round_trip) {
  for(double k : {80.0, 100.0, 120.0})
    for(double v : {0.15, 0.4, 0.9}) {
      TreeInputs in;
      in.spot = 100; in.strike = k; in.t = 0.5; in.r = 0.05; in.sigma = v; in.right = OptionRight::Put;
      in.steps = 101;
      in.dividends = {{0.2, 1.0}};
      double p = binomial_price(in);
      // Exercising now is optimal (K=120, low vol): the price is the intrinsic value and no vol is implied
      if(p - std::max(k - 100.0, 0.0) < 1e-4) {
        CHECK(k > 100);
        continue;
      }
      IvResult r = american_implied_vol(p, in);
      CHECK(r.status == IvStatus::Ok);
      CHECK_NEAR(r.sigma, v, 1e-5);
    }
  TreeInputs in;
  in.spot = 100; in.strike = 120; in.t = 0.5; in.r = 0.05; in.right = OptionRight::Put;
  CHECK(american_implied_vol(19.0, in).status == IvStatus::BelowIntrinsic);   // under 20
}

int main() { return ooa_test::run_all(); }
