# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""`ooa run` of the Python development version (ooa_prod cpp/src/api/ooa_cli.cpp cmd_run): replay a data source
with an orders script into a journal. Options as ooa_prod's:

  python3 -m ooa.trading.run --data synthetic[:SEED]|csv:FILE|db:DIR --journal OUT [--orders FILE] [--cash N]
         [--fees FILE] [--slippage N] [--min-oi N] [--min-volume N] [--until T] [--account cash|margin]
         [--early-assignment P_DEEP,P_DIVIDEND,SEED] [--dividends TICKER:YYYY-MM-DD:AMOUNT,...]
         [--strategy flow[:T1,T2]]   attach the example options-flow strategy (ooa.trading.strategy)
         [--api-port P [--web DIR] [--hold SECONDS]]   serve the HTTP JSON API (ooa.api) over the replay, then hold
                                                       it open SECONDS (0: until Ctrl-C)
         synthetic: [--underlying SYN] [--spot 100] [--vol 0.3] [--days 5] [--start 2026-12-07]
                    [--expiries 2026-12-11,2026-12-18] [--strikes 90,95,...]
"""
import sys

from ..core.calendar import parse_date, parse_time
from ..core.money import money_text, parse_money
from ..marketdata.records import CsvReplaySource
from ..marketdata.synthetic import SyntheticConfig, SyntheticSource
from ..store.chain_store import ChainStore, DbReplaySource
from .session import INT64_MAX, DividendEvent, Session, SessionConfig, load_orders_csv
from .strategy import attach_strategy, make_strategy


def parse_args(argv):
    a = {}
    i = 0
    while i < len(argv):
        k = argv[i]
        if k.startswith('--'):
            if i + 1 < len(argv) and not argv[i + 1].startswith('--'):
                a[k[2:]] = argv[i + 1]
                i += 2
            else:
                a[k[2:]] = ''
                i += 1
        else:
            i += 1
    return a


def synth_config(a, seed):
    c = SyntheticConfig(seed=seed, underlying=a.get('underlying', 'SYN'), spot=float(a.get('spot', '100')),
                        vol=float(a.get('vol', '0.3')), days=int(a.get('days', '5')))
    c.start = parse_date(a.get('start', '2026-12-07')) or c.start
    c.expiries = [d for d in (parse_date(e) for e in a.get('expiries', '2026-12-11,2026-12-18').split(',') if e) if d]
    if 'strikes' in a:
        c.strikes = [float(k) for k in a['strikes'].split(',') if k]
    return c


def make_source(a, store):
    data = a.get('data', '')
    if data.startswith('csv:'):
        return CsvReplaySource(data[4:])
    if data.startswith('db:'):
        return DbReplaySource(store)
    seed = int(data[10:]) if len(data) > 10 else 1
    return SyntheticSource(synth_config(a, seed))


def hold_for(seconds):
    """Serve until SECONDS pass (0: until SIGINT / SIGTERM)."""
    import signal
    import threading
    import time
    stop = threading.Event()
    if threading.current_thread() is threading.main_thread():
        signal.signal(signal.SIGINT, lambda *_: stop.set())
        signal.signal(signal.SIGTERM, lambda *_: stop.set())
    end = time.monotonic() + (seconds if seconds > 0 else 1e8)
    while not stop.is_set() and time.monotonic() < end:
        stop.wait(0.2)


def main(argv):
    a = parse_args(argv)
    if 'data' not in a or 'journal' not in a:
        print('ooa: run needs --data SOURCE --journal OUT', file=sys.stderr)
        return 1
    cfg = SessionConfig()
    if 'cash' in a:
        v = parse_money(a['cash'])
        if v is None:
            print('ooa: bad --cash', file=sys.stderr)
            return 1
        cfg.starting_cash = v
    if 'fees' in a:
        err = cfg.fees.load(a['fees'])
        if err:
            print('ooa: ' + err, file=sys.stderr)
            return 1
    cfg.fill.slippage_ticks = int(a.get('slippage', '0') or 0)
    cfg.fill.min_open_interest = int(a.get('min-oi', '0') or 0)
    cfg.fill.min_volume = int(a.get('min-volume', '0') or 0)
    until = parse_time(a['until']) if 'until' in a else INT64_MAX
    cfg.account_type = a.get('account', 'cash')
    if 'early-assignment' in a:
        v = a['early-assignment'].split(',')
        cfg.early.enabled = True
        cfg.early.p_deep_itm, cfg.early.p_dividend, cfg.early.seed = float(v[0]), float(v[1]), int(v[2])
    for d in [x for x in a.get('dividends', '').split(',') if x]:
        c1, c2 = d.find(':'), d.rfind(':')
        cfg.dividends.append(DividendEvent(d[:c1], parse_date(d[c1 + 1:c2]), parse_money(d[c2 + 1:])))
    orders = []
    if 'orders' in a:
        orders, err = load_orders_csv(a['orders'])
        if orders is None:
            print('ooa: ' + err, file=sys.stderr)
            return 1
    store = ChainStore()
    if a['data'].startswith('db:'):
        err = store.open(a['data'][3:], False)
        if err:
            print('ooa: ' + err, file=sys.stderr)
            return 1
    src = make_source(a, store)
    first = src.next()
    start = first.ts if first is not None else INT64_MAX
    for ts, _ in orders:
        start = min(start, ts)
    if start == INT64_MAX:
        print('ooa: no data and no orders', file=sys.stderr)
        return 1
    src = make_source(a, store)
    with open(a['journal'], 'w', buffering=1 if 'api-port' in a else -1) as out:
        s = Session(cfg, out, start)
        for ts, o in orders:
            s.schedule_order(ts, o)
        strat = make_strategy(a['strategy']) if 'strategy' in a else None
        if 'strategy' in a and strat is None:
            print('ooa: unknown --strategy ' + a['strategy'], file=sys.stderr)
            return 1
        if strat is not None:
            attach_strategy(s, strat)
        api = None
        if 'api-port' in a:
            from ..api.http_api import ApiServer
            api = ApiServer(s, a.get('web', ''))
            if api.start(int(a['api-port'] or 0)) != 0:
                print('ooa: ' + api.error, file=sys.stderr)
                return 1
            print('API on http://127.0.0.1:%d/' % api.port, flush=True)
        s.run(src, until)
        if api is not None:
            hold_for(int(a.get('hold', '0') or 0))
            api.stop()
            s.snapshot_now()   # the books after the orders taken while held (restart recovery checks against it)
    acc = s.account()
    print('events %d, orders %d, cash %s, equity %s, realized %s, unrealized %s, fees %s' % (
        s.events, len(s.orders), money_text(acc.cash), money_text(acc.equity), money_text(acc.realized),
        money_text(acc.unrealized), money_text(acc.fees)))
    if s.violations:
        for v in s.violations:
            print('invariant violation: ' + v, file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
