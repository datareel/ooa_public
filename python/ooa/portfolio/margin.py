# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Reg T / CBOE strategy-based margin (cpp/src/portfolio/margin), in integer Price units, per underlying: naked
calls / puts, covered calls, vertical and calendar spreads, iron condors, straddles / strangles, and stock. Pairing
is greedy and deterministic, the same as ooa_prod's."""
from dataclasses import dataclass, field

from ..core.calendar import date_text
from ..core.contract import default_contract
from ..core.occ import OccSymbol, OptionRight


def _cdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


@dataclass
class MarginPosition:
    contract: OccSymbol = field(default_factory=OccSymbol)
    qty: int = 0
    multiplier: int = 100
    mark: int = 0


@dataclass
class MarginInputs:
    options: list = field(default_factory=list)
    shares: dict = field(default_factory=dict)
    spots: dict = field(default_factory=dict)


@dataclass
class MarginLine:
    underlying: str = ''
    kind: str = ''
    detail: str = ''
    initial: int = 0
    maintenance: int = 0


@dataclass
class MarginResult:
    option_requirement: int = 0
    stock_initial: int = 0
    stock_maintenance: int = 0
    lines: list = field(default_factory=list)

    def initial(self):
        return self.option_requirement + self.stock_initial

    def maintenance(self):
        return self.option_requirement + self.stock_maintenance


def _strike(c):
    return c.strike_milli * 10


def _spread_risk(sht, lng):
    if sht.right == OptionRight.CALL:
        return max(_strike(lng) - _strike(sht), 0)
    return max(_strike(sht) - _strike(lng), 0)


def _pair_side(shorts, longs, naked, by_expiry):
    shorts = sorted(shorts, key=lambda u: u[0].sort_key())
    used = [False] * len(longs)
    for s in shorts:
        best, best_risk = -1, 0
        for i, l in enumerate(longs):
            if used[i] or l[0].expiry < s[0].expiry:
                continue
            r = _spread_risk(s[0], l[0])
            if best < 0 or r < best_risk or (r == best_risk and l[0] < longs[best][0]):
                best, best_risk = i, r
        if best < 0:
            naked.append(s)
            continue
        used[best] = True
        by_expiry.setdefault(date_text(s[0].expiry), []).append(
            (best_risk * s[1], '-' + s[0].to_compact() + ' +' + longs[best][0].to_compact()))


def margin_underlying(c):
    return default_contract(c).underlying


def broad_index_root(root):
    return root in ('SPX', 'SPXW', 'XSP', 'NDX', 'NDXP', 'RUT', 'RUTW', 'DJX', 'OEX', 'XEO')


def naked_requirement_per_share(c, spot, premium):
    k = _strike(c)
    pct = 15 if broad_index_root(c.root) else 20
    otm = max(k - spot, 0) if c.right == OptionRight.CALL else max(spot - k, 0)
    a = _cdiv(spot * pct, 100) - otm
    b = _cdiv(spot, 10) if c.right == OptionRight.CALL else _cdiv(k, 10)
    return premium + max(a, b)


def compute_margin(inp):
    res = MarginResult()
    sc, sp, lc, lp = {}, {}, {}, {}
    for p in inp.options:
        if p.qty == 0:
            continue
        u = margin_underlying(p.contract)
        call = p.contract.right == OptionRight.CALL
        bucket = (sc if call else sp) if p.qty < 0 else (lc if call else lp)
        bucket.setdefault(u, []).extend([(p.contract, p.multiplier, p.mark)] * abs(p.qty))
    unders = sorted(set(sc) | set(sp))

    def add(u, kind, detail, req):
        res.lines.append(MarginLine(u, kind, detail, req, req))
        res.option_requirement += req

    for u in unders:
        spot = inp.spots.get(u, 0)
        call_spreads, put_spreads, naked_calls, naked_puts = {}, {}, [], []
        _pair_side(sc.get(u, []), lc.get(u, []), naked_calls, call_spreads)
        _pair_side(sp.get(u, []), lp.get(u, []), naked_puts, put_spreads)
        by_risk = lambda x: (-x[0], x[1])  # noqa: E731
        for e in sorted(set(call_spreads) | set(put_spreads)):
            cs, ps = sorted(call_spreads.get(e, []), key=by_risk), sorted(put_spreads.get(e, []), key=by_risk)
            n = min(len(cs), len(ps))
            for i in range(n):
                add(u, 'condor', cs[i][1] + ' ' + ps[i][1], max(cs[i][0], ps[i][0]))
            for x in cs[n:]:
                add(u, 'spread', x[1], x[0])
            for x in ps[n:]:
                add(u, 'spread', x[1], x[0])

        def naked_list(v):
            out = [(x, naked_requirement_per_share(x[0], spot, x[2]) * x[1], x[2] * x[1]) for x in v]
            out.sort(key=lambda n: (-n[1], n[0][0].sort_key()))
            return out

        calls, puts = naked_list(naked_calls), naked_list(naked_puts)
        shares = max(inp.shares.get(u, 0), 0)
        uncovered = []
        for c in calls:
            if shares >= c[0][1]:
                shares -= c[0][1]
                add(u, 'covered_call', '-' + c[0][0].to_compact(), 0)
            else:
                uncovered.append(c)
        n = min(len(uncovered), len(puts))
        for i in range(n):
            c, p = uncovered[i], puts[i]
            req = c[1] + p[2] if c[1] >= p[1] else p[1] + c[2]
            add(u, 'straddle', '-' + c[0][0].to_compact() + ' -' + p[0][0].to_compact(), req)
        for c in uncovered[n:]:
            add(u, 'naked_call', '-' + c[0][0].to_compact(), c[1])
        for p in puts[n:]:
            add(u, 'naked_put', '-' + p[0][0].to_compact(), p[1])

    for t in sorted(inp.shares):
        q = inp.shares[t]
        if q == 0:
            continue
        spot = inp.spots.get(t, 0)
        mv = abs(q) * spot
        l = MarginLine(t, 'stock_long' if q > 0 else 'stock_short', '%d shares' % q, _cdiv(mv, 2),
                       _cdiv(mv, 4) if q > 0 else _cdiv(mv * 3, 10))
        res.stock_initial += l.initial
        res.stock_maintenance += l.maintenance
        res.lines.append(l)
    return res
