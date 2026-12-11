# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The run report from a journal (port of cpp/src/trading/report): equity, cash, realized and unrealized P&L and fees
by end of day, the fills per day, the largest drawdown of end-of-day equity, orders by outcome and every event's count.

    build_report(path)     (RunReport, '') or (None, error)
    format_report(r)       the text `ooa report` prints

`python3 -m ooa.trading.report --journal FILE` prints what ooa_prod's `ooa report --journal FILE` prints.
"""
import sys
from dataclasses import dataclass, field
from typing import Dict, List

from ..core.money import money_text
from .journal_json import is_number, money, parse_line

_INT64_MIN = -(1 << 63)


@dataclass
class DayRow:
    date: str = ''
    equity: int = 0
    cash: int = 0
    realized: int = 0
    unrealized: int = 0
    fees: int = 0
    fills: int = 0
    margin_call: bool = False


@dataclass
class RunReport:
    starting_cash: int = 0
    final_equity: int = 0
    max_drawdown: int = 0          # largest fall of end-of-day equity from its running peak
    days: List[DayRow] = field(default_factory=list)
    orders_by_outcome: Dict[str, int] = field(default_factory=dict)   # filled, rejected, cancelled, expired, ...
    events: Dict[str, int] = field(default_factory=dict)              # every event's count
    fills: int = 0


def _value_int(j, k, default):
    """nlohmann j.value(k, default) for an integer default."""
    v = j.get(k)
    if isinstance(v, bool):
        return int(v)
    return int(v) if is_number(v) else default


def _value_str(j, k):
    v = j.get(k)
    return v if isinstance(v, str) else ''


def build_report_text(text):
    r = RunReport()
    fills_by_day = {}
    outcome = {}
    peak = _INT64_MIN
    for line in text.split('\n'):
        j = parse_line(line)
        if j is None:
            continue
        ev = _value_str(j, 'event')
        day = _value_str(j, 'time')[:10]
        r.events[ev] = r.events.get(ev, 0) + 1
        if ev == 'start':
            r.starting_cash = money(j, 'cash')
        if ev == 'fill':
            r.fills += 1
            fills_by_day[day] = fills_by_day.get(day, 0) + 1
            outcome[_value_int(j, 'order_id', 0)] = 'filled' if _value_int(j, 'remaining', 1) == 0 else 'partially_filled'
        if ev == 'accepted':
            outcome[_value_int(j, 'order_id', 0)] = 'working'
        if ev in ('rejected', 'cancelled', 'expired'):
            oid = _value_int(j, 'order_id', 0)
            outcome[oid] = 'partially_filled_then_' + ev if outcome.get(oid, '') == 'partially_filled' else ev
        if ev in ('end_of_day', 'snapshot'):
            mc = j.get('margin_call', False)
            d = DayRow(day, money(j, 'equity'), money(j, 'cash'), money(j, 'realized'), money(j, 'unrealized'),
                       money(j, 'fees'), 0, mc if isinstance(mc, bool) else bool(mc))
            r.final_equity = d.equity
            if ev == 'end_of_day':
                d.fills = fills_by_day.setdefault(day, 0)
                if r.days and r.days[-1].date == day:
                    r.days[-1] = d
                else:
                    r.days.append(d)
                peak = max(peak, d.equity)
                r.max_drawdown = max(r.max_drawdown, peak - d.equity)
    for v in outcome.values():
        r.orders_by_outcome[v] = r.orders_by_outcome.get(v, 0) + 1
    r.orders_by_outcome = dict(sorted(r.orders_by_outcome.items()))
    r.events = dict(sorted(r.events.items()))
    return r


def build_report(path):
    try:
        with open(path, encoding='utf-8', errors='surrogateescape') as f:
            text = f.read()
    except OSError:
        return None, 'cannot open ' + path
    return build_report_text(text), ''


def format_report(r):
    out = '%-10s %14s %12s %12s %10s %6s %s\n' % ('date', 'equity', 'realized', 'unrealized', 'fees', 'fills', 'margin')
    for d in r.days:
        out += '%-10s %14s %12s %12s %10s %6d %s\n' % (d.date, money_text(d.equity), money_text(d.realized),
                                                      money_text(d.unrealized), money_text(d.fees), d.fills,
                                                      'CALL' if d.margin_call else '')
    out += 'start %s  final equity %s  change %s  max drawdown %s  fills %d\n' % (
        money_text(r.starting_cash), money_text(r.final_equity), money_text(r.final_equity - r.starting_cash),
        money_text(r.max_drawdown), r.fills)
    out += 'orders:' + ''.join(' %s %d' % kv for kv in sorted(r.orders_by_outcome.items())) + '\n'
    return out


def main(argv):
    if len(argv) != 2 or argv[0] != '--journal':
        print('ooa: report needs --journal FILE', file=sys.stderr)
        return 1
    r, err = build_report(argv[1])
    if r is None:
        print('ooa: ' + err, file=sys.stderr)
        return 1
    sys.stdout.write(format_report(r))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
