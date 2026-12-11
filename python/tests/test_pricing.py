# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Port of ooa_prod cpp/tests/test_pricing.cpp (the same cases and tolerances)."""
import math
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))
from ooa.pricing import (CALL, CRR, LEISEN_REIMER, PUT, BsmInputs, CashDividend, IvOptions, IvStatus, RateCurve,
                         TreeInputs, american_implied_vol, binomial_greeks, binomial_price, bsm_greeks,
                         bsm_implied_vol, bsm_price, dividends_pv, european_lower_bound)


def call(s, k, t, r, q, v):
    return BsmInputs(s, k, t, r, q, v, CALL)


def put(s, k, t, r, q, v):
    return BsmInputs(s, k, t, r, q, v, PUT)


class Bsm(unittest.TestCase):
    def test_hull_reference(self):
        self.assertAlmostEqual(bsm_price(call(42, 40, 0.5, 0.10, 0, 0.20)), 4.7594, delta=5e-4)
        self.assertAlmostEqual(bsm_price(put(42, 40, 0.5, 0.10, 0, 0.20)), 0.8086, delta=5e-4)

    def test_hull_greeks(self):
        g = bsm_greeks(call(49, 50, 0.3846, 0.05, 0, 0.20))
        self.assertAlmostEqual(g.price, 2.40, delta=5e-3)
        self.assertAlmostEqual(g.delta, 0.522, delta=1e-3)
        self.assertAlmostEqual(g.gamma, 0.066, delta=1e-3)
        self.assertAlmostEqual(g.theta_per_year, -4.31, delta=1e-2)
        self.assertAlmostEqual(g.theta_per_day, -4.31 / 365, delta=1e-4)
        self.assertAlmostEqual(g.vega_per_point, 0.121, delta=1e-3)
        self.assertAlmostEqual(g.rho_per_point, 0.0891, delta=1e-3)

    def test_put_call_parity_grid(self):
        n = 0
        for s in (50.0, 90.0, 100.0, 110.0, 200.0):
            for t in (0.01, 0.25, 1.0, 3.0):
                for r in (0.0, 0.05):
                    for q in (0.0, 0.03):
                        for v in (0.05, 0.3, 1.2):
                            c, p = bsm_price(call(s, 100, t, r, q, v)), bsm_price(put(s, 100, t, r, q, v))
                            self.assertAlmostEqual(c - p, s * math.exp(-q * t) - 100 * math.exp(-r * t), delta=1e-9 * s)
                            n += 1
        self.assertEqual(n, 240)

    def test_greeks_match_finite_differences(self):
        for right in (CALL, PUT):
            for s in (80.0, 100.0, 125.0):
                for t in (0.1, 1.0):
                    i = BsmInputs(s, 100, t, 0.04, 0.02, 0.35, right)
                    g = bsm_greeks(i)

                    def bump(h):
                        return bsm_price(i.with_(spot=s + h)), bsm_price(i.with_(spot=s - h))
                    du, dd = bump(1e-5 * s)
                    self.assertAlmostEqual(g.delta, (du - dd) / (2e-5 * s), delta=1e-6)
                    hs = 1e-3 * s
                    pu, pd = bump(hs)
                    self.assertAlmostEqual(g.gamma, (pu - 2 * g.price + pd) / (hs * hs), delta=1e-4)
                    self.assertAlmostEqual(g.vega_per_point, (bsm_price(i.with_(sigma=0.35 + 1e-4)) - bsm_price(
                        i.with_(sigma=0.35 - 1e-4))) / 2e-4 * 0.01, delta=1e-7)
                    self.assertAlmostEqual(g.rho_per_point, (bsm_price(i.with_(r=0.04 + 1e-5)) - bsm_price(
                        i.with_(r=0.04 - 1e-5))) / 2e-5 * 0.01, delta=1e-6)
                    self.assertAlmostEqual(g.theta_per_year, -(bsm_price(i.with_(t=t + 1e-5)) - bsm_price(
                        i.with_(t=t - 1e-5))) / 2e-5, delta=1e-4)

    def test_edges(self):
        self.assertEqual(bsm_price(call(110, 100, 0, 0.05, 0, 0.3)), 10.0)
        self.assertEqual(bsm_price(put(110, 100, 0, 0.05, 0, 0.3)), 0.0)
        self.assertAlmostEqual(bsm_price(call(110, 100, 1, 0.05, 0, 0)), 110 - 100 * math.exp(-0.05), delta=1e-12)


