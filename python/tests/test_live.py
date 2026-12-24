# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The live data path: ooa.marketdata.alpaca_live with canned answers, the activity tracker, the quote recorder and
the cores host polling live (a fake HTTP client; the live data gate compares poll_once with ooa_prod's)."""
import io
import itertools
import json
import os
import random
import sys
import tempfile
import threading
import unittest
from contextlib import redirect_stdout
from dataclasses import replace

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
os.environ['OSA_DATA'] = '/nonexistent/ooa_test_osa_data'   # never the person's own (a live host writes there)
from ooa.agents import cores_cli  # noqa: E402
from ooa.agents.cores import core_add  # noqa: E402
from ooa.core.calendar import parse_time  # noqa: E402
from ooa.core.clock import system_wall  # noqa: E402
from ooa.core.event_queue import POLL_COMPLETE, POLL_MORE, POLL_NONE  # noqa: E402
from ooa.core.types import K_NS_PER_SECOND  # noqa: E402
from ooa.marketdata.alpaca_live import AlpacaConfig, AlpacaLiveSource, FarRange, alpaca_key_error, url_part  # noqa: E402
from ooa.marketdata.alpaca_parse import parse_option_snapshots  # noqa: E402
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

    PAGE = ('{"snapshots": {"%s": {"latestQuote": {"ap": 2.10, "as": 12, "bp": 2.00, "bs": 7, "t": "%s"}}}, "next_page_token": null}')

    def source(self, now, down=None, seen=None):
        """A poller on one stock and one near call; a request for puts (the far chain) answers a far put."""
        os.environ.update(OOA_TEST_KEY_ID='test-key-id', OOA_TEST_SECRET='test-secret')

        def get(url, headers):
            if seen is not None:
                seen.append((dict(headers)['APCA-API-KEY-ID'], url))
            if '&type=put' in url:
                return (500, '', '') if down and down['far'] else (200, self.PAGE % ('XYZ270416P00080000', '2026-12-14T14:59:50Z'), '')
            if '/options/' in url:
                return (500, '', '') if down and down['near'] else (200, self.PAGE % ('XYZ261218C00100000', '2026-12-14T14:59:55Z'), '')
            return (403, '', '') if dict(headers)['APCA-API-KEY-ID'] == 'fake-refused' else (
                200, '{"latestTrade": {"p": 101.25}, "latestQuote": {"ap": 101.3, "bp": 101.2}}', '')
        c = AlpacaConfig(underlyings=['XYZ'], key_env='OOA_TEST_KEY_ID', secret_env='OOA_TEST_SECRET', poll_seconds=1, feed='opra')
        return AlpacaLiveSource(c, get, now), get, c

    def test_quote_times(self):
        """The exchange's quote time is kept, so a frozen answer is seen as old."""
        now = parse_time('2026-12-17T14:05:00Z')

        def one(t):
            rows, _, err = parse_option_snapshots('{"snapshots": {"XYZ261218C00100000": {"latestQuote": {"ap": 2.1, "bp": 2.0%s}}}}' % t, now)
            self.assertFalse(err)
            return rows[0]
        r = one(', "t": "2026-12-17T14:00:00Z"')
        self.assertEqual((r.ts, r.quote().ts), (now, parse_time('2026-12-17T14:00:00Z')))
        base = parse_time('2026-12-17T14:00:12Z')
        self.assertEqual(one(', "t": "2026-12-17T14:00:12.123456789Z"').quote().ts, base + 123456789)
        self.assertEqual(one(', "t": "2026-12-17T14:00:12.5Z"').quote().ts, base + 500000000)
        for bad in ('', ', "t": "soon"', ', "t": 5', ', "t": "2026-12-17T14:00:12.Z"', ', "t": "2026-12-17T14:00:12.1x3Z"', ', "t": "2026-12-17T14:05:09Z"'):
            self.assertEqual(one(bad).quote().ts, now)
        self.assertNotIn(str(r.quote_ts), r.csv())

    def test_osa_five_minute_bars_have_the_right_price_time(self):
        """OSA V2 writes five minute bars (12/24/2026): the price time is the bar's own end, and a bar still forming is
        never stamped later than it was seen. Scratch files only, never the live feed."""
        from ooa.core import eastern_to_utc, Date
        t0 = eastern_to_utc(Date(2026, 12, 14), 10, 0)

        def sec(s):
            return t0 + s * 10 ** 9
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, '2026-12-14'))
            path = os.path.join(d, '2026-12-14', 'bars.jsonl')

            def add(start, c, f, s='XYZ'):
                with open(path, 'a') as o:
                    o.write(json.dumps({'k': 'm', 's': s, 'ts': t0 // 10 ** 9 + start, 'c': c, 'f': f}) + '\n')
            src = AlpacaLiveSource(AlpacaConfig(underlyings=['XYZ'], osa_bars_dir=d), lambda url, h: (500, '', ''), lambda: 0)

            def price(at, u='XYZ'):
                r = src.osa_price(u, sec(at))
                return None if r is None else (r.last, (r.quote_ts - t0) // 10 ** 9)
            for start in range(-6600, -300, 300):           # 20 steps and more: the interval is known
                add(start, 100.0, 1)
            add(-300, 100.5, 1)                             # 9:55 to 10:00, finished
            add(-300, 50.0, 1, 'NEW')                       # one bar only: the file's interval counts for it too
            self.assertEqual(price(20), (1005000, 0))       # its end (it was 9:56: 4 minutes too old)
            self.assertEqual(price(20, 'NEW'), (500000, 0))
            self.assertEqual(price(170), (1005000, 0))
            add(0, 101.0, 0)                                # forming, written between the reads at 170 and 190
            self.assertEqual(price(190), (1010000, 170))
            self.assertEqual(price(210), (1010000, 170))    # nothing new was written: the same time
            add(0, 101.2, 0)
            self.assertEqual(price(230), (1012000, 210))
            add(0, 101.3, 1)                                # finished
            self.assertEqual(price(330), (1013000, 300))
            add(300, 101.4, 0)
            self.assertEqual(price(332), (1014000, 330))
            self.assertIsNone(price(332 + 181))             # older than bar_max_age_sec: Alpaca is asked instead

    def test_osa_bar_price_time_is_never_later_than_seen(self):
        from ooa.marketdata.alpaca_live import OsaBar, osa_bar_price_time

        def at(interval, now, start=6000, **kw):
            b = OsaBar(start=start, close=1.0, **{k: v * 10 ** 9 if k in ('after', 'seen') else v for k, v in kw.items()})
            return osa_bar_price_time(b, interval, now * 10 ** 9) // 10 ** 9
        self.assertEqual(at(60, 6400, final=True, seen=6400), 6060)     # one minute bars, as before
        self.assertEqual(at(300, 6400, final=True, seen=6400), 6300)
        self.assertEqual(at(600, 6500, final=True, seen=6400), 6400)    # not later than it was seen
        self.assertEqual(at(0, 6400, final=True, seen=6400), 6000)      # not known: the older time
        self.assertEqual(at(300, 6400, start=6120, final=True, seen=6400), 6120)   # a stray bar off the grid
        self.assertEqual(at(300, 6100, seen=6100), 6000)                # forming at the first read of the file
        self.assertEqual(at(300, 6200, after=6080, seen=6100), 6080)
        self.assertEqual(at(0, 6200, after=6080, seen=6100), 6080)      # not known: the read before is still sure
        self.assertEqual(at(300, 6370, after=6350, seen=6370), 6300)    # a forming line read late: the bar's end
        self.assertEqual(at(300, 6370, after=5990, seen=6370), 6000)    # the read before was before the bar
        self.assertEqual(at(300, 5900, after=5990, seen=6370), 5900)    # never in the future

    def test_osa_bar_interval_from_the_steps(self):
        from ooa.marketdata.alpaca_live import osa_bar_interval
        for steps, want in (({}, 0), ({600: 1}, 0), ({300: 19}, 0), ({300: 20}, 300), ({60: 500, 120: 40}, 60),
                            ({300: 60, 600: 90}, 300),                          # more gaps than steps of the real one
                            ({60: 3, 240: 3, 300: 5000, 600: 80}, 300),         # stray bars
                            ({120: 1, 300: 19}, 0),                             # a stray in a young file: nothing is known yet
                            ({120: 1, 300: 21}, 300),
                            ({900: 12, 600: 9}, 0),                             # 20 steps and more, but all of them gaps
                            ({600: 2, 2700: 2, 3300: 2, 7500: 13, 11400: 1}, 0)):
            self.assertEqual(osa_bar_interval(steps), want, steps)

    def test_osa_bars_have_one_interval_for_the_file(self):
        """A symbol with gaps, too few bars, one minute bars, stray bars and a replaced file: a price may look older
        than it is, never newer. Scratch files only."""
        from ooa.core import eastern_to_utc, Date
        t0 = eastern_to_utc(Date(2026, 12, 14), 10, 0)

        def line(sym, start, c, f):
            return json.dumps({'k': 'm', 's': sym, 'ts': t0 // 10 ** 9 + start, 'c': c, 'f': f}) + '\n'

        def bars(sym, step, n):   # n finished bars, the last one ends at 10:00
            return ''.join(line(sym, -i * step, 50, 1) for i in range(n, 0, -1))
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, '2026-12-14'))
            path = os.path.join(d, '2026-12-14', 'bars.jsonl')
            src = [None]

            def write(text, mode):
                with open(path, mode) as f:
                    f.write(text)

            def new(text):
                write(text, 'w')
                src[0] = AlpacaLiveSource(AlpacaConfig(underlyings=['GAP', 'XYZ'], osa_bars_dir=d), lambda url, h: (500, '', ''), lambda: 0)

            def at(sym, s):
                r = src[0].osa_price(sym, t0 + s * 10 ** 9)
                return None if r is None else (r.quote_ts - t0) // 10 ** 9
            five = bars('XYZ', 300, 25)
            # GAP trades seldom: its own steps are 30 and 10 minutes, the file's bars are 5 minutes long
            new(line('GAP', -2700, 9.0, 1) + line('GAP', -900, 9.1, 1) + line('GAP', -300, 9.2, 1) + five)
            self.assertEqual((at('GAP', 100), at('XYZ', 101)), (0, 0))
            new(line('GAP', -900, 9.1, 1) + five)              # its last bar ended 10 minutes ago
            self.assertEqual((at('GAP', 20), at('XYZ', 20)), (None, 0))
            new(bars('XYZ', 300, 2) + line('XYZ', 0, 50, 1))   # too few bars: the start counts
            self.assertEqual(at('XYZ', 130), 0)
            new(line('GAP', -600, 9, 1) + bars('XYZ', 60, 25) + line('GAP', -60, 9.1, 1))
            self.assertEqual((at('XYZ', 5), at('GAP', 6)), (0, 0))
            stray = line('ODD', -600, 1, 1) + line('ODD', -360, 1, 1)
            new(stray + bars('XYZ', 300, 20))                  # a young file: 9:55 counts, too old
            self.assertIsNone(at('XYZ', 20))
            new(stray + bars('XYZ', 300, 25) + bars('ABC', 300, 25))
            self.assertEqual(at('XYZ', 20), 0)
            new(five + bars('ABC', 300, 25) + line('XYZ', -120, 60, 1))   # a stray bar of the symbol itself
            self.assertEqual(at('XYZ', 20), -120)
            new(five + line('XYZ', 0, 53, 0))
            self.assertEqual(at('XYZ', 70), 0)
            write(line('XYZ', 0, 54, 0), 'w')                  # the file is replaced by a shorter one
            self.assertEqual(at('XYZ', 90), 0)                 # when this line was written is not known
            write(line('XYZ', 0, 55, 0), 'a')
            self.assertEqual(at('XYZ', 130), 90)
            write(line('XYZ', 0, 56, 1), 'a')
            self.assertEqual(at('XYZ', 310), 300)              # the interval known before is kept

    def test_stale_and_back_are_said_once(self):
        t, down = [parse_time('2026-12-17T10:29:40')], {'near': False, 'far': False}
        src, _, _ = self.source(lambda: t[0], down)
        rows = src.poll_once()
        self.assertEqual([r.poll for r in rows], [POLL_MORE, POLL_NONE, POLL_COMPLETE])
        self.assertEqual(rows[0].last, rows[2].last)
        down['near'], seen = True, []
        for _ in range(10):
            t[0] += 15 * K_NS_PER_SECOND
            self.assertEqual(src.poll_once()[-1].poll, POLL_COMPLETE)   # the cores still run (their exits)
            seen += src.take_notices()
        self.assertEqual(len(seen), 1)
        self.assertIn('XYZ option quotes stale since 2026-12-17T10:29:40', seen[0])
        self.assertIn('HTTP 500', seen[0])
        down['near'] = False
        t[0] += 15 * K_NS_PER_SECOND
        src.poll_once()
        seen = src.take_notices()
        self.assertEqual(len(seen), 1)
        self.assertIn('XYZ option quotes are back', seen[0])

    def test_settings_and_keys_change_live(self):
        seen = []
        src, get, c = self.source(lambda: parse_time('2026-12-14T10:00:00'), seen=seen)
        src.poll_once()
        self.assertEqual({k for k, _ in seen}, {'test-key-id'})
        self.assertFalse([u for _, u in seen if 'feed=indicative' in u])
        self.assertEqual(alpaca_key_error('fake-refused', 'x', get), 'Alpaca answered HTTP 403')
        self.assertEqual(alpaca_key_error('fake-new', 'x', get), '')
        self.assertTrue(alpaca_key_error('', 'x', get))
        del seen[:]
        src.set_poll_settings(replace(c, feed='indicative', underlyings=[]))   # the names are not one of the settings it takes
        src.set_keys('fake-new', 'fake-new-secret')
        self.assertTrue(src.poll_once())
        self.assertEqual({k for k, _ in seen}, {'fake-new'})
        self.assertTrue([u for _, u in seen if 'feed=indicative' in u])
        self.assertEqual(src.underlyings(), ['XYZ'])

    def test_far_chain(self):
        seen, down = [], {'near': False, 'far': False}
        src, _, _ = self.source(lambda: parse_time('2026-12-14T10:00:00'), down, seen)
        f = FarRange(min_days=60, max_days=180, min_otm_pct=10, max_otm_pct=40)
        src.set_far({'XYZ': f})
        self.assertFalse(src.far_once() or seen)   # no price known yet: nothing asked
        self.assertFalse([r for r in src.poll_once() if r.far])
        self.assertFalse([u for _, u in seen if '&type=' in u])
        rows = src.far_once()
        self.assertEqual([(r.far, r.quote_ts) for r in rows], [(True, parse_time('2026-12-14T09:59:50'))])
        self.assertIn('&type=put&expiration_date_gte=2027-02-12&expiration_date_lte=2027-06-12&strike_price_gte=60.75&strike_price_lte=91.13', seen[-1][1])
        src.set_far({'XYZ': replace(f, keep_lo=105, keep_hi=105)})   # held, and in the money after a fall: still asked for
        src.far_once()
        self.assertIn('&strike_price_lte=105.00', seen[-1][1])
        down['far'], errors = True, src.errors
        self.assertFalse(src.far_once())
        self.assertEqual(src.errors, errors + 1)
        self.assertIn('far chain: HTTP 500', src.last_error)
        self.assertTrue(src.poll_once())
        self.assertFalse(src.take_notices())

    def test_far_chain_never_holds_up_the_common_poll(self):
        cv, st, tick = threading.Condition(), {'hang': False, 'asked': 0, 'out': 0, 'most': 0}, itertools.count(1)
        _, inner, c = self.source(lambda: 0)
        start = parse_time('2026-12-14T10:00:00')

        def get(url, headers):
            if '&type=put' in url:
                with cv:
                    st['asked'] += 1
                    st['out'] += 1
                    st['most'] = max(st['most'], st['out'])
                    cv.notify_all()
                    cv.wait_for(lambda: not st['hang'], 60)
                    st['out'] -= 1
            return inner(url, headers)
        src = AlpacaLiveSource(replace(c, max_polls=0), get, lambda: start + next(tick) * (K_NS_PER_SECOND // 100))
        src.set_far({'XYZ': FarRange(min_days=60)})
        last = [0]

        def read(n, want_far):
            complete = far = 0
            while complete < n or (want_far and not far):
                r = src.next()
                self.assertGreaterEqual(r.ts, last[0])   # record times never go back
                last[0] = r.ts
                complete += r.poll == POLL_COMPLETE
                far += r.far
            return far
        src.start()
        try:
            read(4, True)
            with cv:
                self.assertTrue(3 <= st['asked'] <= src.polls)
                st['hang'] = True
                self.assertTrue(cv.wait_for(lambda: st['out'] == 1, 30))
                asked = st['asked']
            read(4, False)   # the common poll goes on, complete, while the far answer hangs
            with cv:
                self.assertEqual(st['asked'], asked)
                st['hang'] = False
                cv.notify_all()
            self.assertGreater(read(2, True), 0)
            self.assertEqual((st['most'], src.errors), (1, 0))
        finally:
            with cv:
                st['hang'] = False
                cv.notify_all()
            src.stop()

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
