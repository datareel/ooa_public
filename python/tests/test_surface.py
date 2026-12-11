# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Expiry cutoff, years to expiry, dividend schedule and vol surface (parity-gated against ooa_prod; these check the
behaviors)."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import Date, QuoteUpdate, default_contract, eastern_to_utc, parse_occ  # noqa: E402
from ooa.pricing import (BsmInputs, DividendEntry, DividendSchedule, bsm_price, build_surface, expiry_cutoff,  # noqa: E402
                         years_to_expiry)


class SurfaceTest(unittest.TestCase):
    def test_cutoffs(self):
        pm = default_contract(parse_occ('SPY261218C00600000')[0])
        am = default_contract(parse_occ('SPX261218C05900000')[0])
        self.assertEqual(expiry_cutoff(pm), eastern_to_utc(Date(2026, 12, 18), 16, 0))
        self.assertEqual(expiry_cutoff(am), eastern_to_utc(Date(2026, 12, 18), 9, 30))
        self.assertEqual(years_to_expiry(expiry_cutoff(pm) + 1, pm), 0.0)

    def test_dividends_in_window_sorted(self):
        ds = DividendSchedule([DividendEntry(300, 0.5), DividendEntry(100, 0.2), DividendEntry(50, 1.0), DividendEntry(200, 0)])
        self.assertEqual([d.amount for d in ds.times(60, 300)], [0.2, 0.5])

    def test_surface_recovers_a_flat_vol(self):
        now = eastern_to_utc(Date(2026, 12, 1), 10, 0)
        quotes = []
        for exp in ('261218', '270115'):
            occ_t = parse_occ('XYZ%sC00100000' % exp)[0]
            t = years_to_expiry(now, default_contract(occ_t))
            for k in (90, 95, 100, 105, 110):
                for right in 'CP':
                    o = parse_occ('XYZ%s%s%08d' % (exp, right, k * 1000))[0]
                    px = bsm_price(BsmInputs(100, k, t, 0.04, 0, 0.3, right))
                    p = int(round(px * 10000))
                    quotes.append(QuoteUpdate(contract=o, bid=p, ask=p))
        s = build_surface('XYZ', quotes, 100, now, 0.04)
        self.assertEqual(len(s.smiles), 2)
        self.assertAlmostEqual(s.iv(100, s.smiles[0].t), 0.3, places=4)
        self.assertAlmostEqual(s.iv(97, (s.smiles[0].t + s.smiles[1].t) / 2), 0.3, places=4)
        self.assertEqual(s.calendar_check(), '')


if __name__ == '__main__':
    unittest.main()
