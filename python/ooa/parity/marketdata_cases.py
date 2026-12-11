#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The market data parity gate, Python side (port step 3).

    marketdata_cases.py cases FILE          write the cases
    marketdata_cases.py check CASES CPP_OUT compare ooa_prod's answers (cpp/parity/ooa_marketdata_parity) with ooa.marketdata's

Records are compared as their CSV text plus underlying, last size and aggressor; the generator's draws as %.17g:
byte-equal is the rule. Exit 0 pass, 1 fail.
"""
import json
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core import parse_date  # noqa: E402
from ooa.core.money import money_text, parse_money  # noqa: E402
from ooa.marketdata import (SplitMix64, SyntheticConfig, SyntheticSource, aggressor_side, parse_csv_record,  # noqa: E402
                            parse_open_interest, parse_option_snapshots, parse_stock_snapshot, strike_window)


def g(x):
    return '%.17g' % x


def rec(r):
    return '%s/%s/%d/%s' % (r.csv(), r.underlying, r.last_size, r.aggressor or '-')


def make_cases(seed=20261204):
    rnd = random.Random(seed)
    cases = []

    def add(*f):
        cases.append(['c%05d' % (len(cases) + 1)] + [str(x) for x in f])

    for p in [0, 1, -1, 10000, 12345, -500, 99990000, 7, 100, 1000, -(1 << 62), (1 << 62)]:
        add('mt', p)
    for _ in range(300):
        add('mt', rnd.randint(-10 ** 12, 10 ** 12))
    for s in ['1', '1.5', '-0.05', '+2.25', '0.00001', '0.12340', '0.12345', '.5', '5.', '.', '-', '', '1e3', '1,000',
              '900000000000000', '900000000000001', '12.3456', '00012.0100', '1.2.3', ' 1']:
        add('pm', s)
    for _ in range(300):
        add('pm', '%d.%0*d' % (rnd.randint(0, 99999), rnd.randint(1, 6), rnd.randint(0, 999999)))
    rows = ['2026-12-14T09:30:00,O,SPY261218C00600000,1.25,1.3,1.28,10,12,500,1000',
            '1796653800000000000,U,SPY,,,601.23,,,,', '2026-12-14T09:30:00Z,U,SPY,600,600.5,,,,,',
            '2026-12-14,O,AAPL  261218P00190000,0,0.05,,0,10,,', '2026-12-14T09:30:00,O,SPY261218C00600000,1.3,1.25,,,,,',
            '2026-12-14T09:30:00,X,SPY,1,1,1,,,,', '2026-12-14T09:30:00,U,,1,1,1,,,,', 'bad,U,SPY,1,1,1,,,,',
            '2026-12-14T09:30:00,U,SPY,,,,,,,', '2026-12-14T09:30:00,U,SPY,-1,1,1,,,,', '2026-12-14T09:30:00,U,SPY,1,1,1,a,,,',
            '2026-12-14T09:30:00,U,SPY,1,1,1', ' 2026-12-14T09:30:00 , U , SPY , 1 , 2 , 1.5 ,1,2,3,4\r',
            '2026-12-14T09:30:00,O,BAD,1,1,1,,,,', '2026-12-14T09:30:00,O,SPXW261218P05900000,10,10.5,10.25,1,1,1,1']
    for r in rows:
        add('csv', r)
    for _ in range(200):
        add('csv', '%d,O,%s%02d%02d%02d%s%08d,%s,%s,%s,%s,%s,%s,%s' % (
            1796000000 * 10 ** 9 + rnd.randint(0, 10 ** 15), rnd.choice(['SPY', 'QQQ', 'AAPL', 'SPX']), rnd.randint(26, 28),
            rnd.randint(1, 12), rnd.randint(1, 28), rnd.choice('CP'), rnd.randint(1, 9999) * 500,
            '%.2f' % rnd.uniform(0, 20), '%.2f' % rnd.uniform(0, 21), rnd.choice(['', '%.2f' % rnd.uniform(0, 20)]),
            rnd.choice(['', rnd.randint(0, 500)]), rnd.choice(['', rnd.randint(0, 500)]), rnd.choice(['', rnd.randint(0, 9999)]),
            rnd.choice(['', rnd.randint(0, 99999)])))
    for s in [0, 1, 42, 20261204, (1 << 64) - 1, 0x5DEECE66D]:
        add('rng', s, 50)
    for i in range(40):
        strikes = ','.join(str(k) for k in sorted(rnd.sample([80, 85, 90, 92.5, 95, 97.5, 100, 102.5, 105, 110, 120], rnd.randint(1, 6))))
        exps = ','.join(sorted(rnd.sample(['2026-12-11', '2026-12-18', '2027-01-15', '2026-12-04', '2027-03-19'], rnd.randint(1, 3))))
        add('syn', rnd.randint(0, 10 ** 9), repr(round(rnd.uniform(20, 500), 2)), repr(round(rnd.uniform(0.1, 0.9), 3)),
            rnd.randint(1, 3), rnd.choice([2, 5, 13]), strikes, exps, rnd.choice(['2026-12-05', '2026-12-07', '2026-12-09']),
            rnd.choice([0, 1]), repr(round(rnd.uniform(-0.2, 0.2), 3)))
    for i in range(150):
        snaps = {}
        for _ in range(rnd.randint(0, 8)):
            k = '%s%02d%02d%02d%s%08d' % (rnd.choice(['SPY', 'AAPL', 'SPXW', 'BAD!']), 26, 12, rnd.randint(1, 28), rnd.choice('CP'),
                                         rnd.randint(1, 999) * 1000)
            s = {}
            if rnd.random() < .9:
                s['latestQuote'] = {'bp': round(rnd.uniform(0, 10), 2), 'ap': round(rnd.uniform(0, 10), 2),
                                    'bs': rnd.randint(0, 200), 'as': rnd.choice([rnd.randint(0, 200), 3.5, 'x', True])}
            if rnd.random() < .8:
                s['latestTrade'] = {'p': rnd.choice([round(rnd.uniform(0, 10), 2), -1, 0, 1e-9]), 's': rnd.randint(1, 50)}
            if rnd.random() < .7:
                s['dailyBar'] = {'v': rnd.randint(0, 100000)}
            snaps[k] = s
        doc = {'snapshots': snaps}
        if rnd.random() < .3:
            doc['next_page_token'] = 'tok%d' % i
        if rnd.random() < .05:
            doc = [1, 2]
        add('opt', 1796000000 * 10 ** 9 + i, json.dumps(doc))
    for i in range(80):
        doc = {}
        if rnd.random() < .9:
            doc['latestQuote'] = {'bp': round(rnd.uniform(0, 600), 2), 'ap': round(rnd.uniform(0, 600), 2)}
        if rnd.random() < .7:
            doc['latestTrade'] = {'p': rnd.choice([round(rnd.uniform(0, 600), 4), 0, None])}
        add('stk', 1796000000 * 10 ** 9 + i, rnd.choice(['SPY', 'NVDA']), json.dumps(doc) if rnd.random() > .03 else 'nope')
    for _ in range(200):
        add('agg', rnd.randint(-1, 200), rnd.randint(-1, 200), rnd.randint(-1, 200))
    for s, p in [(100, 15), (0, 15), (100, 0), (-5, 10), (601.37, 15), (0.5, 100), (1e300, 15)]:
        add('sw', repr(float(s)), repr(float(p)))
    for _ in range(100):
        add('sw', repr(round(rnd.uniform(0.01, 3000), 4)), repr(round(rnd.uniform(0.1, 60), 3)))
    ois = [{'SPY261218C00600000': 1500, 'junk': 3, 'AAPL  261218P00190000': 22.7},
           [{'calls': [{'contractSymbol': 'SPY261218C00605000', 'openInterest': 700.0}],
             'puts': [{'contractSymbol': 'SPY261218P00595000', 'openInterest': 30}, {'contractSymbol': 'bad', 'openInterest': 1},
                      {'contractSymbol': 'SPY261218P00590000', 'openInterest': 'x'}]}, {'SPY261218C00610000': 9}],
           'not json {', {'SPY261218C00600000': True}, 5]
    for d in ois:
        add('oi', d if isinstance(d, str) else json.dumps(d))
    return cases


def answer(f):
    cmd = f[1]
    if cmd == 'mt':
        return money_text(int(f[2]))
    if cmd == 'pm':
        p = parse_money(f[2] if len(f) > 2 else '')
        return 'none' if p is None else str(p)
    if cmd == 'csv':
        r, why = parse_csv_record(f[2] if len(f) > 2 else '')
        return rec(r) if r is not None else 'err ' + why
    if cmd == 'rng':
        a, b, n = SplitMix64(int(f[2])), SplitMix64(int(f[2])), int(f[3])
        out = ''.join('%d,' % a.next() for _ in range(n))
        for _ in range(n):
            out += '%s,%s,' % (g(b.uniform()), g(b.normal()))
        return out
    if cmd == 'syn':
        c = SyntheticConfig(seed=int(f[2]), spot=float(f[3]), vol=float(f[4]), days=int(f[5]), steps_per_day=int(f[6]),
                            strikes=[float(k) for k in f[7].split(',')], expiries=[parse_date(e) for e in f[8].split(',')],
                            start=parse_date(f[9]), skew_flow=f[10] == '1', drift=float(f[11]))
        s, out = SyntheticSource(c), ''
        while True:
            r = s.next()
            if r is None:
                return out
            out += rec(r) + ';'
    if cmd == 'opt':
        rows, tok, err = parse_option_snapshots(f[3], int(f[2]))
        if rows is None:
            return 'err ' + err
        return 'tok %s;' % tok + ''.join(rec(r) + ';' for r in rows)
    if cmd == 'stk':
        r, err = parse_stock_snapshot(f[4], f[3], int(f[2]))
        return rec(r) if r is not None else 'err ' + err
    if cmd == 'agg':
        return aggressor_side(int(f[2]), int(f[3]), int(f[4])) or '-'
    if cmd == 'sw':
        lo, hi = strike_window(float(f[2]), float(f[3]))
        return '%s,%s' % (g(lo), g(hi))
    if cmd == 'oi':
        m = {}
        err = parse_open_interest(f[2], m)
        return ('err ' + err if err else '') + ''.join('%s=%d;' % (k, m[k]) for k in sorted(m))
    return 'unknown'


def main(argv):
    if len(argv) >= 2 and argv[0] == 'cases':
        with open(argv[1], 'w') as fh:
            for c in make_cases():
                fh.write('\t'.join(c) + '\n')
        return 0
    if len(argv) >= 3 and argv[0] == 'check':
        cases = [l.rstrip('\n').split('\t') for l in open(argv[1]) if l.strip('\n')]
        cpp = dict(l.rstrip('\n').split('\t', 1) for l in open(argv[2]) if '\t' in l)
        bad = 0
        for f in cases:
            py = answer(f)
            if cpp.get(f[0]) != py:
                bad += 1
                if bad <= 5:
                    print('MISMATCH %s %s:\n  cpp    %s\n  python %s' % (f[0], f[1], (cpp.get(f[0]) or '')[:400], py[:400]))
        print('marketdata parity: %d cases, %d byte-equal, %d mismatched' % (len(cases), len(cases) - bad, bad))
        return 1 if bad else 0
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
