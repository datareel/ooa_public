# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.marketdata: the sources' behaviors (the parity gate checks the records against ooa_prod's C++)."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.core import Date  # noqa: E402
from ooa.marketdata import (CsvReplaySource, MarketRecord, SyntheticConfig, SyntheticSource, VectorSource,  # noqa: E402
                            load_osa_chain_open_interest, read_all)


class MarketDataTest(unittest.TestCase):
    def test_csv_source_and_errors(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'q.csv')
            open(p, 'w').write('# a recording\ntime,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest\n'
                               '2026-12-14T09:30:00,U,SPY,,,600,,,,\n2026-12-14T09:31:00,O,SPY261218C00600000,1,1.1,,,,,\n'
                               '2026-12-14T09:29:00,U,SPY,,,601,,,,\n')
            src = CsvReplaySource(p)
            rows = read_all(src)
            self.assertEqual(len(rows), 2)
            self.assertEqual(rows[1].underlying, 'SPY')
            self.assertTrue(src.error.endswith(':5: rows out of time order'))
            self.assertEqual(CsvReplaySource(os.path.join(d, 'none.csv')).error, 'cannot open ' + os.path.join(d, 'none.csv'))

    def test_vector_source_is_stable_by_time(self):
        rows = [MarketRecord(ts=2, underlying='b'), MarketRecord(ts=1, underlying='a'), MarketRecord(ts=2, underlying='c')]
        self.assertEqual([r.underlying for r in read_all(VectorSource(rows))], ['a', 'b', 'c'])

    def test_synthetic_is_deterministic(self):
        mk = lambda: SyntheticSource(SyntheticConfig(seed=7, days=2, expiries=[Date(2026, 12, 18)], start=Date(2026, 12, 7)))  # noqa: E731
        a, b = read_all(mk()), read_all(mk())
        self.assertEqual([r.csv() for r in a], [r.csv() for r in b])
        self.assertEqual(len(a), 2 * 13 * (1 + 5 * 2))

    def test_osa_chain_open_interest(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, 'all_stocks', 'XYZ'))
            open(os.path.join(d, 'all_stocks', 'XYZ', 'XYZ_options_20261201_200000.csv'), 'w').write(
                'contractSymbol,openInterest\nXYZ261218C00100000,11\n')
            open(os.path.join(d, 'all_stocks', 'XYZ', 'XYZ_options_20261202_200000.csv'), 'w').write(
                'Type,contractSymbol,openInterest\nCall,XYZ261218C00100000,1234\n')
            out = {}
            self.assertEqual(load_osa_chain_open_interest(d, ['XYZ', 'NOPE'], out), 1)
            self.assertEqual(out, {'XYZ261218C00100000': 1234})


if __name__ == '__main__':
    unittest.main()
