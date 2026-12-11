# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.gui: the windows' data side (--dump) against a served replay, and the launcher config (no display needed;
the windows themselves were checked by snapshot against the C++ ones)."""
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.api.http_api import ApiServer  # noqa: E402
from ooa.core import Date  # noqa: E402
from ooa.core.event_queue import OrderSubmit  # noqa: E402
from ooa.core.occ import parse_occ  # noqa: E402
from ooa.gui import ai_traders, launcher, manual_trader, portfolio, vol_surface  # noqa: E402
from ooa.gui.common import money, num  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.trading import Session, SessionConfig  # noqa: E402


class GuiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        src = lambda: SyntheticSource(SyntheticConfig(seed=11, days=3, expiries=[Date(2026, 12, 18), Date(2027, 1, 15)],  # noqa: E731
                                                      start=Date(2026, 12, 7)))
        s = Session(SessionConfig(account_type='margin'), io.StringIO(), read_all(src())[0].ts)
        s.run(src(), read_all(src())[0].ts + 3600 * 10 ** 9)
        s.submit_now(OrderSubmit(contract=parse_occ('SYN261218C00100000')[0], intent='BTO', quantity=3))
        cls.api = ApiServer(s)
        cls.api.start(0)
        cls.o = {'port': cls.api.port, 'underlying': 'SYN', 'snapshot': '', 'snapshot_delay_ms': 0, 'dump': True}

    @classmethod
    def tearDownClass(cls):
        cls.api.stop()

    def test_formats(self):
        self.assertEqual(num(1234567.891), '1,234,567.89')
        self.assertEqual(num(-1234.5, 1), '-1,234.5')
        self.assertEqual(money(-121), '-$121.00')
        self.assertEqual(money(2500000), '$2.50M')

    def test_dumps(self):
        t = manual_trader.dump(self.o)
        self.assertIn('(margin account, virtual)', t)
        self.assertIn('Chain SYN 2027-01-15', t)
        self.assertIn('O:SYN261218C00100000', t)
        p = portfolio.dump(self.o)
        self.assertIn('Positions and Greeks', p)
        self.assertIn('Book payoff at 2026-12-18', p)
        v = vol_surface.dump(self.o)
        self.assertIn('Implied volatility by strike (SYN', v)
        self.assertIn('+10%', v)

    def test_ticket(self):
        o, why = manual_trader.ticket_json([['SYN261218C00100000', 'BTO', 1]], 2, 'limit', 'DAY', '1.25', '')
        self.assertEqual((o['symbol'], o['limit'], o['qty']), ('SYN261218C00100000', '1.25', 2))
        self.assertEqual(manual_trader.ticket_json([], 1, 'market', 'DAY', '', '')[0], None)
        self.assertIn('needs a limit', manual_trader.ticket_json([['X', 'BTO', 1]], 1, 'limit', 'DAY', '', '')[1])
        o, _ = manual_trader.ticket_json([['A', 'BTO', 1], ['B', 'STO', 1]], 1, 'market', 'GTC', '', '')
        self.assertEqual(len(o['legs']), 2)

    def test_launcher_and_traders(self):
        title, apps, errors = launcher.parse_config('[launcher]\ntitle = T\n[OOA Vol Surface (dev)]\ncommand = x\n[OOA Vol Surface (dev)]\nbad\n')
        self.assertEqual((title, len(apps)), ('T', 1))
        self.assertEqual(launcher.short_label('OOA Vol Surface (dev)'), 'VS.de')
        self.assertEqual(len(errors), 2)
        with tempfile.TemporaryDirectory() as d:
            self.assertIn('No AI traders', ai_traders.dump(d))


if __name__ == '__main__':
    unittest.main()
