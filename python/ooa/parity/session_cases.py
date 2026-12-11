#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The session parity gate (port step 4c): ooa_prod's `ooa run` and ooa.trading.run on the same synthetic markets and
order scripts must write byte-identical journals.

    session_cases.py run OOA_BIN DIR [N]     generate N scenarios (default 120) in DIR, run both, compare

Scenarios: random seeds, spots, vols and strike grids; cash and margin accounts; market, limit, stop and stop limit
orders, DAY and GTC; opens, closes, combos (debit and credit spreads, condors), short options; slippage, liquidity
floors, fee schedules; early assignment with dividends; orders before the first quote and after expiry; the
options-flow strategy attached (--strategy flow); shares (S:SYN: buys, sales, shorts, covers, per-share fees; 12/06/2026),
some replayed from a CSV whose underlying rows carry a bid / ask (the rest fill off the last price).
Exit 0 every journal identical, 1 otherwise.
"""
import io
import os
import random
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.marketdata import SyntheticSource, read_all  # noqa: E402
from ooa.marketdata.records import UNDERLYING, csv_header  # noqa: E402
from ooa.trading import run as pyrun  # noqa: E402


def scenario(rnd, d, n):
    seed = rnd.randint(1, 10 ** 6)
    spot = rnd.choice([50, 100, 100, 250])
    strikes = sorted({round(spot * (1 + 0.05 * i), 2) for i in range(-3, 4)})
    exps = ['2026-12-11', '2026-12-18'] + (['2027-01-15'] if rnd.random() < .4 else [])
    days = rnd.randint(2, 9)
    args = ['--data', 'synthetic:%d' % seed, '--spot', str(spot), '--vol', rnd.choice(['0.2', '0.3', '0.6']), '--days', str(days),
            '--expiries', ','.join(exps), '--strikes', ','.join(('%g' % k) for k in strikes)]
    account = rnd.choice(['cash', 'margin'])
    args += ['--account', account]
    if rnd.random() < .3:
        args += ['--slippage', str(rnd.randint(1, 2))]
    if rnd.random() < .2:
        args += ['--min-oi', str(rnd.choice([500, 2000])), '--min-volume', str(rnd.choice([0, 30]))]
    if rnd.random() < .3:
        args += ['--cash', rnd.choice(['5000', '25000', '1000000'])]
    if rnd.random() < .3:
        fees = os.path.join(d, 'fees%d.cfg' % n)
        open(fees, 'w').write('per_contract = %s\nmin_per_order = %s\nexercise_fee = 5\nassignment_fee = 7.5\nper_share = %s\n' % (
            rnd.choice(['0.5', '0.65', '1']), rnd.choice(['0', '1']), rnd.choice(['0', '0', '0.005', '0.01'])))
        args += ['--fees', fees]
    if rnd.random() < .35:
        args += ['--early-assignment', '%s,%s,%d' % (rnd.choice(['0.2', '0.9']), '0.9', rnd.randint(1, 99))]
        if rnd.random() < .5:
            args += ['--dividends', 'SYN:2026-12-%02d:%s' % (rnd.randint(8, 16), rnd.choice(['0.5', '2']))]
    sym = lambda e, r, k: 'SYN%s%s%08d' % (e[2:].replace('-', ''), r, int(round(k * 1000)))  # noqa: E731
    rows = ['time,intent,symbol,qty,type,limit,tif,tag,decision,stop']
    for _ in range(rnd.randint(1, 14)):
        day = 7 + rnd.randint(0, days + 2)
        while (day - 7) % 7 in (5, 6):
            day += 1
        t = '2026-12-%02dT%02d:%02d:00' % (min(day, 31), rnd.choice([9, 10, 11, 13, 15, 16, 17]), rnd.choice([0, 15, 30, 45]))
        e, k = rnd.choice(exps), rnd.choice(strikes)
        typ = rnd.choice(['market', 'market', 'limit', 'stop', 'stop_limit', ''])
        lim = '%.2f' % rnd.uniform(0.05, spot * 0.2) if typ in ('limit', 'stop_limit') or (typ == '' and rnd.random() < .5) else ''
        stop = '%.2f' % rnd.uniform(0.05, spot * 0.2) if typ in ('stop', 'stop_limit') else ''
        tif = rnd.choice(['DAY', 'GTC', '', 'IOC'] if rnd.random() < .05 else ['DAY', 'GTC'])
        if rnd.random() < .3:
            r = rnd.choice('CP')
            k2 = rnd.choice(strikes)
            legs = '%s:%s*1|%s:%s*%d' % (rnd.choice(['BTO', 'STO']), sym(e, r, k), rnd.choice(['BTO', 'STO', 'BTC']), sym(e, r, k2),
                                         rnd.choice([1, 1, 2]))
            if rnd.random() < .3:
                legs += '|STO:%s*1|BTO:%s*1' % (sym(e, 'P' if r == 'C' else 'C', k), sym(e, 'P' if r == 'C' else 'C', k2))
            lim = rnd.choice(['', '%.2f' % rnd.uniform(-3, 5)])
            rows.append('%s,COMBO,%s,%d,%s,%s,%s,c,src=gate,' % (t, legs, rnd.randint(1, 3), 'limit' if lim else 'market', lim, tif))
        elif rnd.random() < .3:   # shares (12/06/2026)
            styp = rnd.choice(['market', 'market', 'limit', '', 'stop'])
            slim = '%.2f' % (spot * rnd.uniform(0.97, 1.03)) if styp == 'limit' or (styp == '' and rnd.random() < .5) else ''
            rows.append('%s,%s,S:%s,%d,%s,%s,%s,s%d,k=v,%s' % (t, rnd.choice(['BTO', 'BTO', 'STO', 'STC', 'STC', 'BTC', 'BTC']),
                                                             rnd.choice(['SYN', 'SYN', 'SYN', 'XYZ', 'bad']),
                                                             rnd.choice([10, 50, 100, 200, 1000]), styp, slim, tif, n,
                                                             '%.2f' % spot if styp == 'stop' else ''))
        else:
            rows.append('%s,%s,%s,%d,%s,%s,%s,t%d,k=v;w,%s' % (t, rnd.choice(['BTO', 'BTO', 'STO', 'STC', 'BTC']), sym(e, rnd.choice('CP'), k),
                                                           rnd.randint(1, 5), typ, lim, tif, n, stop))
    orders = os.path.join(d, 'orders%d.csv' % n)
    open(orders, 'w').write('\n'.join(rows) + '\n')
    if rnd.random() < .3:       # replay from a CSV whose underlying rows have a bid / ask (stock orders fill at them)
        a = pyrun.parse_args(args)
        recs = read_all(SyntheticSource(pyrun.synth_config(a, int(a['data'][10:]))))
        lines = [csv_header()]
        for r in recs:
            if r.kind == UNDERLYING and rnd.random() < .8:
                half = rnd.choice([100, 200, 500])
                r.bid, r.ask = max(r.last - half, 0), r.last + half
            lines.append(r.csv())
        data = os.path.join(d, 'data%d.csv' % n)
        open(data, 'w').write('\n'.join(lines) + '\n')
        i = args.index('--data')
        args = args[:i] + ['--data', 'csv:' + data] + args[i + 2:]
    if rnd.random() < .35:      # the strategy hook (port step 5b): the example options-flow strategy
        args += ['--strategy', rnd.choice(['flow', 'flow', 'flow:SYN', 'flow:XYZ'])]
    return args + ['--orders', orders]


def main(argv):
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    ooa, d, n = argv[1], argv[2], int(argv[3]) if len(argv) > 3 else 120
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(20261204)
    same = lines = 0
    bad = []
    for i in range(n):
        args = scenario(rnd, d, i)
        cj, pj = os.path.join(d, 'c%d.jsonl' % i), os.path.join(d, 'p%d.jsonl' % i)
        subprocess.run([ooa, 'run'] + args + ['--journal', cj], capture_output=True)
        old = sys.stdout
        sys.stdout = io.StringIO()
        try:
            pyrun.main(args + ['--journal', pj])
        finally:
            sys.stdout = old
        a, b = open(cj).read(), open(pj).read()
        lines += a.count('\n')
        if a == b:
            same += 1
        else:
            bad.append(i)
            if len(bad) <= 3:
                al, bl = a.split('\n'), b.split('\n')
                k = next((j for j in range(min(len(al), len(bl))) if al[j] != bl[j]), min(len(al), len(bl)))
                print('MISMATCH scenario %d %s line %d:\n  cpp    %s\n  python %s' % (i, ' '.join(args), k + 1,
                                                                                    (al[k] if k < len(al) else '<end>')[:500],
                                                                                    (bl[k] if k < len(bl) else '<end>')[:500]))
    print('session parity: %d scenarios, %d journals byte-identical (%d lines), %d differ' % (n, same, lines, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
