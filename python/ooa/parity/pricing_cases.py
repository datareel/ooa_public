#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The pricing parity gate, Python side.

    pricing_cases.py cases FILE          write the cases (a fixed grid plus seeded random ones)
    pricing_cases.py check CASES CPP_OUT compare ooa_prod's answers (cpp/bin/ooa_pricing_parity) with the Python's

The rule (docs/DEVELOPMENT_MODEL.md): statuses, iteration counts and the Brent flag must be equal; numbers must be
byte-equal (same %.17g) or within REL_TOL relative (ABS_TOL near zero), since glibc's libm and CPython's math can
round erfc / exp a last bit apart. The summary counts how many numbers were byte-equal. Exit 0 pass, 1 fail.
"""
import math
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.pricing import (BsmInputs, CashDividend, TreeInputs, american_implied_vol, binomial_greeks,  # noqa: E402
                         binomial_price, bsm_greeks, bsm_implied_vol, bsm_price)

REL_TOL = 1e-12
ABS_TOL = 1e-13
# The tree's Greeks and the IVs come out of many steps or iterations; a last-bit difference can grow a little
TREE_REL_TOL = 1e-10
IV_REL_TOL = 1e-10
GREEKS = ('price', 'delta', 'gamma', 'theta_per_year', 'theta_per_day', 'vega_per_point', 'rho_per_point')


def f(x):
    return repr(float(x))


def make_cases(seed=20261202):
    rnd = random.Random(seed)
    out = []
    n = 0

    def add(s):
        nonlocal n
        n += 1
        out.append(s.replace('{id}', 'c%05d' % n))

    for right in 'CP':
        for s in (50.0, 90.0, 100.0, 110.0, 200.0):
            for t in (0.0, 0.01, 0.25, 1.0, 3.0):
                for r in (0.0, 0.05):
                    for q in (0.0, 0.03):
                        for v in (0.0, 0.05, 0.3, 1.2):
                            add('bsm {id} %s %s 100 %s %s %s %s' % (right, f(s), f(t), f(r), f(q), f(v)))
    for _ in range(300):
        right = rnd.choice('CP')
        s, k = rnd.uniform(5, 500), 0
        k = s * math.exp(rnd.gauss(0, 0.25))
        add('bsm {id} %s %s %s %s %s %s %s' % (right, f(s), f(k), f(rnd.uniform(0.001, 3)), f(rnd.uniform(0, 0.08)),
                                               f(rnd.uniform(0, 0.05)), f(rnd.uniform(0.02, 2.5))))
    hull = [('P', 50, 50, 5 / 12, 0.10, 0, 0.40, 1, 5, 'crr', []),
            ('P', 50, 50, 5 / 12, 0.10, 0, 0.40, 1, 500, 'crr', []),
            ('P', 50, 50, 5 / 12, 0.10, 0, 0.40, 1, 201, 'lr', []),
            ('P', 52, 50, 5 / 12, 0.10, 0, 0.40, 1, 5, 'crr', [(3.5 / 12, 2.06)]),
            ('C', 100, 70, 0.25, 0.03, 0, 0.2, 1, 201, 'lr', [(0.1, 5.0)]),
            ('C', 100, 70, 0.25, 0.03, 0, 0.2, 0, 201, 'lr', [(0.1, 5.0)]),
            ('P', 60, 100, 1.0, 0.05, 0, 0.25, 1, 201, 'lr', []),
            ('C', 100, 100, 1.0, 0.05, 0.03, 0.001, 1, 101, 'lr', []),   # degenerate p: drift-centred fallback
            ('P', 100, 100, 0.0, 0.05, 0, 0.3, 1, 101, 'lr', [])]
    for _ in range(60):
        divs = [(rnd.uniform(0.01, 1.0), rnd.uniform(0.1, 2.0)) for _ in range(rnd.choice((0, 0, 1, 2)))]
        s = rnd.uniform(20, 300)
        hull.append((rnd.choice('CP'), s, s * math.exp(rnd.gauss(0, 0.2)), rnd.uniform(0.02, 1.5), rnd.uniform(0, 0.08),
                     rnd.choice((0.0, 0.02)), rnd.uniform(0.08, 1.2), rnd.choice((0, 1)), rnd.choice((25, 50, 101)),
                     rnd.choice(('crr', 'lr')), sorted(divs)))
    for right, s, k, t, r, q, v, am, steps, m, divs in hull:
        d = ' '.join('%s %s' % (f(a), f(b)) for a, b in divs)
        add(('tree {id} %s %s %s %s %s %s %s %d %d %s %d %s' % (right, f(s), f(k), f(t), f(r), f(q), f(v), am, steps,
                                                               m, len(divs), d)).rstrip())
    for right in 'CP':
        for k in (50.0, 70.0, 90.0, 100.0, 110.0, 130.0, 160.0):
            for t in (0.02, 0.1, 0.5, 1.0, 2.0):
                for v in (0.08, 0.2, 0.5, 1.0, 2.5):
                    p = bsm_price(BsmInputs(100, k, t, 0.04, 0.01, v, right))
                    add('ivb {id} %s 100.0 %s %s 0.04 0.01 0.0 %s' % (right, f(k), f(t), f(p)))
    for price in (15.0, 100.5, 21.0, float('nan')):
        add('ivb {id} C 100.0 80.0 0.5 0.05 0.0 0.3 %s' % f(price))
    for k in (80.0, 100.0, 120.0):
        for v in (0.15, 0.4, 0.9):
            i = TreeInputs(spot=100, strike=k, t=0.5, r=0.05, sigma=v, right='P', steps=101,
                           dividends=[CashDividend(0.2, 1.0)])
            add('iva {id} P 100.0 %s 0.5 0.05 0.0 1 101 lr %s 1 0.2 1.0' % (f(k), f(binomial_price(i))))
    add('iva {id} P 100.0 120.0 0.5 0.05 0.0 1 201 lr 19.0 0')
    return out


def python_answer(line):
    w = line.split()
    kind, cid, right = w[0], w[1], w[2]
    x = [float(a) for a in w[3:9]]
    if kind == 'bsm':
        g = bsm_greeks(BsmInputs(x[0], x[1], x[2], x[3], x[4], x[5], right))
        return kind, cid, [getattr(g, a) for a in GREEKS]

    def divs(at):
        n = int(w[at])
        return [CashDividend(float(w[at + 1 + 2 * j]), float(w[at + 2 + 2 * j])) for j in range(n)]

    if kind == 'tree':
        i = TreeInputs(x[0], x[1], x[2], x[3], x[4], x[5], right, w[9] != '0', int(w[10]), w[11], divs(12))
        g = binomial_greeks(i)
        return kind, cid, [getattr(g, a) for a in GREEKS]
    if kind == 'ivb':
        r = bsm_implied_vol(float(w[9]), BsmInputs(x[0], x[1], x[2], x[3], x[4], x[5], right))
        return kind, cid, [r.status, r.sigma, r.iterations, int(r.used_brent)]
    if kind == 'iva':
        i = TreeInputs(x[0], x[1], x[2], x[3], x[4], 0.0, right, w[8] != '0', int(w[9]), w[10], divs(12))
        r = american_implied_vol(float(w[11]), i)
        return kind, cid, [r.status, r.sigma, r.iterations, int(r.used_brent)]
    raise ValueError(kind)


def close(a, b, rel):
    if math.isnan(a) and math.isnan(b):
        return True
    return a == b or abs(a - b) <= max(rel * max(abs(a), abs(b)), ABS_TOL)


def check(cases_file, cpp_file):
    cases = [l.rstrip('\n') for l in open(cases_file) if l.strip() and not l.startswith('#')]
    cpp = {}
    for l in open(cpp_file):
        w = l.split()
        cpp[w[1]] = w
    bad = numbers = exact = 0
    worst = (0.0, '')
    for line in cases:
        kind, cid, py = python_answer(line)
        c = cpp.get(cid)
        if c is None:
            print('MISSING %s: no C++ answer' % cid)
            bad += 1
            continue
        if kind in ('bsm', 'tree'):
            rel = REL_TOL if kind == 'bsm' else TREE_REL_TOL
            for name, pv, cv in zip(GREEKS, py, [float(a) for a in c[2:]]):
                numbers += 1
                exact += repr(pv) == repr(cv)
                d = abs(pv - cv) / max(abs(cv), 1e-300) if pv != cv and not math.isnan(cv) else 0.0
                if d > worst[0]:
                    worst = (d, '%s %s' % (cid, name))
                if not close(pv, cv, rel):
                    print('FAIL %s %s: python %r c++ %r  (%s)' % (cid, name, pv, cv, line))
                    bad += 1
        else:
            numbers += 1
            cs, csig, cit, cb = c[2], float(c[3]), int(c[4]), int(c[5])
            exact += repr(py[1]) == repr(csig)
            if (py[0], py[2], py[3]) != (cs, cit, cb) or not close(py[1], csig, IV_REL_TOL):
                print('FAIL %s: python %s %r %d %d, c++ %s %r %d %d  (%s)' % (cid, py[0], py[1], py[2], py[3], cs,
                                                                           csig, cit, cb, line))
                bad += 1
    print('pricing parity: %d cases, %d numbers, %d byte-equal, worst relative difference %.3g (%s), %d failed'
          % (len(cases), numbers, exact, worst[0], worst[1] or '-', bad))
    return 1 if bad else 0


def main(argv):
    if len(argv) == 3 and argv[1] == 'cases':
        with open(argv[2], 'w') as h:
            h.write('# OOA pricing parity cases (python/ooa/parity/pricing_cases.py)\n')
            for l in make_cases():
                h.write(l + '\n')
        return 0
    if len(argv) == 4 and argv[1] == 'check':
        return check(argv[2], argv[3])
    print(__doc__.strip().splitlines()[2], file=sys.stderr)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv))
