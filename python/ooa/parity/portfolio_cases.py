#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The ledger and margin parity gate, Python side (port step 4a).

    portfolio_cases.py cases FILE          write the cases
    portfolio_cases.py check CASES CPP_OUT compare ooa_prod's answers (cpp/parity/ooa_portfolio_parity) with ooa.portfolio's

All integers and text: byte-equal. Exit 0 pass, 1 fail.
"""
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core import parse_occ  # noqa: E402
from ooa.portfolio import Ledger, MarginInputs, MarginPosition, compute_margin  # noqa: E402


def make_cases(seed=20261204):
    rnd = random.Random(seed)
    cases = []

    def add(*f):
        cases.append(['c%05d' % (len(cases) + 1)] + [str(x) for x in f])

    insts = ['O:SPY261218C00600000', 'O:SPY261218P00590000', 'S:SPY', 'O:SPX261218C05900000', 'S:AAPL']
    for _ in range(400):
        ops = ['d %d' % rnd.randint(1, 10 ** 10)]
        for _ in range(rnd.randint(1, 40)):
            k = rnd.random()
            if k < .08:
                ops.append('d %d' % rnd.randint(1, 10 ** 9))
            elif k < .15:
                ops.append('f %d' % rnd.randint(0, 100000))
            else:
                inst = rnd.choice(insts)
                ops.append('t %s %d %d %d %d' % (inst, 1 if inst.startswith('S:') else 100, rnd.choice([-1, 1]) * rnd.randint(0, 12),
                                               rnd.randint(0, 600000), rnd.randint(0, 20000)))
        add('led', ';'.join(ops))
    roots = ['SPY', 'SPX', 'SPXW', 'AAPL', 'AAPL1', 'NDXP']
    for _ in range(600):
        pos = []
        for _ in range(rnd.randint(0, 10)):
            r = rnd.choice(roots)
            occ = '%s%02d%02d%02d%s%08d' % (r, 26, rnd.choice([12, 1]), rnd.choice([18, 19]), rnd.choice('CP'),
                                           rnd.choice([90, 95, 100, 105, 110]) * (10 if r in ('SPX', 'SPXW', 'NDXP') else 1) * 1000)
            pos.append('%s,%d,%d,%d' % (occ, rnd.choice([-1, 1]) * rnd.randint(0, 4), rnd.choice([100, 100, 10]), rnd.randint(0, 200000)))
        shares = ','.join('%s=%d' % (t, rnd.randint(-500, 800)) for t in rnd.sample(['SPY', 'AAPL', 'SPX', 'QQQ'], rnd.randint(0, 3)))
        spots = ','.join('%s=%d' % (t, rnd.randint(500000, 12000000)) for t in rnd.sample(['SPY', 'AAPL', 'SPX', 'NDX', 'QQQ'], rnd.randint(0, 5)))
        add('mar', ';'.join(pos), shares, spots)
    return cases


def answer(f):
    if f[1] == 'led':
        l, ts, out = Ledger(), 0, ''
        for op in f[2].split(';'):
            a = op.split(' ')
            ts += 1
            if a[0] == 'd':
                l.deposit(ts, int(a[1]))
            elif a[0] == 'f':
                l.fee(ts, int(a[1]), 'fee')
            elif a[0] == 't':
                r = l.trade(ts, a[1], int(a[2]), int(a[3]), int(a[4]), int(a[5]), 'trade')
                out += '%d,%d,%d,%d;' % (r.cash, r.realized, r.closed, r.opened)
        out += '|'
        for acct in ('cash', 'capital', 'realized', 'fees'):
            out += '%s=%d;' % (acct, l.balance(acct))
        for inst in l.open_instruments():
            out += '%s:%d:%d:%d[' % (inst, l.position(inst), l.basis(inst), l.multiplier(inst))
            out += ''.join('%d@%d@%d,' % (x.qty, x.unit, x.opened) for x in l.lots(inst)) + '];'
        return out + '|%d|%s' % (len(l.transactions()), l.check())
    if f[1] == 'mar':
        inp = MarginInputs()
        for p in f[2].split(';'):
            if p:
                a = p.split(',')
                inp.options.append(MarginPosition(parse_occ(a[0])[0], int(a[1]), int(a[2]), int(a[3])))
        for s in f[3].split(','):
            if s:
                t, q = s.split('=')
                inp.shares[t] = int(q)
        for s in f[4].split(','):
            if s:
                t, q = s.split('=')
                inp.spots[t] = int(q)
        r = compute_margin(inp)
        out = '%d,%d,%d,%d,%d|' % (r.option_requirement, r.stock_initial, r.stock_maintenance, r.initial(), r.maintenance())
        return out + ''.join('%s/%s/%s/%d/%d;' % (m.underlying, m.kind, m.detail, m.initial, m.maintenance) for m in r.lines)
    return 'unknown'


def main(argv):
    if len(argv) >= 2 and argv[0] == 'cases':
        with open(argv[1], 'w') as fh:
            for c in make_cases():
                fh.write('\t'.join(c) + '\n')
        return 0
    if len(argv) >= 3 and argv[0] == 'check':
        cases = [l.rstrip('\n').split('\t') for l in open(argv[1]) if l.strip('\n')]
        cpp = dict(l.rstrip('\n').split('\t', 1) if '\t' in l.rstrip('\n') else (l.rstrip('\n'), '') for l in open(argv[2]))
        bad = 0
        for f in cases:
            py = answer(f)
            if cpp.get(f[0]) != py:
                bad += 1
                if bad <= 5:
                    print('MISMATCH %s %s:\n  cpp    %s\n  python %s' % (f[0], f[1], (cpp.get(f[0]) or '')[:400], py[:400]))
        print('portfolio parity: %d cases, %d byte-equal, %d mismatched' % (len(cases), len(cases) - bad, bad))
        return 1 if bad else 0
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
