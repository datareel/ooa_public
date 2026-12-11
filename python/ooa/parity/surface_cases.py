#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The expiry cutoff and vol surface parity gate, Python side (the rest of port step 2).

    surface_cases.py cases FILE          write the cases
    surface_cases.py check CASES CPP_OUT compare ooa_prod's answers (cpp/parity/ooa_surface_parity) with ooa.pricing's

Times and texts must be equal; numbers byte-equal (%.17g) or within REL_TOL (the implied vols come out of Brent
iterations, as in the pricing gate). Exit 0 pass, 1 fail.
"""
import math
import os
import random
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core import Date, QuoteUpdate, default_contract, eastern_to_utc, parse_occ  # noqa: E402
from ooa.pricing import DividendEntry, DividendSchedule, build_surface, expiry_cutoff, years_to_expiry  # noqa: E402

REL_TOL = 1e-10
ABS_TOL = 1e-13


def g(x):
    return '%.17g' % x


def make_cases(seed=20261204):
    rnd = random.Random(seed)
    cases = []

    def add(*f):
        cases.append(['c%05d' % (len(cases) + 1)] + [str(x) for x in f])

    roots = ['SPY', 'AAPL', 'SPX', 'SPXW', 'NDX', 'NDXP', 'RUT', 'VIX', 'XSP', 'OEX', 'QQQ']
    for _ in range(300):
        y, m, d = rnd.randint(2008, 2040), rnd.randint(1, 12), rnd.randint(1, 28)
        occ = '%s%02d%02d%02d%s%08d' % (rnd.choice(roots), y - 2000, m, d, rnd.choice('CP'), rnd.randint(1, 9999) * 1000)
        add('cut', occ)
        now = eastern_to_utc(Date(y, m, d), 9, 30) - rnd.randint(-5 * 86400, 200 * 86400) * 10 ** 9
        add('yte', now, occ)
    for _ in range(150):
        now = 1796000000 * 10 ** 9 + rnd.randint(0, 10 ** 15)
        until = now + rnd.randint(-10 ** 14, 10 ** 16)
        days = rnd.sample(range(-50, 400), rnd.randint(0, 6))
        ents = ['%d:%s' % (now + dd * 86400 * 10 ** 9, repr(round(rnd.uniform(-0.1, 2.0), 2))) for dd in days]
        add('div', now, until, *ents)
    # surfaces: a synthetic BSM chain with a skew, quoted to the cent, some one-sided or crossed
    for n in range(120):
        spot = round(rnd.uniform(20, 600), 2)
        r, q = round(rnd.uniform(0, 0.06), 4), round(rnd.uniform(0, 0.03), 4)
        now = eastern_to_utc(Date(2026, 12, rnd.randint(1, 10)), rnd.randint(9, 15), rnd.randint(0, 59))
        root = rnd.choice(['SPY', 'AAPL', 'QQQ', 'SPXW'])
        under = 'SPX' if root == 'SPXW' else root
        exps = sorted(rnd.sample([Date(2026, 12, 18), Date(2027, 1, 15), Date(2027, 2, 19), Date(2027, 3, 19),
                                  Date(2027, 6, 18)], rnd.randint(1, 4)), key=lambda e: (e.year, e.month, e.day))
        quotes = []
        from ooa.pricing import BsmInputs, bsm_price
        for ei, e in enumerate(exps):
            t = (eastern_to_utc(e, 16, 0) - now) / (365.0 * 86400e9)
            inverted = n % 8 == 0 and ei > 0   # later expiries much cheaper: calendar arbitrage for calendar_check()
            for i in range(-6, 7):
                strike = round(spot * (1 + 0.05 * i))
                if strike <= 0:
                    continue
                for right in 'CP':
                    vol = 0.25 + 0.15 * max(0.0, -math.log(strike / spot)) + rnd.uniform(-0.01, 0.01)
                    if inverted:
                        vol *= 0.3 / ei
                    px = bsm_price(BsmInputs(spot, strike, t, r, q, vol, right))
                    bid = max(0, int(round((px - 0.05) * 100)) * 100)
                    ask = int(round((px + 0.05) * 100)) * 100
                    if rnd.random() < 0.05:
                        bid = 0
                    quotes.append('%s%02d%02d%02d%s%08d,%d,%d' % (root, e.year - 2000, e.month, e.day, right,
                                                                 strike * 1000, bid, ask))
        rnd.shuffle(quotes)
        queries = ['%s,%s' % (repr(round(spot * rnd.uniform(0.6, 1.4), 2)), repr(round(rnd.uniform(-0.01, 0.7), 4)))
                   for _ in range(8)]
        add('surf', under, repr(spot), now, repr(r), repr(q), ';'.join(quotes), ';'.join(queries))
    return cases


def answer(f):
    cmd = f[1]
    if cmd == 'cut':
        return str(expiry_cutoff(default_contract(parse_occ(f[2])[0])))
    if cmd == 'yte':
        return g(years_to_expiry(int(f[2]), default_contract(parse_occ(f[3])[0])))
    if cmd == 'div':
        ds = DividendSchedule([DividendEntry(int(e.split(':')[0]), float(e.split(':')[1])) for e in f[4:]])
        return ','.join('%s:%s' % (g(d.t), g(d.amount)) for d in ds.times(int(f[2]), int(f[3])))
    if cmd == 'surf':
        qs = []
        for q in f[7].split(';'):
            if not q:
                continue
            occ, bid, ask = q.split(',')
            qs.append(QuoteUpdate(contract=parse_occ(occ)[0], bid=int(bid), ask=int(ask)))
        s = build_surface(f[2], qs, float(f[3]), int(f[4]), float(f[5]), float(f[6]))
        out = ''
        for sm in s.smiles:
            out += 'S%d-%d-%d/%s/%s' % (sm.expiry.year, sm.expiry.month, sm.expiry.day, g(sm.t), g(sm.forward))
            for p in sm.points:
                out += '|%s/%s/%s/%s' % (g(p.strike), g(p.k), g(p.iv), p.right)
            out += ';'
        for q in f[8].split(';'):
            if q:
                k, t = q.split(',')
                out += 'Q%s;' % g(s.iv(float(k), float(t)))
        return out + 'C' + s.calendar_check()
    return 'unknown'


NUM = re.compile(r'-?(?:\d+\.?\d*(?:e[-+]?\d+)?|inf|nan)')


def close(a, b):
    """Equal texts, or the same text with every number within REL_TOL; returns (ok, byte_equal)."""
    if a == b:
        return True, True
    if a is None or NUM.sub('#', a) != NUM.sub('#', b):
        return False, False
    for x, y in zip(NUM.findall(a), NUM.findall(b)):
        fx, fy = float(x), float(y)
        if fx == fy or (math.isnan(fx) and math.isnan(fy)):
            continue
        if abs(fx - fy) > max(REL_TOL * max(abs(fx), abs(fy)), ABS_TOL):
            return False, False
    return True, False


def main(argv):
    if len(argv) >= 2 and argv[0] == 'cases':
        with open(argv[1], 'w') as fh:
            for c in make_cases():
                fh.write('\t'.join(c) + '\n')
        return 0
    if len(argv) >= 3 and argv[0] == 'check':
        cases = [l.rstrip('\n').split('\t') for l in open(argv[1]) if l.strip('\n')]
        cpp = dict(l.rstrip('\n').split('\t', 1) for l in open(argv[2]) if '\t' in l)
        bad = exact = 0
        for f in cases:
            ok, same = close(cpp.get(f[0]), answer(f))
            exact += same
            if not ok:
                bad += 1
                if bad <= 5:
                    print('MISMATCH %s %s:\n  cpp    %s\n  python %s' % (f[0], f[1], (cpp.get(f[0]) or '')[:300], answer(f)[:300]))
        print('surface parity: %d cases, %d byte-equal, %d within %g, %d mismatched' % (len(cases), exact, len(cases) - exact - bad,
                                                                                      REL_TOL, bad))
        return 1 if bad else 0
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
