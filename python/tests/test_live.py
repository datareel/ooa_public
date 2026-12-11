# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The live data path: ooa.marketdata.alpaca_live with canned answers, the activity tracker, the quote recorder and
the cores host polling live (a fake HTTP client; the live data gate compares poll_once with ooa_prod's)."""
import io
import json
import os
import random
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.agents import cores_cli  # noqa: E402
from ooa.agents.cores import core_add  # noqa: E402
from ooa.core.clock import system_wall  # noqa: E402
from ooa.marketdata.alpaca_live import AlpacaConfig, AlpacaLiveSource, url_part  # noqa: E402
from ooa.marketdata.options_activity import ActivityTracker  # noqa: E402
from ooa.parity.live_cases import fixtures  # noqa: E402
from ooa.store.chain_store import ChainStore  # noqa: E402
from ooa.store.quote_recorder import QuoteRecorder, RecorderConfig  # noqa: E402


def fake_get(fx, calls):
    def get(url, headers):
        calls.append(url)
        path = url[len('https://data.alpaca.markets'):]
        if path.startswith('/v2/stocks/') and '/snapshot' in path:
            f = 'stock_' + path[11:path.find('/snapshot')]
        elif path.startswith('/v1beta1/options/snapshots/'):
            tok = url.split('&page_token=')[1] if '&page_token=' in url else 'first'
            f = 'opt_' + path[27:path.find('?')] + '_' + tok
        else:
            return 404, '{}', ''
        p = os.path.join(fx, f + '.json')
        return (200, open(p).read(), '') if os.path.exists(p) else (404, '{}', '')
    return get


class LiveTest(unittest.TestCase):
    def test_poll_share_activity_record(self):
        with tempfile.TemporaryDirectory() as d:
            fixtures(random.Random(3), d, ['SPY'], {'SPY': 600.5}, '')
            calls = []
            now = system_wall()
            src = AlpacaLiveSource(AlpacaConfig(underlyings=['SPY'], shared_dir=os.path.join(d, 'shared'), feed='opra'),
                                   fake_get(d, calls), lambda: now)
            rows = src.poll_once()
            self.assertEqual(rows[0].underlying, 'SPY')
            self.assertGreater(len(rows), 10)
            self.assertIn('strike_price_gte=510.42&strike_price_lte=690.58', calls[1])
            latest = json.load(open(os.path.join(d, 'shared', 'latest.json')))
            self.assertIn('SPY', latest['underlyings'])
            act = ActivityTracker()
            for r in rows:
                act.observe(r)
            self.assertTrue(act.write(os.path.join(d, 'feed'), now))
            self.assertFalse(act.write(os.path.join(d, 'feed'), now))   # nothing new
            rec = QuoteRecorder(RecorderConfig(dir=os.path.join(d, 'db'), min_free_gb=0))
            for r in rows:
                rec.observe(r)
            n = rec.flush(now, set())
            self.assertGreater(n, 0)
            self.assertEqual(rec.flush(now + 1, set()), 0)   # not a minute yet
            self.assertEqual(url_part('BRK.B/x y'), 'BRK.B%2Fx%20y')

    def test_live_host(self):
        with tempfile.TemporaryDirectory() as d:
            fixtures(random.Random(4), os.path.join(d, 'fx'), ['SPY'], {'SPY': 600.5}, '')
            root = os.path.join(d, 'data', 'cores')
            self.assertEqual(core_add(root, 'a', {'model': {'backend': 'stub'}, 'underlyings': ['SPY']}), '')
            os.makedirs(os.path.join(d, 'data', 'feed', 'options', 'requests'))
            open(os.path.join(d, 'data', 'feed', 'options', 'requests', 'osa_test.txt'), 'w').write('# OSA\nqqq\nbad ticker!\n')
            calls = []
            out = io.StringIO()
            os.environ.setdefault('APCA_API_KEY_ID', 'test-key')       # the fake client ignores them; the poller needs both
            os.environ.setdefault('APCA_API_SECRET_KEY', 'test-secret')
            with redirect_stdout(out):
                rc = cores_cli.cores_host({'polls': '2', 'poll-seconds': '1', 'rescan-sec': '1', 'osa-data': os.path.join(d, 'osa'),
                                           'db-min-free-gb': '0'}, root, http_get=fake_get(os.path.join(d, 'fx'), calls))
            self.assertEqual(rc, 0)
            text = out.getvalue()
            self.assertIn('a started: new account', text)
            self.assertIn('polls 2', text)
            self.assertTrue(any('/options/snapshots/QQQ' in c for c in calls))   # the requested name is polled too
            self.assertTrue(os.path.exists(os.path.join(d, 'data', 'feed', 'options', 'latest.json')))
            self.assertGreater(os.path.getsize(os.path.join(root, 'a', 'journal.jsonl')), 0)


if __name__ == '__main__':
    unittest.main()
