#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The session helpers parity gate (port step 5b): ooa_prod's Session through cpp/parity/ooa_session_parity.cpp and
ooa.trading.session through answer() below, on the same cases: preview, replace, the model book, Greeks, the account,
submit / cancel (in the hook and from outside run()), snapshot now, and restarts (restore from a recovered journal).
The answers on stdout and the journals must be byte-identical.

    session_extra_cases.py run DRIVER DIR [N]     N cases (default 300), each also resumed from a cut journal
    session_extra_cases.py answer CASE JOURNAL    the Python side of one case (what the driver prints)

Exit 0 everything identical, 1 otherwise.
"""
import io
import os
import random
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.core.calendar import eastern_iso, parse_date, parse_time  # noqa: E402
from ooa.core.event_queue import OrderSubmit  # noqa: E402
from ooa.core.money import money_text, parse_money  # noqa: E402
from ooa.marketdata.synthetic import SyntheticConfig, SyntheticSource  # noqa: E402
from ooa.trading.recovery import recover_journal  # noqa: E402
from ooa.trading.session import INT64_MAX, Session, SessionConfig, load_orders_csv  # noqa: E402


def _d(x):
    return ' %.17g' % x


def _m(p):
    return ' ' + money_text(p)


def _greeks(label, g):
    return label + _d(g.delta) + _d(g.gamma) + _d(g.theta) + _d(g.vega) + '\n'


def _one_order(path, out):
    v, err = load_orders_csv(path)
    if not v:
        out.write('  bad order file: %s\n' % (err or ''))
        return OrderSubmit()
    return v[0][1]


def run_probe(s, w, out):
    k = w[0]
    out.write('probe %s at %s\n' % (k, eastern_iso(s.now)))
    if k == 'preview':
        pv = s.preview(_one_order(w[1], out))
        out.write('  ok %d reason %s\n  money' % (1 if pv.ok else 0, pv.reason))
        out.write(''.join(_m(x) for x in (pv.net, pv.fees, pv.cash_change, pv.bp_before, pv.bp_after,
                                           pv.requirement_before, pv.requirement_after)) + '\n')
        for l in pv.legs:
            out.write('  leg %s %s %d%s%s%s\n' % (l.contract.to_compact(), l.intent, l.qty, _m(l.price), _m(l.bid), _m(l.ask)))
        out.write(_greeks('  before', pv.greeks_before) + _greeks('  after', pv.greeks_after))
        p = pv.payoff
        out.write('  payoff' + _d(p.max_profit) + _d(p.max_loss) + ' %d %d %d' % (p.unbounded_profit, p.unbounded_loss, len(p.curve)))
        out.write(''.join(_d(b) for b in p.breakevens) + '\n  curve')
        out.write(''.join(_d(x) + _d(y) for x, y in p.curve[::17]) + '\n')
    elif k == 'submit':
        out.write('  id %d\n' % s.submit(_one_order(w[1], out)))
    elif k == 'submit_now':
        out.write('  id %d\n' % s.submit_now(_one_order(w[1], out)))
    elif k == 'replace':
        lim, stop = parse_money(w[3]) or 0, parse_money(w[4]) or 0
        id, why = s.replace_now(int(w[1]), int(w[2]), lim, stop)
        out.write('  id %d why %s\n' % (id, why))
    elif k == 'cancel':
        out.write('  %d\n' % s.cancel(int(w[1])))
    elif k == 'cancel_now':
        out.write('  %d\n' % s.cancel_now(int(w[1])))
    elif k == 'greeks':
        out.write(_greeks('  greeks', s.greeks()))
    elif k == 'book':
        for p, m in s.model_book():
            out.write('  %s %d %s' % (p.name, p.stock, p.right) + ''.join(
                _d(x) for x in (p.strike, p.qty, p.multiplier, m.spot, m.vol, m.t, m.r, m.q)) + '\n')
    elif k == 'account':
        a = s.account()
        out.write('  ' + a.type + ''.join(_m(x) for x in (
            a.cash, a.collateral, a.reserved, a.buying_power, a.long_option_value, a.initial_requirement,
            a.maintenance_requirement, a.excess, a.market_value, a.equity, a.realized, a.unrealized, a.fees))
            + ' %d %d\n' % (a.margin_call, a.model_marks))
    elif k == 'snapshot':
        s.snapshot_now()


def answer(case_path, journal_path, out):
    cfgv, orders, probes, pauses = {}, [], [], []
    for line in open(case_path).read().split('\n'):
        w = line.split('\t')
        if not line:
            continue
        if w[0] == 'cfg' and len(w) >= 3:
            cfgv[w[1]] = w[2]
        elif w[0] == 'orders' and len(w) >= 2:
            v, err = load_orders_csv(w[1])
            if v is None:
                out.write('orders: %s\n' % err)
            else:
                orders += v
        elif w[0] in ('probe', 'pause') and len(w) >= 3:
            (probes if w[0] == 'probe' else pauses).append((parse_time(w[1]) or 0, w[2:]))
    sc = SyntheticConfig(seed=int(cfgv.get('seed', '1')), spot=float(cfgv.get('spot', '100')), vol=float(cfgv.get('vol', '0.3')),
                         days=int(cfgv.get('days', '5')), start=parse_date('2026-12-07'),
                         expiries=[d for d in (parse_date(e) for e in cfgv.get('expiries', '2026-12-11,2026-12-18').split(',')) if d])
    if 'strikes' in cfgv:
        sc.strikes = [float(k) for k in cfgv['strikes'].split(',')]
    cfg = SessionConfig(account_type=cfgv.get('account', 'cash'))
    if 'cash' in cfgv and parse_money(cfgv['cash']) is not None:
        cfg.starting_cash = parse_money(cfgv['cash'])
    cfg.fill.slippage_ticks = int(cfgv.get('slippage', '0'))
    resume = 'resume' in cfgv
    rec = None
    if resume:
        rec, err = recover_journal(cfgv['resume'])
        if rec is None:
            out.write('recover: %s\n' % err)
            return 1
    first = SyntheticSource(sc).next()
    start = first.ts if first is not None else INT64_MAX
    for ts, _ in orders:
        start = min(start, ts)
    if resume:
        start = rec.last_ts
    with open(journal_path, 'w') as jf:
        s = Session(cfg, jf, start)
        if resume:
            s.restore(rec.ledger, rec.working, rec.next_order_id, rec.check_json())
        for ts, o in orders:
            if not resume or ts > start:
                s.schedule_order(ts, o)
        state = {'next': 0}

        def hook(ss, e, now):
            while state['next'] < len(probes) and now >= probes[state['next']][0]:
                run_probe(ss, probes[state['next']][1], out)
                state['next'] += 1
        s.hook = hook
        src = SyntheticSource(sc)
        for ts, w in pauses:
            s.run(src, ts)
            out.write('pause at %s\n' % eastern_iso(s.now))
            run_probe(s, w, out)
        s.run(src)
        while state['next'] < len(probes):
            run_probe(s, probes[state['next']][1], out)
            state['next'] += 1
        out.write(_greeks('end greeks', s.greeks()))
        last = s.journal.recent[-1][:60] if s.journal.recent else ''
        out.write('end events %d recent %d last %s\n' % (s.events, len(s.journal.recent), last))
    return 0


def _row(rnd, t, exps, strikes, combo_ok=True):
    sym = lambda e, r, k: 'SYN%s%s%08d' % (e[2:].replace('-', ''), r, int(round(k * 1000)))  # noqa: E731
    e = rnd.choice(exps)
    if combo_ok and rnd.random() < .25:
        r = rnd.choice('CP')
        k1, k2 = rnd.sample(strikes, 2)
        legs = '%s:%s*1|%s:%s*1' % (rnd.choice(['BTO', 'STO']), sym(e, r, k1), rnd.choice(['BTO', 'STO']), sym(rnd.choice(exps), r, k2))
        lim = rnd.choice(['', '%.2f' % rnd.uniform(-2, 4)])
        return '%s,COMBO,%s,%d,%s,%s,%s' % (t, legs, rnd.randint(1, 3), 'limit' if lim else 'market', lim, rnd.choice(['DAY', 'GTC']))
    typ = rnd.choice(['market', 'market', 'limit', 'stop'])
    lim = '%.2f' % rnd.uniform(0.05, 8) if typ == 'limit' else ''
    stop = '%.2f' % rnd.uniform(0.05, 8) if typ == 'stop' else ''
    return '%s,%s,%s,%d,%s,%s,%s,,,%s' % (t, rnd.choice(['BTO', 'BTO', 'STO', 'STC', 'BTC']), sym(e, rnd.choice('CP'), rnd.choice(strikes)),
                                       rnd.randint(1, 4), typ, lim, rnd.choice(['DAY', 'GTC']), stop)


HEADER = 'time,intent,symbol,qty,type,limit,tif,tag,decision,stop'


def make_case(rnd, d, n):
    spot = rnd.choice([50, 100, 250])
    strikes = sorted({round(spot * (1 + 0.05 * i), 2) for i in range(-3, 4)})
    exps = ['2026-12-11', '2026-12-18'] + (['2027-01-15'] if rnd.random() < .4 else [])
    days = rnd.randint(2, 7)
    lines = ['cfg\tseed\t%d' % rnd.randint(1, 10 ** 6), 'cfg\tspot\t%d' % spot, 'cfg\tvol\t%s' % rnd.choice(['0.2', '0.3', '0.6']),
             'cfg\tdays\t%d' % days, 'cfg\texpiries\t' + ','.join(exps), 'cfg\tstrikes\t' + ','.join('%g' % k for k in strikes),
             'cfg\taccount\t' + rnd.choice(['cash', 'margin'])]
    if rnd.random() < .3:
        lines.append('cfg\tcash\t' + rnd.choice(['5000', '25000', '1000000']))
    if rnd.random() < .3:
        lines.append('cfg\tslippage\t%d' % rnd.randint(1, 2))

    def when():
        day = 7 + rnd.randint(0, days + 1)
        while (day - 7) % 7 in (5, 6):
            day += 1
        return '2026-12-%02dT%02d:%02d:00' % (min(day, 31), rnd.choice([9, 10, 11, 13, 15]), rnd.choice([0, 15, 30, 45]))
    rows = [HEADER] + [_row(rnd, when(), exps, strikes) for _ in range(rnd.randint(1, 8))]
    if rnd.random() < .6:      # a resting limit order (replace and cancel find it working)
        rows.insert(1, '2026-12-07T09:45:00,BTO,SYN%sC%08d,%d,limit,0.01,GTC' % (exps[-1][2:].replace('-', ''),
                                                                            int(round(strikes[-1] * 1000)), rnd.randint(1, 3)))
    op = os.path.join(d, 'orders%d.csv' % n)
    open(op, 'w').write('\n'.join(rows) + '\n')
    lines.append('orders\t' + op)
    nord = len(rows) - 1
    probes, pauses = [], []
    for j in range(rnd.randint(1, 8)):
        t = when()
        k = rnd.choice(['preview', 'preview', 'preview', 'submit', 'cancel', 'greeks', 'book', 'account'])
        if k in ('preview', 'submit'):
            pp = os.path.join(d, 'p%d_%d.csv' % (n, j))
            open(pp, 'w').write(HEADER + '\n' + _row(rnd, t, exps, strikes) + '\n')
            probes.append((t, 'probe\t%s\t%s\t%s' % (t, k, pp)))
        elif k == 'cancel':
            probes.append((t, 'probe\t%s\tcancel\t%d' % (t, rnd.randint(1, nord + 2))))
        else:
            probes.append((t, 'probe\t%s\t%s' % (t, k)))
    for j in range(rnd.randint(0, 4)):
        t = when()
        k = rnd.choice(['replace', 'replace', 'submit_now', 'cancel_now', 'snapshot', 'greeks', 'account'])
        if k == 'replace':
            pauses.append((t, 'pause\t%s\treplace\t%d\t%d\t%s\t%s' % (t, rnd.choice([1, 1, rnd.randint(1, nord + 1)]), rnd.choice([0, 1, 2, 5]),
                                                                    rnd.choice(['0', '0.05', '1.5', '-1']), rnd.choice(['0', '0.5']))))
        elif k == 'submit_now':
            pp = os.path.join(d, 'q%d_%d.csv' % (n, j))
            open(pp, 'w').write(HEADER + '\n' + _row(rnd, t, exps, strikes) + '\n')
            pauses.append((t, 'pause\t%s\tsubmit_now\t%s' % (t, pp)))
        elif k == 'cancel_now':
            pauses.append((t, 'pause\t%s\tcancel_now\t%d' % (t, rnd.randint(1, nord + 1))))
        else:
            pauses.append((t, 'pause\t%s\t%s' % (t, k)))
    lines += [p for _, p in sorted(probes)] + [p for _, p in sorted(pauses)]
    return lines


def main(argv):
    if len(argv) == 3 and argv[0] == 'answer':
        out = io.StringIO()
        rc = answer(argv[1], argv[2], out)
        sys.stdout.write(out.getvalue())
        return rc
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    drv, d, n = argv[1], argv[2], int(argv[3]) if len(argv) > 3 else 300
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(20261206)
    total = same = 0
    bad = []

    def compare(case, tag):
        nonlocal total, same
        cj, pj = os.path.join(d, tag + '.c.jsonl'), os.path.join(d, tag + '.p.jsonl')
        c = subprocess.run([drv, case, cj], capture_output=True, text=True, timeout=300)
        out = io.StringIO()
        answer(case, pj, out)
        total += 1
        a, b = open(cj).read(), open(pj).read()
        if c.stdout == out.getvalue() and a == b:
            same += 1
            return a
        bad.append(tag)
        if len(bad) <= 3:
            if c.stdout != out.getvalue():
                x, y = c.stdout.split('\n'), out.getvalue().split('\n')
            else:
                x, y = a.split('\n'), b.split('\n')
            k = next((i for i in range(min(len(x), len(y))) if x[i] != y[i]), min(len(x), len(y)))
            print('MISMATCH %s (%s) line %d:\n  cpp    %s\n  python %s' % (tag, 'stdout' if c.stdout != out.getvalue() else 'journal', k + 1,
                                                                     (x[k] if k < len(x) else '<end>')[:400], (y[k] if k < len(y) else '<end>')[:400]))
        return a

    for i in range(n):
        lines = make_case(rnd, d, i)
        case = os.path.join(d, 'case%d.txt' % i)
        open(case, 'w').write('\n'.join(lines) + '\n')
        j = compare(case, 'c%d' % i).split('\n')[:-1]
        if len(j) > 2:     # a restart: the journal cut after a random line, recovered and restored
            cut = os.path.join(d, 'cut%d.jsonl' % i)
            open(cut, 'w').write('\n'.join(j[:rnd.randint(1, len(j) - 1)]) + '\n')
            rcase = os.path.join(d, 'rcase%d.txt' % i)
            keep = [l for l in lines if not l.startswith('pause')]
            open(rcase, 'w').write('\n'.join(keep + ['cfg\tresume\t' + cut]) + '\n')
            compare(rcase, 'r%d' % i)
    print('session helpers parity: %d runs, %d byte-identical (answers and journals), %d differ' % (total, same, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
