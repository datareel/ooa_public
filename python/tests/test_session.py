# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.trading.session: a short replay (the parity gate compares whole journals with ooa_prod's)."""
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import Date  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.trading import Session, SessionConfig, load_orders_csv  # noqa: E402


class SessionTest(unittest.TestCase):
    def test_round_trip_and_expiry(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'o.csv')
            open(p, 'w').write('time,intent,symbol,qty\n2026-12-07T10:00:00,BTO,SYN261211C00100000,1\n'
                               '2026-12-07T10:30:00,STC,SYN261211C00100000,1\n')
            orders, err = load_orders_csv(p)
            self.assertEqual(err, '')
            mk = lambda: SyntheticSource(SyntheticConfig(seed=7, days=5, expiries=[Date(2026, 12, 11)], start=Date(2026, 12, 7)))  # noqa: E731
            out = io.StringIO()
            s = Session(SessionConfig(), out, read_all(mk())[0].ts)
            for ts, o in orders:
                s.schedule_order(ts, o)
            s.run(mk())
            events = [l.split('"event": "')[1].split('"')[0] for l in out.getvalue().splitlines()]
            self.assertEqual(events.count('fill'), 2)
            self.assertEqual(s.violations, [])
            self.assertEqual(s.ledger.open_instruments(), [])
            a = s.account()
            self.assertEqual(a.equity, 100000 * 10000 + a.realized - a.fees)   # flat: cash = capital + realized - fees
            self.assertEqual(a.fees, 2 * 6500)


if __name__ == '__main__':
    unittest.main()