class Binomial(unittest.TestCase):
    def test_hull_american_put(self):
        i = TreeInputs(spot=50, strike=50, t=5.0 / 12, r=0.10, sigma=0.40, right=PUT, method=CRR, steps=5)
        self.assertAlmostEqual(binomial_price(i), 4.49, delta=5e-3)
        self.assertAlmostEqual(binomial_price(i.with_(steps=500)), 4.283, delta=2e-3)
        self.assertAlmostEqual(binomial_price(i.with_(method=LEISEN_REIMER, steps=201)), 4.284, delta=2e-3)

    def test_hull_cash_dividend(self):
        i = TreeInputs(spot=52, strike=50, t=5.0 / 12, r=0.10, sigma=0.40, right=PUT, method=CRR, steps=5,
                       dividends=[CashDividend(3.5 / 12, 2.06)])
        self.assertAlmostEqual(binomial_price(i), 4.44, delta=5e-3)

    def test_converges_to_bsm_european(self):
        for s in (80.0, 100.0, 120.0):
            for t in (0.1, 1.0):
                for q in (0.0, 0.03):
                    b = call(s, 100, t, 0.05, q, 0.25)
                    ref = bsm_price(b)
                    i = TreeInputs(spot=s, strike=100, t=t, r=0.05, q=q, sigma=0.25, american=False, method=CRR,
                                   steps=2000)
                    self.assertAlmostEqual(binomial_price(i), ref, delta=5e-3)
                    i = i.with_(method=LEISEN_REIMER, steps=201)
                    self.assertAlmostEqual(binomial_price(i), ref, delta=1e-4)
                    tg, bg = binomial_greeks(i), bsm_greeks(b)
                    for f in ('delta', 'gamma', 'vega_per_point', 'rho_per_point', 'theta_per_day'):
                        self.assertAlmostEqual(getattr(tg, f), getattr(bg, f), delta=2e-3, msg=f)

    def test_american_put_at_least_european(self):
        for s in (60.0, 90.0, 100.0, 110.0, 150.0):
            for t in (0.1, 0.5, 2.0):
                for r in (0.01, 0.05, 0.10):
                    i = TreeInputs(spot=s, strike=100, t=t, r=r, sigma=0.3, right=PUT)
                    am, eu = binomial_price(i), binomial_price(i.with_(american=False))
                    self.assertGreaterEqual(am, eu - 1e-12)
                    self.assertGreaterEqual(am, max(100 - s, 0.0) - 1e-12)

    def test_early_exercise_premium_deep_itm_put(self):
        i = TreeInputs(spot=60, strike=100, t=1.0, r=0.05, sigma=0.25, right=PUT)
        am, eu = binomial_price(i), bsm_price(put(60, 100, 1.0, 0.05, 0, 0.25))
        self.assertGreater(am - eu, 1.0)
        self.assertAlmostEqual(am, 40.0, delta=1e-9)
        self.assertLess(eu, 40.0)
        ac = binomial_price(i.with_(right=CALL, spot=140))
        self.assertAlmostEqual(ac, bsm_price(call(140, 100, 1.0, 0.05, 0, 0.25)), delta=1e-3)

    def test_american_call_dividend_early_exercise(self):
        i = TreeInputs(spot=100, strike=70, t=0.25, r=0.03, sigma=0.2, right=CALL, dividends=[CashDividend(0.1, 5.0)])
        self.assertGreater(binomial_price(i), binomial_price(i.with_(american=False)) + 0.5)


