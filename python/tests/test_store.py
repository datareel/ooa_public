# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.store: import, replay and reopen (the parity gate checks the queries against ooa_prod's DataReel store)."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import Date, parse_occ  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.store import ChainStore, DbReplaySource, import_source  # noqa: E402


class StoreTest(unittest.TestCase):
    def test_import_replay_and_reopen(self):
        cfg = SyntheticConfig(seed=3, days=1, expiries=[Date(2026, 12, 18)], start=Date(2026, 12, 7))
        with tempfile.TemporaryDirectory() as d:
            st = ChainStore()
            self.assertEqual(st.open(d, False), d + ': no chain store (quotes.sqlite)')
            self.assertEqual(st.open(d, True), '')
            n, err = import_source(SyntheticSource(cfg), st)
            self.assertEqual((n, err), (13 * 11, ''))
            st.close()
            self.assertEqual(st.open(d, False), '')
            self.assertEqual(st.count(), n)
            rows = read_all(DbReplaySource(st))
            self.assertEqual([r.csv() for r in rows], [r.csv() for r in read_all(SyntheticSource(
                SyntheticConfig(seed=3, days=1, expiries=[Date(2026, 12, 18)], start=Date(2026, 12, 7))))])
            last = rows[-1].ts
            self.assertEqual(len(st.chain_at('SYN', last)), 10)
            self.assertIsNotNone(st.quote_at(parse_occ('SYN261218C00100000')[0], last))
            self.assertIsNone(st.quote_at(parse_occ('SYN261218C00100000')[0], rows[0].ts - 1))
            st.close()


if __name__ == '__main__':
    unittest.main()
