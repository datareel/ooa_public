# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.trading orders: the honest fill rules (the parity gate compares them with ooa_prod's C++)."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import QuoteUpdate, parse_occ  # noqa: E402
from ooa.trading import FeeSchedule, FillConfig, Order, OrderLeg, OrderType, simulate_combo, simulate_fill  # noqa: E402


class OrdersTest(unittest.TestCase):
    def test_buys_at_the_ask_sells_at_the_bid(self):
        q = QuoteUpdate(bid=20000, ask=21000, bid_size=5, ask_size=3)
        buy = simulate_fill(Order(intent='BTO', quantity=10), q, FillConfig())
        sell = simulate_fill(Order(intent='STC', quantity=2), q, FillConfig())
        self.assertEqual((buy.qty, buy.price), (3, 21000))   # capped by the displayed ask size
        self.assertEqual((sell.qty, sell.price), (2, 20000))
        self.assertEqual(simulate_fill(Order(intent='BTO', type=OrderType.LIMIT, limit=20500, quantity=1), q, FillConfig()).why_not,
                         'ask above limit')

    def test_combo_all_or_none(self):
        o = Order(intent='COMBO', quantity=2, legs=[OrderLeg(parse_occ('SPY261218C00600000')[0], 'BTO', 1),
                                                   OrderLeg(parse_occ('SPY261218C00610000')[0], 'STO', 1)])
        qa, qb = QuoteUpdate(bid=30000, ask=31000, ask_size=5), QuoteUpdate(bid=10000, ask=11000, bid_size=1)
        self.assertTrue(simulate_combo(o, [qa, qb], FillConfig()).why_not.startswith('all or none'))
        qb.bid_size = 2
        r = simulate_combo(o, [qa, qb], FillConfig())
        self.assertEqual((r.fills, r.net), (True, 21000))

    def test_fee_file(self):
        with tempfile.NamedTemporaryFile('w', suffix='.cfg', delete=False) as f:
            f.write('# fees\nper_contract = 0.50\nmin_per_order = 1\n')
        s = FeeSchedule()
        self.assertEqual(s.load(f.name), '')
        self.assertEqual(s.fill_fee(1, True), 10000)
        os.unlink(f.name)


if __name__ == '__main__':
    unittest.main()
