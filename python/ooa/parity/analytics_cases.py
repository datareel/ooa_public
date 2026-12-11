#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The analytics parity gate (port step 5a), Python side: model_value, attribute and what_if
(ooa.portfolio.analytics) against ooa_prod's C++ (cpp/parity/ooa_analytics_parity.cpp).

    analytics_cases.py cases FILE            write the cases (seeded random)
    analytics_cases.py check CASES CPP_OUT   compare

Numbers must be byte-equal (%.17g) or within REL_TOL of the case's scale (the largest number on its line, at least
1): the attribution's residual and the finite-difference vanna and volga are differences of near-equal values, so a
last-bit libm difference in erfc / exp shows up relative to the position's size, not to the small term itself.
Exit 0 pass, 1 fail.
"""
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.portfolio.analytics import MarketState, ModelPosition, attribute, model_value, what_if  # noqa: E402

REL_TOL = 1e-10
N_MV, N_AT, N_WI = 1500, 1500, 400


def rpos(rnd):
    stock = rnd.random() < .12
    spot = rnd.choice([20, 50, 100, 250, 480, 4800])
    return ['1' if stock else '0', rnd.choice('CP'), '%.17g' % round(spot * rnd.uniform(.7, 1.3), rnd.choice([0, 1, 2])),
            str(rnd.choice([-10, -3, -1, 1, 2, 5, 100, -200]) if not stock else rnd.choice([-300, 100, 500])),
            rnd.choice(['100', '100', '10', '1'])], spot


def rmkt(rnd, spot):
    return ['%.17g' % (spot * rnd.uniform(.85, 1.15)), '%.17g' % rnd.choice([rnd.uniform(.05, 1.2), 0.0, 1e-4]),
            '%.17g' % rnd.choice([rnd.uniform(0, 2), 1 / 365, 0.0, -0.01, rnd.uniform(0, .05)]),
            '%.17g' % rnd.choice([0.0, 0.04, rnd.uniform(-.01, .08)]), '%.17g' % rnd.choice([0.0, 0.013, rnd.uniform(0, .05)])]


def step(rnd, m):
    s, v, t, r, q = (float(x) for x in m)
    return ['%.17g' % (s * rnd.uniform(.9, 1.1)), '%.17g' % max(v + rnd.uniform(-.1, .1), 0.0),
            '%.17g' % (t - rnd.choice([0, 1 / 365, 7 / 365, rnd.uniform(0, .5)])),
            '%.17g' % (r + rnd.choice([0, .0025, -.005])), '%.17g' % q]


def cases(path):
    rnd = random.Random(20261204)
    rows = []
    for i in range(N_MV):
        p, spot = rpos(rnd)
        rows.append(' '.join(['mv', 'mv%d' % i] + p + rmkt(rnd, spot)))
    for i in range(N_AT):
        p, spot = rpos(rnd)
        m0 = rmkt(rnd, spot)
        rows.append(' '.join(['at', 'at%d' % i] + p + m0 + step(rnd, m0)))
    for i in range(N_WI):
        n = rnd.randint(0, 6)
        w = ['wi', 'wi%d' % i, str(n)]
        for _ in range(n):
            p, spot = rpos(rnd)
            w += p + rmkt(rnd, spot)
        sp = rnd.choice([[-10, -5, 0, 5, 10], [0], [-20, 3.5], []])
        vp = rnd.choice([[-5, 0, 5], [0], [-50, 2.5, 30]])
        w += [str(len(sp))] + ['%g' % x for x in sp] + [str(len(vp))] + ['%g' % x for x in vp]
        w.append('%g' % rnd.choice([0, 1, 7, 30, 400]))
        rows.append(' '.join(w))
    with open(path, 'w') as f:
        f.write('\n'.join(rows) + '\n')


def _pos(w):
    return ModelPosition('', w[0] == '1', 'P' if w[1] == 'P' else 'C', float(w[2]), float(w[3]), float(w[4]))


def _mkt(w):
    return MarketState(*(float(x) for x in w[:5]))


def answer(line):
    w = line.split()
    kind, cid, w = w[0], w[1], w[2:]
    if kind == 'mv':
        return cid, [model_value(_pos(w[0:5]), _mkt(w[5:10]))]
    if kind == 'at':
        a = attribute(_pos(w[0:5]), _mkt(w[5:10]), _mkt(w[10:15]))
        return cid, [a.total, a.delta, a.gamma, a.vega, a.theta, a.rho, a.vanna, a.volga, a.residual]
    n, at = int(w[0]), 1
    book, now = [], []
    for _ in range(n):
        book.append(_pos(w[at:at + 5]))
        now.append(_mkt(w[at + 5:at + 10]))
        at += 10
    ns = int(w[at]); sp = [float(x) for x in w[at + 1:at + 1 + ns]]; at += 1 + ns
    nv = int(w[at]); vp = [float(x) for x in w[at + 1:at + 1 + nv]]; at += 1 + nv
    out = []
    for r in what_if(book, now, sp, vp, float(w[at])):
        out += [r.pnl] + r.by_position
    return cid, out


def check(cases_file, cpp_file):
    lines = [l.rstrip('\n') for l in open(cases_file) if l.strip()]
    cpp = {}
    for l in open(cpp_file):
        w = l.split()
        if w:
            cpp[w[0]] = w[1:]
    nums = same = failed = 0
    worst, worst_id = 0.0, ''
    for line in lines:
        cid, py = answer(line)
        cw = cpp.get(cid)
        if cw is None or len(cw) != len(py):
            failed += 1
            print('FAIL %s: cpp %s python %d numbers' % (cid, cw, len(py)))
            continue
        cv = [float(x) for x in cw]
        scale = max([1.0] + [abs(x) for x in cv if x == x])
        for t, c, p in zip(cw, cv, py):
            nums += 1
            if t == '%.17g' % p:
                same += 1
                continue
            d = abs(c - p) / scale
            if d > worst:
                worst, worst_id = d, cid
            if not (c == p or d <= REL_TOL or (c != c and p != p)):
                failed += 1
                if failed <= 5:
                    print('FAIL %s: cpp %s python %.17g' % (cid, t, p))
    print('analytics parity: %d cases, %d numbers, %d byte-equal, worst difference %.3g of the case scale (%s), %d failed'
          % (len(lines), nums, same, worst, worst_id or '-', failed))
    return 1 if failed else 0


def main(argv):
    if len(argv) == 2 and argv[0] == 'cases':
        cases(argv[1])
        return 0
    if len(argv) == 3 and argv[0] == 'check':
        return check(argv[1], argv[2])
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
