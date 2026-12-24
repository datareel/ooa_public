# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.agents.osa_signals: OSA's market feed, short interest, the options volume by side, the watch list for OSA's feed
(the traders parity gate compares the contexts with ooa_prod's; this pins the behaviour)."""
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.agents.osa_signals import (OsaFeedBar, OsaFeedSymbol, feed_history, feed_intraday, feed_technicals, flow_side, osa_inputs, publish_osa_watch,  # noqa: E402
                                    read_osa_feed, short_interest)
from ooa.core.calendar import parse_time  # noqa: E402
from ooa.core.event_queue import QuoteUpdate  # noqa: E402
from ooa.core.occ import parse_occ  # noqa: E402
from ooa.core.types import K_NS_PER_SECOND  # noqa: E402


class OsaSignalsTest(unittest.TestCase):
    def test_feed_inputs_flow_side_watch(self):
        with tempfile.TemporaryDirectory() as d:
            osa = os.path.join(d, 'osa')
            day = os.path.join(osa, 'market', 'feed', '2026-12-14')
            os.makedirs(day)
            os.makedirs(os.path.join(osa, 'market', 'inputs'))
            rows = [json.dumps({'k': 'd', 's': 'XYZ', 'd': '2026-11-%02d' % (i + 1), 'o': 1, 'h': 101 + i, 'l': 99 + i, 'c': 100 + i,
                                'v': 1000.0}) for i in range(30)]
            rows.append(json.dumps({'k': 'd', 's': 'XYZ', 'd': '2026-12-14', 'o': 1, 'h': 1, 'l': 1, 'c': 999, 'v': 1}))
            for t, o, h, l, c, v in (('2026-12-14T08:00:00', 128, 128, 128, 128, 50), ('2026-12-14T09:30:00', 130, 131, 129, 130, 1000),
                                     ('2026-12-14T10:00:00', 130, 133, 130, 132, 1000), ('2026-12-14T10:30:00', 132, 136, 132, 135, 2000),
                                     ('2026-12-14T15:00:00', 135, 500, 135, 500, 1)):
                rows.append(json.dumps({'k': 'm', 's': 'XYZ', 'ts': parse_time(t) // K_NS_PER_SECOND, 'o': o, 'h': h, 'l': l, 'c': c, 'v': v}))
            open(os.path.join(day, 'bars.jsonl'), 'w').write('\n'.join(rows) + '\nnot json\n')
            with open(os.path.join(osa, 'market', 'inputs', 'inputs.json'), 'w') as f:
                json.dump({'updated': '2026-12-14T01:00:00', 'symbols': {'XYZ': {'floatShares': 143280000.0, 'shortPercentOfFloat': 0.2765,
                                                                                 'shortRatio': 7.78}}}, f)
            os.environ['OSA_DATA'] = osa
            try:
                now = parse_time('2026-12-14T10:35:00')
                feed = read_osa_feed({'XYZ'}, now)
                self.assertEqual((len(feed['XYZ'].daily), len(feed['XYZ'].minutes)), (30, 4))
                h = feed_history(feed['XYZ'])
                self.assertEqual((h['change_5d_pct'], h['streak_days'], h['rsi_14'], h['sma_50']), (4.03, 29, 100.0, None))
                i = feed_intraday(feed['XYZ'], now)
                self.assertEqual((i['session'], i['last'], i['change_today_pct'], i['change_30m_pct'], i['volume'], i['vwap']),
                                 ('regular', 135.0, 4.65, 2.27, 4000, 132.58))
                si = short_interest(osa_inputs(), 'XYZ')
                self.assertEqual((si['short_pct_of_float'], si['days_to_cover'], si['float_shares']), (27.65, 7.78, 143280000))
                qs = [QuoteUpdate(parse_occ('XYZ261218C00105000')[0], 10000, 11000, 0, 0, 11000, 900),
                      QuoteUpdate(parse_occ('XYZ261218C00110000')[0], 5000, 5500, 0, 0, 5000, 100)]
                fs = flow_side(qs)
                self.assertEqual((fs['calls_bought_pct'], fs['tags']), (90.0, ['call_buying']))
                self.assertTrue(publish_osa_watch(['XYZ', 'SPY']))
                self.assertFalse(publish_osa_watch(['SPY', 'XYZ']))
            finally:
                os.environ['OSA_DATA'] = '/nonexistent/ooa_test_osa_data'

    def test_technicals(self):
        s, t0 = OsaFeedSymbol(), parse_time('2026-12-14T09:30:00') // K_NS_PER_SECOND
        now = parse_time('2026-12-14T13:00:00')
        self.assertIsNone(feed_technicals(s, now))
        for i in range(40):   # a steady rise
            s.minutes[t0 + 300 * i] = OsaFeedBar(100 + i, 101 + i, 99 + i, 100.5 + i, 1000)
        for i in range(30):
            s.daily['2026-11-%02d' % (i + 1)] = OsaFeedBar(60 + i, 61 + i, 59 + i, 60 + i, 1000)
        r = feed_technicals(s, now)
        f = r['5m']
        self.assertEqual((f['bars'], f['close'], f['state'], f['of'], f['ema9'], f['last_low'], f['prev_low']), (40, 139.5, 'bull', 5, 135.5, 138, 137))
        self.assertNotIn('sma50', f)
        self.assertEqual((r['15m']['bars'], r['60m']['bars'], r['60m']['state'], r['daily']['bars']), (14, 4, 'no_data', 31))
        self.assertEqual((r['session_high'], r['session_low'], r['vwap']), (140, 99, 119.67))
        self.assertIn('atr14_pct', r['daily'])


if __name__ == '__main__':
    unittest.main()
