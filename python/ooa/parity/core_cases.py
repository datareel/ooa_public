#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The ooa.core parity gate, Python side.

    core_cases.py cases FILE          write the cases (fixed edge cases plus seeded random ones)
    core_cases.py check CASES CPP_OUT compare ooa_prod's answers (cpp/parity/ooa_core_parity) with ooa.core's

Every answer is text or an integer, so the rule is byte-equal (docs/DEVELOPMENT_MODEL.md). Exit 0 pass, 1 fail.
"""
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core import (Date, SimClock, EventQueue, Timer, add_days, civil_from_days, date_text,  # noqa: E402
                      days_from_civil, default_contract, eastern_dst, eastern_iso, eastern_to_utc, parse_date,
                      parse_occ, parse_time, utc_to_eastern_date, weekday)
from ooa.core.calendar import early_close_day, market_close_minute  # noqa: E402


def make_cases(seed=20261203):
    rnd = random.Random(seed)
    cases = []

    def add(*f):
        cases.append(['c%05d' % (len(cases) + 1)] + [str(x) for x in f])

    occs = ['AAPL  250117C00190000', 'AAPL250117C00190000', 'SPXW261218P05900000', 'SPY261204C00600500', 'X261218P00000000',
            'ABCDEF261218C99999999', 'AAPL1 270115C00150000', 'BRK.B 261218C00400000', ' AAPL 250117C00190000',
            'AA PL250117C00190000', 'AAPL  250230C00190000', 'AAPL  250117X00190000', 'AAPL  25O117C00190000',
            'AAPL  250117C0019000A', 'aapl  250117C00190000', '250117C00190000', 'ABCDEFG250117C00190000', '',
            'AAPL   250117C00190000', 'VIX   261216C00020000', 'NDXP  261218P21000000', 'OEX   261218C02700000',
            'SPX   261218P05900000', 'XSP   261218C00590000', 'RUTW  261218C02300000', 'AAPL  240229C00100000',
            'AAPL  250229C00100000', 'Q     991231P99999999', 'QQQ   000101C00000001']
    for s in occs:
        add('occ', s)
    roots = ['AAPL', 'SPY', 'QQQ', 'SPX', 'SPXW', 'NDX', 'NDXP', 'RUT', 'RUTW', 'VIX', 'VIXW', 'DJX', 'OEX', 'XEO', 'XSP',
             'AAPL1', 'GOOG2', 'A1', 'Z9', 'TSLA']
    for _ in range(400):
        r = rnd.choice(roots)
        y, m, d = rnd.randint(0, 99), rnd.randint(1, 12), rnd.randint(1, 28)
        s = '%s%02d%02d%02d%s%08d' % (r if rnd.random() < .5 else r.ljust(6), y, m, d, rnd.choice('CP'), rnd.randint(0, 99999999))
        add('occ', s)
        add('dc', s.replace(' ', ''))
    for _ in range(200):
        a = '%s%02d%02d%02d%s%08d' % (rnd.choice(roots), rnd.randint(20, 30), rnd.randint(1, 12), rnd.randint(1, 28),
                                      rnd.choice('CP'), rnd.randint(0, 999999))
        b = '%s%02d%02d%02d%s%08d' % (rnd.choice(roots), rnd.randint(20, 30), rnd.randint(1, 12), rnd.randint(1, 28),
                                      rnd.choice('CP'), rnd.randint(0, 999999))
        add('lt', a, b)
    for y, m, d in [(1970, 1, 1), (1969, 12, 31), (2000, 2, 29), (1900, 3, 1), (2400, 2, 29), (1, 1, 1), (-1, 3, 1),
                    (2026, 12, 3), (2099, 12, 31), (1600, 1, 1)]:
        add('dfc', y, m, d)
        add('wd', y, m, d)
    for _ in range(500):
        add('dfc', rnd.randint(-500, 3000), rnd.randint(1, 12), rnd.randint(1, 28))
        add('cfd', rnd.randint(-1000000, 1000000))
        add('add', rnd.randint(1990, 2100), rnd.randint(1, 12), rnd.randint(1, 28), rnd.randint(-5000, 5000))
        add('wd', rnd.randint(1900, 2200), rnd.randint(1, 12), rnd.randint(1, 28))
    # DST edges 2007-2040: the transition days and every hour around them
    for y in range(2007, 2041):
        for (m, lo, hi) in ((3, 7, 15), (11, 1, 8)):
            for d in range(lo, hi):
                for h in (0, 1, 2, 3, 23):
                    add('dst', y, m, d, h)
                    add('e2u', y, m, d, h, rnd.randint(0, 59), rnd.randint(0, 59))
    base = 1167609600 * 10 ** 9   # 2007-01-01
    for _ in range(1500):
        t = base + rnd.randint(0, 34 * 365 * 86400) * 10 ** 9 + rnd.randint(0, 10 ** 9 - 1)
        add('u2e', t)
    for t in (0, -1, -10 ** 9, -10 ** 9 - 1, 1, 10 ** 9 - 1, 1796653800 * 10 ** 9):
        add('u2e', t)
    for s in ['2026-12-14T09:30:00', '2026-12-14T09:30', '2026-12-14 16:00:00', '2026-12-14T09:30:00Z', '2026-12-14',
              '2026-03-08T02:30:00', '2026-11-01T01:30:00', '1796653800000000000', '-5', '0', '2026121400',
              '2026-12-14T24:00', '2026-12-14T09:60', '2026-12-14T09:30:61', '2026-02-30', '2026-12-14X09:30',
              '2026-12-14T09:30:0', '2026-12-14T9:30', '', '2026-1-14', 'abc', '2026-12-14T09:30:00ZZ', '1234567890']:
        add('pt', s)
        add('pd', s)
    for _ in range(300):
        add('pt', '%04d-%02d-%02dT%02d:%02d:%02d' % (rnd.randint(2007, 2040), rnd.randint(1, 12), rnd.randint(1, 28),
                                                     rnd.randint(0, 23), rnd.randint(0, 59), rnd.randint(0, 59)))
    for y in range(2025, 2030):   # early closes
        for m, lo, hi in ((7, 1, 7), (11, 20, 31), (12, 20, 32)):
            for d in range(lo, min(hi, 31 if m == 11 else 32)):
                add('ec', y, m, d)
    for _ in range(200):
        ops, n = [], 0
        for _ in range(rnd.randint(1, 30)):
            r = rnd.random()
            if r < .55:
                ops.append('p %d' % rnd.randint(0, 20))
                n += 1
            elif r < .65:
                ops.append('f %d' % rnd.randint(0, 20))
            else:
                ops.append('o')
        ops += ['o'] * n
        add('eq', *ops)
    for _ in range(100):
        add('clk', rnd.randint(0, 100), *[rnd.randint(0, 200) for _ in range(rnd.randint(1, 10))])
    return cases


def answer(f):
    cmd = f[1]
    I = lambda i: int(f[i])  # noqa: E731
    if cmd == 'occ':
        r, why = parse_occ(f[2] if len(f) > 2 else '')
        if r is None:
            return 'err ' + why
        return 'ok %s|%s|%s|%s|%s|%d' % (r.to_compact(), r.to_occ21(), r.root, date_text(r.expiry), r.right.value, r.strike_milli)
    if cmd == 'dfc':
        return str(days_from_civil(Date(I(2), I(3), I(4))))
    if cmd == 'cfd':
        return date_text(civil_from_days(I(2)))
    if cmd == 'wd':
        return str(weekday(Date(I(2), I(3), I(4))))
    if cmd == 'add':
        return date_text(add_days(Date(I(2), I(3), I(4)), I(5)))
    if cmd == 'ec':
        d = Date(I(2), I(3), I(4))
        return '%d %d' % (early_close_day(d), market_close_minute(d))
    if cmd == 'dst':
        return '1' if eastern_dst(Date(I(2), I(3), I(4)), I(5)) else '0'
    if cmd == 'e2u':
        return str(eastern_to_utc(Date(I(2), I(3), I(4)), I(5), I(6), I(7)))
    if cmd == 'u2e':
        d, sod = utc_to_eastern_date(I(2))
        return '%s %d %s' % (date_text(d), sod, eastern_iso(I(2)))
    if cmd == 'pt':
        t = parse_time(f[2] if len(f) > 2 else '')
        return 'none' if t is None else str(t)
    if cmd == 'pd':
        d = parse_date(f[2] if len(f) > 2 else '')
        return 'none' if d is None else date_text(d)
    if cmd == 'dc':
        r, _ = parse_occ(f[2])
        if r is None:
            return 'bad'
        c = default_contract(r)
        return '%s %d %s %s %s' % (c.underlying, c.multiplier, c.exercise.value, c.settlement.value, c.settle_time.value)
    if cmd == 'lt':
        a, _ = parse_occ(f[2])
        b, _ = parse_occ(f[3])
        return '%d%d' % (1 if a < b else 0, 1 if b < a else 0)
    if cmd == 'eq':
        q, out = EventQueue(), []
        for op in f[2:]:
            if op[0] == 'p':
                q.push(int(op[2:]), Timer())
            elif op[0] == 'f':
                q.set_floor(int(op[2:]))
            elif op[0] == 'o' and not q.empty():
                e = q.pop()
                out.append('%d:%d' % (e.ts, e.seq))
        return ','.join(out)
    if cmd == 'clk':
        c = SimClock.replay(I(2))
        return ','.join(str(c.advance_to(int(x))) for x in f[3:])
    return 'unknown'


def main(argv):
    if len(argv) >= 2 and argv[0] == 'cases':
        with open(argv[1], 'w') as fh:
            for c in make_cases():
                fh.write('\t'.join(c) + '\n')
        return 0
    if len(argv) >= 3 and argv[0] == 'check':
        cases = [l.rstrip('\n').split('\t') for l in open(argv[1]) if l.strip('\n')]
        cpp = {}
        for l in open(argv[2]):
            k, _, v = l.rstrip('\n').partition('\t')
            cpp[k] = v
        bad = 0
        for f in cases:
            py = answer(f)
            if cpp.get(f[0]) != py:
                bad += 1
                if bad <= 10:
                    print('MISMATCH %s %s: cpp %r python %r' % (f[0], f[1], cpp.get(f[0]), py))
        print('core parity: %d cases, %d byte-equal, %d mismatched' % (len(cases), len(cases) - bad, bad))
        return 1 if bad else 0
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
