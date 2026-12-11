#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The chain store parity gate, Python side (port step 3).

    store_cases.py cases FILE DIR           write the cases (each case's store goes in DIR/cpp/<id> and DIR/py/<id>)
    store_cases.py check CASES CPP_OUT      run each case on ooa.store (SQLite) and compare with ooa_prod's (DataReel)

The queries' answers (records as their CSV text plus underlying, times, counts) must be byte-equal. Exit 0 pass, 1 fail.
"""
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core import parse_occ  # noqa: E402
from ooa.marketdata import parse_csv_record  # noqa: E402
from ooa.store import ChainStore  # noqa: E402


def rec(r):
    return '%s/%s' % (r.csv(), r.underlying)


def make_cases(base, seed=20261204):
    rnd = random.Random(seed)
    cases = []
    roots = ['SPY', 'SPX', 'SPXW', 'AAPL', 'AAPL1', 'Q', 'QQQ']
    for n in range(120):
        t0 = 1796653800 * 10 ** 9
        syms = ['%s%02d%02d%02d%s%08d' % (rnd.choice(roots), 26, 12, rnd.choice([11, 18, 24]), rnd.choice('CP'),
                                          rnd.choice([590, 600, 605, 610]) * 1000) for _ in range(rnd.randint(1, 8))]
        rows, times = [], []
        for _ in range(rnd.randint(0, 60)):
            t = t0 + rnd.randint(0, 20) * 60 * 10 ** 9
            times.append(t)
            if rnd.random() < .25:
                rows.append('%d,U,%s,,,%.2f,,,,' % (t, rnd.choice(['SPY', 'AAPL', 'QQQ', 'LONGTICKERNAME01']), rnd.uniform(100, 700)))
            else:
                rows.append('%d,O,%s,%.2f,%.2f,%s,%s,%s,%s,%s' % (
                    t, rnd.choice(syms), rnd.uniform(0, 5), rnd.uniform(5, 10), rnd.choice(['', '%.2f' % rnd.uniform(0, 9)]),
                    rnd.choice(['', rnd.randint(0, 99)]), rnd.choice(['', rnd.randint(0, 99)]), rnd.choice(['', rnd.randint(0, 9999)]),
                    rnd.choice(['', rnd.randint(0, 9999)])))
        qs = []
        for _ in range(rnd.randint(1, 12)):
            at = t0 + rnd.randint(-2, 22) * 60 * 10 ** 9
            k = rnd.random()
            if k < .3:
                qs.append('q %s %d' % (rnd.choice(syms), at))
            elif k < .45:
                qs.append('u %s %d' % (rnd.choice(['SPY', 'AAPL', 'QQQ', 'NONE', 'LONGTICKERNAME01']), at))
            elif k < .65:
                qs.append('c %s %d' % (rnd.choice(roots + ['', 'TOOLONGX']), at))
            elif k < .8:
                a = t0 + rnd.randint(-2, 22) * 60 * 10 ** 9
                qs.append('r %d %d' % (min(a, at), max(a, at)))
            elif k < .87:
                qs.append('s')
            elif k < .93:
                qs.append('n')
            elif k < .97:
                qs.append('reopen')
            else:
                qs.append('p %d,U,SPY,,,123.45,,,,' % at)
        cases.append(['s%05d' % n, ';'.join(rows), ';'.join(qs)])
    return cases


def answer(d, rows, queries):
    st = ChainStore()
    err = st.open(d, True)
    if err:
        return 'err ' + err
    for row in rows.split(';'):
        if row:
            r, _ = parse_csv_record(row)
            if r is not None:
                st.put(r)
    out = ''
    for q in queries.split(';'):
        a = q.split(' ')
        if a[0] == 'q':
            r = st.quote_at(parse_occ(a[1])[0], int(a[2]))
            out += (rec(r) if r else 'none') + '|'
        elif a[0] == 'u':
            r = st.underlying_at(a[1], int(a[2]))
            out += (rec(r) if r else 'none') + '|'
        elif a[0] == 'c':
            out += ''.join(rec(r) + ',' for r in st.chain_at(a[1], int(a[2]))) + '|'
        elif a[0] == 'r':
            out += ''.join(rec(r) + ',' for r in st.range(int(a[1]), int(a[2]))) + '|'
        elif a[0] == 's':
            sp = st.time_span()
            out += ('%d:%d|' % sp) if sp else 'empty|'
        elif a[0] == 'n':
            out += '%d|' % st.count()
        elif a[0] == 'reopen':
            st.close()
            st.open(d, False)
            out += 'reopened|'
        elif a[0] == 'p':
            r, _ = parse_csv_record(q[2:])
            if r is not None:
                st.put(r)
            out += 'put|'
    st.close()
    return out


def main(argv):
    if len(argv) >= 3 and argv[0] == 'cases':
        with open(argv[1], 'w') as fh:
            for c in make_cases(argv[2]):
                fh.write('\t'.join([c[0], os.path.join(argv[2], 'cpp', c[0])] + c[1:]) + '\n')
        return 0
    if len(argv) >= 4 and argv[0] == 'check':
        cpp = dict(l.rstrip('\n').split('\t', 1) for l in open(argv[2]) if '\t' in l)
        bad = n = 0
        for l in open(argv[1]):
            f = l.rstrip('\n').split('\t')
            if len(f) < 4:
                continue
            n += 1
            py = answer(os.path.join(argv[3], 'py', f[0]), f[2], f[3])
            if cpp.get(f[0]) != py:
                bad += 1
                if bad <= 5:
                    print('MISMATCH %s:\n  cpp    %s\n  python %s' % (f[0], (cpp.get(f[0]) or '')[:400], py[:400]))
        print('store parity: %d cases, %d byte-equal, %d mismatched' % (n, n - bad, bad))
        return 1 if bad else 0
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
