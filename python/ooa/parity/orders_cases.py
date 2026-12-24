#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The orders and fills parity gate, Python side (port step 4b).

    orders_cases.py cases FILE          write the cases
    orders_cases.py check CASES CPP_OUT compare ooa_prod's answers (cpp/parity/ooa_orders_parity) with ooa.trading's

Integers and text: byte-equal. Exit 0 pass, 1 fail.
"""
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core import QuoteUpdate, parse_occ  # noqa: E402
from ooa.trading import (FeeSchedule, FillConfig, Order, OrderLeg, liquidity_floor, combo_payoff_range, simulate_combo,  # noqa: E402
                         simulate_fill, stop_triggered)


def make_cases(seed=20261204):
    rnd = random.Random(seed)
    cases = []

    def add(*f):
        cases.append(['c%05d' % (len(cases) + 1)] + [str(x) for x in f])

    def quote():
        return '%d,%d,%d,%d,%d,%d' % (rnd.choice([0, -100, rnd.randint(1, 500) * 100]), rnd.choice([0, rnd.randint(1, 500) * 100]),
                                      rnd.choice([-1, 0, rnd.randint(1, 50)]), rnd.choice([-1, 0, rnd.randint(1, 50)]),
                                      rnd.choice([-1, 0, rnd.randint(1, 5000)]), rnd.choice([-1, 0, rnd.randint(1, 5000)]))

    def cfg():
        return '%d,%d,%d,%d,%d,%d' % (rnd.choice([0, 0, 1, 3]), rnd.choice([100, 500]), rnd.choice([0, 1]),
                                      rnd.choice([0, 100, 1000]), rnd.choice([0, 10, 500]), rnd.choice([0, 1]))

    def order(legs=0):
        s = '%s,%s,%d,%d,%d,%d,%d' % (rnd.choice(['BTO', 'STO', 'BTC', 'STC']), rnd.choice(['market', 'limit', 'stop', 'stop_limit']),
                                     rnd.choice([0, rnd.randint(-500, 500) * 100]), rnd.randint(1, 500) * 100,
                                     rnd.choice([0, 1]), rnd.randint(1, 20), rnd.randint(0, 5))
        for _ in range(legs):
            s += ',SPY261218%s%08d:%s:%d' % (rnd.choice('CP'), rnd.choice([590, 600, 610]) * 1000,
                                            rnd.choice(['BTO', 'STO', 'BTC', 'STC']), rnd.choice([1, 1, 2]))
        return s

    for _ in range(3000):
        add('fill', order(), quote(), cfg())
    for _ in range(1500):
        n = rnd.randint(1, 4)
        add('combo', order(n), ';'.join(rnd.choice([quote(), quote(), quote(), '-']) for _ in range(n + rnd.choice([0, 0, -1]))), cfg())
    for _ in range(1500):   # held inside the combination's payoff range
        n = rnd.randint(1, 4)
        o = order(n)
        add('range', o)
        add('combo', o, ';'.join(quote() for _ in range(n)), cfg() + ',1')
    for _ in range(800):
        add('stop', order(), quote())
    for _ in range(800):
        add('floor', quote(), cfg())
    for _ in range(300):
        add('fee', '%d,%d,%d' % (rnd.randint(0, 10000), rnd.randint(0, 20000), rnd.randint(0, 500)), rnd.randint(0, 40), rnd.choice([0, 1]))
    for _ in range(200):
        add('avg', rnd.randint(-10 ** 9, 10 ** 9), rnd.choice([0, rnd.randint(1, 50)]))
    return cases


def order_of(s):
    a = s.split(',')
    o = Order(intent=a[0], type=a[1], limit=int(a[2]), stop=int(a[3]), triggered=a[4] == '1', quantity=int(a[5]), filled=int(a[6]))
    for x in a[7:]:
        occ, intent, ratio = x.split(':')
        o.legs.append(OrderLeg(parse_occ(occ)[0], intent, int(ratio)))
    return o


def quote_of(s):
    a = [int(x) for x in s.split(',')]
    return QuoteUpdate(bid=a[0], ask=a[1], bid_size=a[2], ask_size=a[3], volume=a[4], open_interest=a[5])


def cfg_of(s):
    a = s.split(',')
    return FillConfig(int(a[0]), int(a[1]), a[2] == '1', int(a[3]), int(a[4]), a[5] == '1', combo_payoff_cap=len(a) > 6 and a[6] == '1')


def answer(f):
    c = f[1]
    if c == 'fill':
        d = simulate_fill(order_of(f[2]), quote_of(f[3]), cfg_of(f[4]))
        return '%d,%d,%s' % (d.qty, d.price, d.why_not)
    if c == 'combo':
        qs = [None if p == '-' else quote_of(p) for p in f[3].split(';')] if f[3] else []
        r = simulate_combo(order_of(f[2]), qs, cfg_of(f[4]))
        return '%d,%d,%s[%s]' % (1 if r.fills else 0, r.net, r.why_not, ''.join('%d,' % p for p in r.leg_prices))
    if c == 'range':
        r = combo_payoff_range(order_of(f[2]))
        return 'none' if r is None else '%d,%d' % r
    if c == 'stop':
        return '1' if stop_triggered(order_of(f[2]), quote_of(f[3])) else '0'
    if c == 'floor':
        return liquidity_floor(quote_of(f[2]), cfg_of(f[3]))
    if c == 'fee':
        a = [int(x) for x in f[2].split(',')]
        return str(FeeSchedule(a[0], a[1], a[2]).fill_fee(int(f[3]), f[4] == '1'))
    if c == 'avg':
        o = Order(filled_value=int(f[2]), filled=int(f[3]))
        return '%d,%s' % (o.average_price(), o.working_type())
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
                if bad <= 5:
                    print('MISMATCH %s %s %s:\n  cpp    %s\n  python %s' % (f[0], f[1], f[2:], cpp.get(f[0]), py))
        print('orders parity: %d cases, %d byte-equal, %d mismatched' % (len(cases), len(cases) - bad, bad))
        return 1 if bad else 0
    print(__doc__)
    return 64


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
