# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.core unit tests (the parity gate checks it against ooa_prod's C++; these check the behaviors that are not text)."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import (Date, EventQueue, EventType, OptionRight, QuoteUpdate, SimClock, Timer,  # noqa: E402
                      UnderlyingQuote, default_contract, eastern_to_utc, parse_occ, run_events, utc_to_eastern_date)


class CoreTest(unittest.TestCase):
    def test_occ_round_trip(self):
        o, why = parse_occ('AAPL  250117C00190000')
        self.assertEqual(why, '')
        self.assertEqual(o.root, 'AAPL')
        self.assertEqual(o.expiry, Date(2025, 1, 17))
        self.assertEqual(o.right, OptionRight.CALL)
        self.assertEqual(o.strike_milli, 190000)
        self.assertEqual(o.to_occ21(), 'AAPL  250117C00190000')
        self.assertEqual(parse_occ(o.to_compact())[0], o)
        self.assertEqual(parse_occ('AAPL  250230C00190000'), (None, 'expiry is not a calendar date'))

    def test_contract_defaults(self):
        c = default_contract(parse_occ('SPXW261218P05900000')[0])
        self.assertEqual((c.underlying, c.exercise.value, c.settlement.value, c.settle_time.value), ('SPX', 'european', 'cash', 'pm'))
        self.assertEqual(default_contract(parse_occ('AAPL1 270115C00150000')[0]).underlying, 'AAPL')

    def test_eastern_round_trip(self):
        t = eastern_to_utc(Date(2026, 3, 8), 9, 30)   # the DST start day: EDT
        self.assertEqual(utc_to_eastern_date(t), (Date(2026, 3, 8), 9 * 3600 + 30 * 60))

    def test_event_loop_order_and_floor(self):
        q, clock, seen = EventQueue(), SimClock.replay(0), []
        q.push(10, Timer(1, 'a'))
        q.push(5, UnderlyingQuote('XYZ', 1000000))
        q.push(10, QuoteUpdate())

        def handler(e, now, queue):
            seen.append((e.type(), e.ts, now))
            if e.type() == EventType.UNDERLYING:
                queue.push(1, Timer(2, 'late'))   # in the past: runs at now (5), after what is queued at 5

        self.assertEqual(run_events(q, clock, handler), 4)
        self.assertEqual(seen, [(EventType.UNDERLYING, 5, 5), (EventType.TIMER, 5, 5), (EventType.TIMER, 10, 10),
                                (EventType.QUOTE, 10, 10)])

    def test_live_clock_sleeps_until_the_event(self):
        wall = [100]
        clock = SimClock.live(wall=lambda: wall[0], sleep=lambda ns: wall.__setitem__(0, wall[0] + ns))
        self.assertEqual(clock.advance_to(150), 150)
        self.assertEqual(clock.advance_to(120), 150)   # never back


if __name__ == '__main__':
    unittest.main()