class ImpliedVol(unittest.TestCase):
    def test_round_trip_grid(self):
        solved = skipped = total = 0
        for right in (CALL, PUT):
            for k in (50.0, 70.0, 90.0, 100.0, 110.0, 130.0, 160.0):
                for t in (0.02, 0.1, 0.5, 1.0, 2.0):
                    for v in (0.08, 0.2, 0.5, 1.0, 2.5):
                        i = BsmInputs(100, k, t, 0.04, 0.01, v, right)
                        p = bsm_price(i)
                        total += 1
                        if p - european_lower_bound(i) < 1e-4:
                            skipped += 1
                            continue
                        r = bsm_implied_vol(p, i.with_(sigma=0))
                        self.assertEqual(r.status, IvStatus.OK)
                        self.assertAlmostEqual(r.sigma, v, delta=1e-5)
                        solved += 1
        self.assertEqual(total, 350)
        self.assertEqual(solved, total - skipped)
        self.assertLess(skipped, 100)

    def test_statuses(self):
        i = call(100, 80, 0.5, 0.05, 0, 0.3)
        self.assertEqual(bsm_implied_vol(15.0, i).status, IvStatus.BELOW_INTRINSIC)
        self.assertEqual(bsm_implied_vol(100.5, i).status, IvStatus.ABOVE_UPPER_BOUND)
        narrow = IvOptions(sigma_max=0.5)
        self.assertEqual(bsm_implied_vol(bsm_price(call(100, 80, 0.5, 0.05, 0, 0.9)), i, narrow).status,
                         IvStatus.ABOVE_UPPER_BOUND)
        self.assertEqual(bsm_implied_vol(math.nan, i).status, IvStatus.BAD_INPUT)
        self.assertEqual(bsm_implied_vol(21, i.with_(t=0)).status, IvStatus.BAD_INPUT)

    def test_american_round_trip(self):
        for k in (80.0, 100.0, 120.0):
            for v in (0.15, 0.4, 0.9):
                i = TreeInputs(spot=100, strike=k, t=0.5, r=0.05, sigma=v, right=PUT, steps=101,
                               dividends=[CashDividend(0.2, 1.0)])
                p = binomial_price(i)
                if p - max(k - 100.0, 0.0) < 1e-4:
                    self.assertGreater(k, 100)
                    continue
                r = american_implied_vol(p, i)
                self.assertEqual(r.status, IvStatus.OK)
                self.assertAlmostEqual(r.sigma, v, delta=1e-5)
        i = TreeInputs(spot=100, strike=120, t=0.5, r=0.05, right=PUT)
        self.assertEqual(american_implied_vol(19.0, i).status, IvStatus.BELOW_INTRINSIC)


class Inputs(unittest.TestCase):
    def test_rate_curve(self):
        c = RateCurve([(0.25, 0.04), (1.0, 0.05)])
        self.assertEqual(c.rate(0.1), 0.04)
        self.assertEqual(c.rate(2.0), 0.05)
        self.assertAlmostEqual(c.rate(0.625), 0.045, delta=1e-15)
        self.assertEqual(RateCurve().rate(1.0), 0.0)
        self.assertAlmostEqual(RateCurve.flat(0.05).discount(1.0), math.exp(-0.05), delta=1e-15)

    def test_dividends_pv(self):
        d = [CashDividend(0.1, 1.0), CashDividend(0.6, 1.0)]
        self.assertAlmostEqual(dividends_pv(d, 0.05, 0.0, 0.5), math.exp(-0.005), delta=1e-15)
        self.assertAlmostEqual(dividends_pv(d, 0.05, 0.0, 1.0), math.exp(-0.005) + math.exp(-0.03), delta=1e-15)


if __name__ == '__main__':
    unittest.main()
