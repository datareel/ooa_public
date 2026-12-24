#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The live data parity gate (port step 6b): ooa_prod's AlpacaLiveSource::poll_once, ActivityTracker and
QuoteRecorder (cpp/parity/ooa_live_parity.cpp) and ooa.marketdata.alpaca_live, options_activity and
ooa.store.quote_recorder (answer() below) on the same canned Alpaca answers and scripted clocks: every HTTP call
(URLs with their strike windows, page tokens, batches), record, error and counter must print the same, and the
shared options feed and activity files must be byte-identical; the recorder's day stores must hold the same rows.

    live_cases.py run DRIVER DIR [N]     N scenarios (default 60)

Exit 0 all identical, 1 otherwise.
"""
import filecmp
import io
import json
import os
import random
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..'))
from ooa.core.calendar import eastern_iso, parse_time  # noqa: E402
from ooa.marketdata.alpaca_live import AlpacaConfig, AlpacaLiveSource, FarRange  # noqa: E402
from ooa.marketdata.options_activity import ActivityTracker  # noqa: E402
from ooa.store.chain_store import ChainStore, DbReplaySource  # noqa: E402
from ooa.store.quote_recorder import QuoteRecorder, RecorderConfig  # noqa: E402
from ooa.parity.traders_cases import same_tree  # noqa: E402


def _param(url, k):
    p = url.find('&' + k + '=')
    if p < 0:
        return ''
    p += len(k) + 2
    e = url.find('&', p)
    return url[p:] if e < 0 else url[p:e]


def _split(s, c):
    return [x for x in s.split(c) if x]


def answer(case, fx, out):
    down = [False]

    def record(r):
        out.write('  %s,%s,%d,%d,%d,%d\n' % (r.csv(), r.aggressor, r.last_size, r.quote_ts, r.poll, 1 if r.far else 0))

    def notices():
        for n in src.take_notices():
            out.write('  notice: %s\n' % n)

    def get(url, headers):
        out.write('GET %s (%d headers)\n' % (url, len(headers)))
        path = url[len('https://data.alpaca.markets'):]
        f = ''
        if down[0] and '/options/' in path:
            return 500, '', ''
        if path.startswith('/v2/stocks/snapshots?symbols='):
            f = 'batch_' + path[29:]
        elif path.startswith('/v2/stocks/'):
            f = 'stock_' + path[11:path.find('/snapshot')]
        elif path.startswith('/v1beta1/options/snapshots/'):
            tok = _param(url, 'page_token')
            f = 'opt_' + path[27:path.find('?')] + '_' + (tok or 'first')
        p = os.path.join(fx, f + '.json')
        if not os.path.isfile(p):
            if f.startswith('stock_DOWN'):
                return 0, '', 'connection refused'
            return 404, '{"message": "not found"}', ''
        return 200, open(p).read(), ''
    lines = open(case).read().split('\n')
    cfg = AlpacaConfig()
    conv = {'max_days': int, 'stock_batch': int, 'request_poll_seconds': int, 'poll_seconds': int, 'max_pages': int,
            'bar_max_age_sec': int, 'stale_after_sec': int, 'strike_pct': float, 'request_strike_pct': float}
    for l in lines:
        w = _split(l, '\t')
        if len(w) >= 3 and w[0] == 'cfg':
            setattr(cfg, w[1], conv.get(w[1], str)(w[2]))
    clock = [0]
    src = AlpacaLiveSource(cfg, get, lambda: clock[0])
    activity, recorder, oi, keep = ActivityTracker(), None, {}, {}
    for l in lines:
        w = _split(l, '\t')
        if not w or w[0] == 'cfg':
            continue
        if w[0] == 'under':
            src.set_underlyings(_split(w[1], ',') if len(w) > 1 else [])
        elif w[0] == 'requested':
            src.set_requested(set(_split(w[1], ',')) if len(w) > 1 else set())
        elif w[0] == 'keep' and len(w) >= 4:
            keep[w[1]] = (float(w[2]), float(w[3]))
            src.set_keep_strikes(keep)
        elif w[0] == 'oi' and len(w) >= 3:
            oi[w[1]] = int(w[2])
            src.set_open_interest(oi)
        elif w[0] == 'recorder' and len(w) >= 2:
            recorder = QuoteRecorder(RecorderConfig(dir=w[1], min_free_gb=0))
        elif w[0] == 'poll' and len(w) >= 2:
            clock[0] = int(w[1])
            rows = src.poll_once()
            out.write('poll %s: %d records, polls %d, errors %d, stock calls %d, option calls %d, from osa %d, skipped requested %d\n' % (
                eastern_iso(clock[0]), len(rows), src.polls, src.errors, src.stock_calls, src.option_calls, src.prices_from_osa,
                src.skipped_requested))
            out.write('  last error: %s\n' % src.last_error)
            for r in rows:
                record(r)
                activity.observe(r)
                if recorder is not None:
                    recorder.observe(r)
            notices()
        elif w[0] == 'barfile' and len(w) >= 3:   # a copy of the bar file for this side
            os.makedirs(os.path.dirname(w[2]), exist_ok=True)
            shutil.copyfile(w[1], w[2])
        elif w[0] == 'bar' and len(w) >= 3:       # OSA writes on while the host polls
            with open(w[1], 'a') as f:
                f.write(w[2] + '\n')
        elif w[0] == 'down' and len(w) >= 2:
            down[0] = w[1] == '1'
        elif w[0] == 'far' and len(w) >= 9:
            src.set_far({w[1]: FarRange(w[2], int(w[3]), int(w[4]), *[float(x) for x in w[5:9]])})
        elif w[0] == 'farpoll' and len(w) >= 2:
            clock[0] = int(w[1])
            rows = src.far_once()
            out.write('far %d records, calls %d, errors %d, last error: %s\n' % (len(rows), src.far_calls, src.errors, src.last_error))
            for r in rows:
                record(r)
            notices()
        elif w[0] == 'activity' and len(w) >= 3:
            out.write('activity write %d\n' % activity.write(w[1], int(w[2])))
        elif w[0] == 'record' and len(w) >= 2 and recorder is not None:
            n = recorder.flush(int(w[1]), set(_split(w[2], ',')) if len(w) > 2 else set())
            out.write("record %d rows (total %d) note '%s'\n" % (n, recorder.rows_written, recorder.last_note))
        elif w[0] == 'dump' and len(w) >= 2:
            store = ChainStore()
            err = store.open(w[1], False)
            if err:
                out.write('dump: no store\n')
                continue
            db = DbReplaySource(store)
            out.write('dump %s\n' % w[1][w[1].rfind('/') + 1:])
            n = 0
            while True:
                r = db.next()
                if r is None:
                    break
                out.write('  %s\n' % r.csv())
                n += 1
            out.write('  %d rows\n' % n)


# The exchange's own quote times: good ones, with fractions, malformed, missing
QUOTE_TIMES = [{'t': '2026-12-07T14:59:50Z'}, {'t': '2026-12-08T15:00:12.123456789Z'}, {'t': '2026-12-09T15:01:07.5Z'}, {'t': '2026-12-10T15:00:30Z'},
               {'t': 'soon'}, {'t': 5}, {'t': '2026-12-09T15:01:07.Z'}, {}]


def _snap(rnd, sym, exp, right, k, spot):
    intrinsic = max(spot - k, 0) if right == 'C' else max(k - spot, 0)
    mid = round(intrinsic + rnd.uniform(0.05, 4), 2)
    bid, ask = max(round(mid - rnd.uniform(0.01, 0.2), 2), 0), round(mid + rnd.uniform(0.01, 0.2), 2)
    if rnd.random() < .05:
        bid, ask = ask, bid   # crossed: the parser swaps
    s = {'latestQuote': {'bp': bid, 'ap': ask, 'bs': rnd.randint(1, 50), 'as': rnd.randint(1, 50), 'bx': 'C', **rnd.choice(QUOTE_TIMES)},
         'latestTrade': {'p': rnd.choice([bid, ask, mid, round(ask + 0.1, 2)]), 's': rnd.randint(1, 30)},
         'greeks': {'delta': round(rnd.uniform(-1, 1), 4)}, 'impliedVolatility': round(rnd.uniform(0.1, 1), 4)}
    if rnd.random() < .9:
        s['dailyBar'] = {'v': rnd.choice([0, 3, 50, 120, 400, 900, 3000]), 'o': mid}
    if rnd.random() < .05:
        del s['latestTrade']
    return '%s%s%s%08d' % (sym, exp, right, int(round(k * 1000))), s


def fixtures(rnd, fx, syms, spots, day):
    os.makedirs(fx, exist_ok=True)
    for sym in syms:
        spot = spots[sym]
        if not sym.startswith(('MISS', 'DOWN', 'BAR')):
            json.dump({'latestTrade': {'p': spot}, 'latestQuote': {'bp': spot - 0.01, 'ap': spot + 0.01}}, open(os.path.join(fx, 'stock_%s.json' % sym), 'w'))
        if sym.startswith('NOPRICE'):
            json.dump({'latestTrade': {}}, open(os.path.join(fx, 'stock_%s.json' % sym), 'w'))
        exps = ['261211', '261218', '270115']
        strikes = [round(spot * (1 + 0.025 * i), 0) for i in range(-8, 9)]
        snaps = dict(_snap(rnd, sym, e, r, k, spot) for e in exps for r in 'CP' for k in strikes if rnd.random() < .8)
        keys = sorted(snaps)
        pages = rnd.choice([1, 1, 2, 3])
        if sym.startswith('BADPAGE'):
            open(os.path.join(fx, 'opt_%s_first.json' % sym), 'w').write('not json')
            continue
        size = len(keys) // pages + 1
        for p in range(pages):
            doc = {'snapshots': {k: snaps[k] for k in keys[p * size:(p + 1) * size]}}
            if p + 1 < pages:
                doc['next_page_token'] = 'tok%d/%s=' % (p + 2, sym)
            name = 'first' if p == 0 else 'tok%d%%2F%s%%3D' % (p + 1, sym)
            json.dump(doc, open(os.path.join(fx, 'opt_%s_%s.json' % (sym, name)), 'w'))
            if sym.startswith('LOSTPAGE') and p == 0:
                break


def make_case(rnd, d, i):
    fx = os.path.join(d, 'fx%d' % i)
    shutil.rmtree(fx, ignore_errors=True)
    pool = ['SPY', 'QQQ', 'ABC', 'BAR1', 'BAR2', 'DOWN1', 'MISS1', 'NOPRICE1', 'BADPAGE1', 'LOSTPAGE1', 'XY.Z']
    syms = rnd.sample(pool, rnd.randint(2, 7))
    spots = {s: rnd.choice([12.5, 48.0, 101.25, 480.0, 600.5]) for s in syms}
    day = '2026-12-%02d' % rnd.choice([7, 8, 9, 10])
    fixtures(rnd, fx, syms, spots, day)
    plain = [s for s in syms if not s.startswith(('DOWN', 'MISS', 'BAR'))]
    if len(plain) > 1 and rnd.random() < .7:
        json.dump({s: {'latestTrade': {'p': spots[s]}} for s in plain if not s.startswith('NOPRICE')},
                  open(os.path.join(fx, 'batch_%s.json' % ','.join(s.replace('.', '.') for s in syms if not s.startswith('BAR'))), 'w'))
    bars = os.path.join(d, 'bars%d' % i)
    os.makedirs(os.path.join(bars, day), exist_ok=True)
    t0 = parse_time(day + 'T10:00:00') // 10 ** 9
    with open(os.path.join(bars, day, 'bars.jsonl'), 'w') as f:
        step, finished = rnd.choice([1, 5, 5]), rnd.choice([1, 1, True, None])
        for s in ('BAR1', 'BAR2', 'SPY'):
            gaps, stray = rnd.random() < .3, rnd.random() < .3   # seldom traded; a bar off the grid
            for m in sorted(set(range(rnd.choice([-30, -120]), rnd.choice([1, 40]), step)) | ({-rnd.randint(1, 9)} if stray else set())):
                if gaps and rnd.random() < .5:
                    continue
                b = {'k': 'm', 's': s, 'ts': t0 + 60 * m, 'c': round(spots.get(s, 100) + m * 0.01, 2)}
                if finished is not None:
                    b['f'] = finished
                f.write(json.dumps(b) + '\n')
        f.write('{"k": "q", "s": "SPY"}\nnot json\n{"k": "m", "s": "BAR2", "ts": 1, "c": 5}\n{"k": "m", "s": "ABC", "ts": %d, "c": "x"}\n' % t0)
        f.write('{"k": "m", "s": "BAR1", "ts": %d, "c": 9' % t0)   # a torn last line
    L = ['cfg\tfeed\t' + rnd.choice(['opra', 'indicative']), 'cfg\tstrike_pct\t' + rnd.choice(['15', '5', '0', '2.5']),
         'cfg\tstock_batch\t%d' % rnd.choice([100, 2, 1]), 'cfg\trequest_poll_seconds\t%d' % rnd.choice([240, 60]),
         'cfg\trequest_strike_pct\t' + rnd.choice(['0', '10']), 'cfg\tmax_days\t%d' % rnd.choice([30, 45, 7]),
         'cfg\tstale_after_sec\t%d' % rnd.choice([60, 60, 20, 0]), 'cfg\tshared_dir\t{SIDE}/shared', 'cfg\tmax_pages\t%d' % rnd.choice([10, 2])]
    live_bars = False
    if rnd.random() < .7:
        L += ['barfile\t%s\t{SIDE}/bars/%s/bars.jsonl' % (os.path.join(bars, day, 'bars.jsonl'), day), 'cfg\tosa_bars_dir\t{SIDE}/bars',
              'bar\t{SIDE}/bars/%s/bars.jsonl\t}' % day]   # ends the torn line
        live_bars = True
    L += ['under\t' + ','.join(syms), 'recorder\t{SIDE}/db']
    if rnd.random() < .5:
        L.append('requested\t' + ','.join(rnd.sample(syms, rnd.randint(1, len(syms)))))
    if rnd.random() < .4:
        s = rnd.choice(syms)
        L.append('keep\t%s\t%g\t%g' % (s, spots[s] * 0.6, spots[s] * 1.4))
    for _ in range(rnd.randint(0, 3)):
        s = rnd.choice(syms)
        L.append('oi\t%s261218C%08d\t%d' % (s, int(round(spots[s]) * 1000), rnd.randint(0, 5000)))
    t = t0 * 10 ** 9
    for p in range(rnd.randint(2, 6)):
        t += rnd.choice([15, 15, 30, 61, 200, 400]) * 10 ** 9
        if rnd.random() < .3:   # the option pages fail from here on, or work again
            L.append('down\t%d' % rnd.randint(0, 1))
        if live_bars and rnd.random() < .6:   # a bar forming, or its finished line
            now_s = t // 10 ** 9
            start = now_s - now_s % 300 - rnd.choice([0, 0, 300])
            L.append('bar\t{SIDE}/bars/%s/bars.jsonl\t%s' % (day, json.dumps({
                'k': 'm', 's': rnd.choice(['BAR1', 'BAR2', 'SPY']), 'ts': start, 'c': rnd.choice([99.5, 101.25]), 'f': rnd.choice([0, 0, 1])})))
        L.append('poll\t%d' % t)
        if rnd.random() < .4:
            s = rnd.choice(syms)
            k = rnd.choice([(0, 0), (round(spots[s] * 0.7), round(spots[s] * 1.05))])
            L.append('far\t%s\t%s\t%d\t%d\t%g\t%g\t%g\t%g' % (s, rnd.choice('PCB'), rnd.choice([0, 30, 60]), rnd.choice([90, 180]),
                                                              rnd.choice([0, 5, 10]), rnd.choice([20, 45, 100]), k[0], k[1]))
        if rnd.random() < .5:
            L.append('farpoll\t%d' % (t + 10 ** 9))
        if rnd.random() < .3:
            L.append('under\t' + ','.join(rnd.sample(syms, rnd.randint(1, len(syms)))))
        if rnd.random() < .5:
            L.append('activity\t{SIDE}/feed\t%d' % (t + 10 ** 9))
        if rnd.random() < .7:
            L.append('record\t%d\t%s' % (t + 2 * 10 ** 9, rnd.choice(['', '%s261218C%08d' % (syms[0], int(round(spots[syms[0]] * 0.8)) * 1000)])))
    L.append('activity\t{SIDE}/feed\t%d' % (t + 3 * 10 ** 9))
    L.append('dump\t{SIDE}/db/' + day)
    return fx, '\n'.join(L) + '\n'


def main(argv):
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    drv, d, n = argv[1], os.path.abspath(argv[2]), int(argv[3]) if len(argv) > 3 else 60
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(20261210)
    total = same = 0
    bad = []
    for i in range(n):
        fx, text = make_case(rnd, d, i)
        outs = {}
        for side in ('cpp', 'py'):
            sd = os.path.join(d, 's%d_%s' % (i, side))
            shutil.rmtree(sd, ignore_errors=True)
            os.makedirs(sd)
            case = os.path.join(sd, 'case.txt')
            open(case, 'w').write(text.replace('{SIDE}', sd))
            if side == 'cpp':
                r = subprocess.run([drv, case, fx], capture_output=True, text=True, timeout=600)
                outs[side] = (r.stdout, sd)
            else:
                o = io.StringIO()
                answer(case, fx, o)
                outs[side] = (o.getvalue(), sd)
        total += 1
        why = ''
        if outs['cpp'][0] != outs['py'][0]:
            a, b = outs['cpp'][0].split('\n'), outs['py'][0].split('\n')
            k = next((j for j in range(min(len(a), len(b))) if a[j] != b[j]), min(len(a), len(b)))
            why = 'output line %d:\n  cpp    %s\n  python %s' % (k + 1, (a[k] if k < len(a) else '<end>')[:400], (b[k] if k < len(b) else '<end>')[:400])
        else:
            for sub in ('shared', 'feed'):
                x, y = os.path.join(outs['cpp'][1], sub), os.path.join(outs['py'][1], sub)
                if os.path.isdir(x) != os.path.isdir(y):
                    why = sub + ' folder on one side only'
                elif os.path.isdir(x):
                    why = why or same_tree(x, y) or same_tree(y, x)
        if why:
            bad.append(i)
            if len(bad) <= 3:
                print('MISMATCH scenario %d: %s' % (i, why))
        else:
            same += 1
    print('live data parity: %d scenarios, %d identical (calls, records, errors, shared feed, activity, recorder rows), %d differ'
          % (total, same, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
