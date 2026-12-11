# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The AI traders' scoreboard (port of cpp/src/agents/scoreboard): each trader folder's journal, costs and decisions
summed up: equity, P&L, wins / losses, drawdown, what fills cost away from the mid, AI cost, net after AI, runs,
refused entries, status (killed when a KILL file is there)."""
import os
from dataclasses import dataclass

from ..core.money import money_text
from ..trading.journal_json import money, parse_line
from . import njson

_INT64_MIN = -(1 << 63)


@dataclass
class TraderScore:
    name: str = ''
    status: str = 'active'
    starting_cash: int = 0
    equity: int = 0
    pnl: int = 0
    realized: int = 0
    unrealized: int = 0
    fees: int = 0
    entries: int = 0
    closes: int = 0
    wins: int = 0
    losses: int = 0
    win_rate: float = 0.0
    max_drawdown: int = 0
    spread_cost: int = 0
    ai_cost: float = 0.0
    net_after_ai: float = 0.0
    runs: int = 0
    refused: int = 0


def _num(j, k):
    v = j.get(k) if isinstance(j, dict) else None
    return v if njson.is_int(v) else 0


def _spread_paid(f):
    bid, ask, px = money(f, 'bid'), money(f, 'ask'), money(f, 'price')
    if bid <= 0 or ask <= 0:
        return 0
    m = f.get('multiplier') if isinstance(f, dict) else None
    mult = m if isinstance(m, int) and not isinstance(m, bool) else 100   # shares (12/06/2026) carry multiplier 1
    return abs(px - (bid + ask) // 2) * _num(f, 'qty') * mult


def _items(v):
    if isinstance(v, list):
        return v
    if isinstance(v, dict):
        return [v[k] for k in sorted(v)]
    return [] if v is None else [v]


def score_trader(folder):
    """(TraderScore, '') or (None, error)."""
    s = TraderScore(name=os.path.basename(os.path.normpath(folder)))
    jp = os.path.join(folder, 'journal.jsonl')
    if not os.path.isfile(jp):
        return None, folder + ': no journal.jsonl'
    peak = [_INT64_MIN]

    def equity_point(e):
        peak[0] = max(peak[0], e)
        s.max_drawdown = max(s.max_drawdown, peak[0] - e)

    def settle(j):
        s.closes += 1
        r = money(j, 'realized')
        if r > 0:
            s.wins += 1
        if r < 0:
            s.losses += 1
    for line in njson.lines(jp):
        j = parse_line(line)
        if j is None:
            continue
        ev = njson.value(j, 'event', '')
        if ev == 'start':
            s.starting_cash = money(j, 'cash')
            equity_point(s.starting_cash)
        elif ev == 'fill':
            intent = njson.value(j, 'intent', '')
            closing = opening = False
            if intent == 'COMBO':
                for l in _items(j.get('legs')):
                    li = njson.value(l, 'intent', '')
                    if li in ('BTC', 'STC'):
                        closing = True
                    else:
                        opening = True
                    s.spread_cost += _spread_paid(l)
            else:
                if intent in ('BTC', 'STC'):
                    closing = True
                else:
                    opening = True
                s.spread_cost += _spread_paid(j)
            if opening and not closing:
                s.entries += 1
            if closing:
                settle(j)
        elif ev in ('exercise', 'assignment', 'cash_settlement', 'expired_worthless', 'early_assignment'):
            settle(j)
        elif ev in ('end_of_day', 'snapshot'):
            s.equity, s.realized, s.unrealized, s.fees = money(j, 'equity'), money(j, 'realized'), money(j, 'unrealized'), money(j, 'fees')
            equity_point(s.equity)
    s.pnl = s.equity - s.starting_cash
    s.win_rate = 100.0 * s.wins / (s.wins + s.losses) if s.wins + s.losses else 0.0
    for line in njson.lines(os.path.join(folder, 'costs.jsonl')):
        j = njson.parse(line)
        if isinstance(j, dict):
            s.ai_cost += njson.value(j, 'cost_usd', 0.0)
    for line in njson.lines(os.path.join(folder, 'decisions.jsonl')):
        j = njson.parse(line)
        if not isinstance(j, dict) or 'run' not in j:
            continue
        s.runs += 1
        for e in _items(j.get('entries')):
            if njson.value(e, 'status', '') == 'refused':
                s.refused += 1
    s.net_after_ai = s.pnl / 1e4 - s.ai_cost
    kp = os.path.join(folder, 'KILL')
    if os.path.isfile(kp):
        why = njson.read_text(kp).split('\n')[0]
        s.status = 'killed: ' + (why or 'KILL file')
    return s, ''


def scoreboard(d):
    out = []
    try:
        names = os.listdir(d)
    except OSError:
        return out
    for n in names:
        p = os.path.join(d, n)
        if not os.path.isdir(p) or not os.path.exists(os.path.join(p, 'journal.jsonl')):
            continue
        s, _ = score_trader(p)
        if s is not None:
            out.append(s)
    return sorted(out, key=lambda s: s.name.encode())


def format_scoreboard(rows):
    out = '%-18s %12s %10s %8s %6s %10s %10s %9s %10s %5s %7s  %s\n' % ('trader', 'equity', 'pnl', 'win%', 'w/l', 'drawdown',
                                                                       'fill cost', 'ai cost', 'net', 'runs', 'refused', 'status')
    for s in rows:
        out += '%-18s %12s %10s %7.1f%% %3d/%-2d %10s %10s %9.2f %10.2f %5d %7d  %s\n' % (
            s.name, money_text(s.equity), money_text(s.pnl), s.win_rate, s.wins, s.losses, money_text(s.max_drawdown),
            money_text(s.spread_cost + s.fees), s.ai_cost, s.net_after_ai, s.runs, s.refused, s.status)
    return out
