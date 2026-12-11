# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.portfolio: ledger and margin behaviors (the parity gate compares them with ooa_prod's C++)."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import parse_occ  # noqa: E402
from ooa.portfolio import Ledger, MarginInputs, MarginPosition, Posting, compute_margin  # noqa: E402
from ooa.portfolio.ledger import UnbalancedTransaction  # noqa: E402


class PortfolioTest(unittest.TestCase):
    def test_fifo_and_realized(self):
        l = Ledger()
        l.deposit(1, 100000000)
        l.trade(2, 'O:X', 100, 2, 20000, 13000, 'buy 2 @2.00')
        l.trade(3, 'O:X', 100, 1, 30000, 6500, 'buy 1 @3.00')
        r = l.trade(4, 'O:X', 100, -2, 40000, 13000, 'sell 2 @4.00')
        self.assertEqual((r.closed, r.realized), (2, 2 * 20000 * 100))   # the first lot (2 @ 2.00) closes first
        self.assertEqual(l.position('O:X'), 1)
        self.assertEqual(l.basis('O:X'), 30000 * 100)
        self.assertEqual(l.check(), '')
        with self.assertRaises(UnbalancedTransaction):
            l._post(5, 'bad', [Posting('cash', 1)])

    def test_iron_condor_needs_the_larger_side(self):
        legs = [('SPY261218C00110000', -1), ('SPY261218C00115000', 1), ('SPY261218P00090000', -1), ('SPY261218P00080000', 1)]
        inp = MarginInputs([MarginPosition(parse_occ(s)[0], q, 100, 1000) for s, q in legs], {}, {'SPY': 1000000})
        r = compute_margin(inp)
        self.assertEqual([m.kind for m in r.lines], ['condor'])
        self.assertEqual(r.option_requirement, 10 * 10000 * 100)   # the put side's $10 width


if __name__ == '__main__':
    unittest.main()
