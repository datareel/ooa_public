# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.trading.session's helpers (preview, replace, model book, Greeks, restore), ooa.trading.ticket and the flow
strategy (the parity gates compare them with ooa_prod's C++; these pin the behaviour)."""
import io
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import Date  # noqa: E402
from ooa.core.occ import OptionRight, parse_occ  # noqa: E402
from ooa.core.event_queue import OrderSubmit  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.trading import Session, SessionConfig  # noqa: E402
from ooa.trading.recovery import recover_journal_text  # noqa: E402
from ooa.trading.strategy import FlowStrategy, attach_strategy, make_strategy, read_tag  # noqa: E402
from ooa.trading.ticket import PayoffLeg, payoff_at, summarize  # noqa: E402

C100 = parse_occ('SYN261218C00100000')[0]


def source():
    return SyntheticSource(SyntheticConfig(seed=11, days=3, expiries=[Date(2026, 12, 18)], start=Date(2026, 12, 7)))


class TicketTest(unittest.TestCase):
    def test_bull_call_spread(self):
        legs = [PayoffLeg(right=OptionRight.CALL, strike=100, qty=1, entry=3.0),
                PayoffLeg(right=OptionRight.CALL, strike=110, qty=-1, entry=1.0)]
        self.assertAlmostEqual(payoff_at(legs, 90), -200)
        self.assertAlmostEqual(payoff_at(legs, 120), 800)
        s = summarize(legs, 60, 150, 300)
        self.assertAlmostEqual(s.max_profit, 800)
        self.assertAlmostEqual(s.max_loss, -200)
        self.assertEqual(len(s.breakevens), 1)
        self.assertAlmostEqual(s.breakevens[0], 102)
        self.assertFalse(s.unbounded_profit or s.unbounded_loss)


class HelpersTest(unittest.TestCase):
    def session(self, account='cash'):
        out = io.StringIO()
        s = Session(SessionConfig(account_type=account), out, read_all(source())[0].ts)
        return s, out

    def test_preview_replace_greeks_restore(self):
        s, out = self.session('margin')
        s.run(source(), read_all(source())[0].ts + 3600 * 10 ** 9)   # the first hour of quotes
        pv = s.preview(OrderSubmit(contract=C100, intent='BTO', quantity=2))
        self.assertTrue(pv.ok, pv.reason)
        self.assertEqual(pv.legs[0].price, s.quote(C100).ask)
        self.assertEqual(pv.cash_change, -2 * pv.legs[0].price * 100 - pv.fees)
        self.assertGreater(pv.greeks_after.delta, pv.greeks_before.delta)
        self.assertTrue(pv.payoff.unbounded_profit)
        id = s.submit_now(OrderSubmit(contract=C100, intent='BTO', quantity=2, type='limit', limit=100, tif='GTC'))
        new, why = s.replace_now(id, 3, 200, 0)
        self.assertEqual(why, '')
        self.assertEqual(s.order(id).state, 'cancelled')
        self.assertEqual(s.order(new).decision[-1], ('replaces', str(id)))
        self.assertEqual(s.replace_now(999, 1, 0, 0), (0, 'unknown order'))
        s.submit_now(OrderSubmit(contract=C100, intent='BTO', quantity=1))
        self.assertEqual([p.name for p, _ in s.model_book()], ['O:SYN261218C00100000'])
        self.assertGreater(s.greeks().delta, 0)
        s.snapshot_now()
        self.assertIn('"event": "snapshot"', s.journal.recent[-1])
        r, err = recover_journal_text(out.getvalue())
        self.assertTrue(r.ok(), r.mismatches)
        s2, out2 = self.session('margin')
        s2.restore(r.ledger, r.working, r.next_order_id, r.check_json())
        self.assertEqual(s2.ledger.cash(), s.ledger.cash())
        self.assertEqual(sorted(s2.orders), sorted(o.id for o in r.working))
        self.assertIn('"event": "restart"', out2.getvalue())

    def test_flow_strategy(self):
        self.assertEqual(read_tag(100, 100), 'thin')
        self.assertEqual(read_tag(900, 100), 'heavy_calls')
        self.assertEqual(read_tag(100, 900), 'heavy_puts')
        self.assertEqual(read_tag(500, 400), 'balanced')
        self.assertIsNone(make_strategy('momentum'))
        self.assertEqual(make_strategy('flow:SPY,QQQ').underlyings, ['SPY', 'QQQ'])
        s, _ = self.session()
        attach_strategy(s, FlowStrategy())
        s.run(source())
        self.assertEqual(s.violations, [])


class StockOrdersTest(unittest.TestCase):
    """Shares (12/06/2026): buys at the ask, sales at the bid, shorts need a margin account, the books recover."""
    def test_fills_margin_and_recovery(self):
        from ooa.marketdata.records import UNDERLYING, MarketRecord, VectorSource
        recs = read_all(source())
        t0 = recs[0].ts

        def und(ts, bid, ask):
            return MarketRecord(ts=ts, kind=UNDERLYING, underlying='XYZ', bid=bid, ask=ask, last=(bid + ask) // 2)
        out = io.StringIO()
        s = Session(SessionConfig(account_type='margin'), out, t0)
        s.run(VectorSource([und(t0 + 1, 999800, 1000200), und(t0 + 3600 * 10 ** 9, 1049800, 1050200)]), t0 + 2)
        b = s.submit_now(OrderSubmit(stock='XYZ', intent='BTO', quantity=100))
        self.assertEqual(s.order(b).state, 'filled')
        self.assertEqual(s.order(b).average_price(), 1000200)
        self.assertEqual(s.ledger.position('S:XYZ'), 100)
        self.assertTrue(s.order(s.submit_now(OrderSubmit(stock='XYZ', intent='STO', quantity=10))).reason.startswith('position is long'))
        lim = s.submit_now(OrderSubmit(stock='XYZ', intent='STC', quantity=100, type='limit', limit=1045000))
        self.assertEqual(s.order(lim).state, 'accepted')
        s.run(VectorSource([und(t0 + 3600 * 10 ** 9, 1049800, 1050200)]))
        self.assertEqual(s.order(lim).state, 'filled')
        self.assertEqual(s.order(lim).average_price(), 1049800)
        self.assertEqual(s.ledger.realized_pnl(), 4960000)
        self.assertEqual(s.order(s.submit_now(OrderSubmit(stock='XYZ', intent='STO', quantity=50))).state, 'filled')
        self.assertEqual(s.ledger.position('S:XYZ'), -50)
        self.assertEqual(s.order(s.submit_now(OrderSubmit(stock='XYZ', intent='BTC', quantity=50))).state, 'filled')
        s.snapshot_now()
        r, err = recover_journal_text(out.getvalue())
        self.assertTrue(r.ok(), r.mismatches)
        self.assertEqual(r.ledger.cash(), s.ledger.cash())
        c = Session(SessionConfig(), io.StringIO(), t0)
        c.run(VectorSource([und(t0 + 1, 999800, 1000200)]))
        self.assertEqual(c.order(c.submit_now(OrderSubmit(stock='XYZ', intent='STO', quantity=10))).reason,
                         'short stock needs a margin account')


if __name__ == '__main__':
    unittest.main()
