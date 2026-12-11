# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.portfolio.analytics, ooa.trading.recovery and ooa.trading.report (the parity gates compare them with
ooa_prod's C++ on thousands of cases; these pin the behaviour)."""
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import Date  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.portfolio.analytics import MarketState, ModelPosition, attribute, model_value, what_if  # noqa: E402
from ooa.trading import Session, SessionConfig, load_orders_csv  # noqa: E402
from ooa.trading.recovery import recover_journal_text, recover_summary  # noqa: E402
from ooa.trading.report import build_report_text, format_report  # noqa: E402


class AnalyticsTest(unittest.TestCase):
    def test_stock_and_option_values(self):
        self.assertEqual(model_value(ModelPosition('S:X', True, qty=-100), MarketState(spot=50)), -5000)
        call = ModelPosition('c', strike=100, qty=2)
        self.assertAlmostEqual(model_value(call, MarketState(120, .2, 0.0)), 2 * 100 * 20)   # expired: intrinsic

    def test_attribution_explains_a_small_move(self):
        p = ModelPosition('c', strike=100, qty=1)
        a = attribute(p, MarketState(100, .25, .5, .04), MarketState(101, .26, .5 - 1 / 365, .04))
        self.assertAlmostEqual(a.explained() + a.residual, a.total, places=9)
        self.assertLess(abs(a.residual), abs(a.total) * 0.01)
        self.assertGreater(a.delta, 0)
        self.assertLess(a.theta, 0)

    def test_what_if_grid(self):
        book = [ModelPosition('p', right='P', strike=95, qty=-1), ModelPosition('S', True, qty=100)]
        now = [MarketState(100, .3, .1, .04), MarketState(100)]
        g = what_if(book, now, [-10, 0, 10], [0, 5], 0)
        self.assertEqual(len(g), 6)
        self.assertEqual(g[2].pnl, 0.0)                         # no move, no vol change
        self.assertAlmostEqual(g[4].by_position[1], 1000.0)    # +10%: 100 shares x $10
        self.assertAlmostEqual(g[0].pnl, sum(g[0].by_position))


class RecoveryReportTest(unittest.TestCase):
    def journal(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'o.csv')
            open(p, 'w').write('time,intent,symbol,qty\n2026-12-07T10:00:00,BTO,SYN261218C00100000,2\n'
                               '2026-12-08T10:30:00,STC,SYN261218C00100000,1\n')
            orders, _ = load_orders_csv(p)
        mk = lambda: SyntheticSource(SyntheticConfig(seed=3, days=4, expiries=[Date(2026, 12, 18)], start=Date(2026, 12, 7)))  # noqa: E731
        out = io.StringIO()
        s = Session(SessionConfig(), out, read_all(mk())[0].ts)
        for ts, o in orders:
            s.schedule_order(ts, o)
        s.run(mk())
        return out.getvalue(), s

    def test_recovery_matches_the_session(self):
        text, s = self.journal()
        r, err = recover_journal_text(text)
        self.assertEqual(err, '')
        self.assertTrue(r.ok(), r.mismatches)
        self.assertEqual(r.ledger.cash(), s.ledger.cash())
        self.assertEqual(r.ledger.open_instruments(), [])          # the last contract expired worthless on 12/18
        self.assertEqual(r.ledger.position('O:SYN261218C00100000'), 0)
        self.assertIn('positions 0, working orders 0', recover_summary(r))
        torn, _ = recover_journal_text(text + '{"event": "fi')    # a crash mid-write
        self.assertTrue(torn.ok())
        lines = text.splitlines()
        dropped = '\n'.join(l for l in lines if '"event": "expired_worthless"' not in l)
        bad, _ = recover_journal_text(dropped)
        self.assertFalse(bad.ok())
        self.assertEqual(recover_journal_text('{"event": "end_of_day"}\n'), (None, 'journal has no start record'))

    def test_report(self):
        text, _ = self.journal()
        r = build_report_text(text)
        self.assertEqual(r.fills, 2)
        self.assertEqual(r.orders_by_outcome, {'filled': 2})
        self.assertEqual([d.date for d in r.days][:2], ['2026-12-07', '2026-12-08'])
        out = format_report(r)
        self.assertTrue(out.startswith('date '))
        self.assertTrue(out.endswith('orders: filled 2\n'))


if __name__ == '__main__':
    unittest.main()
