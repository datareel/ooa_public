# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""VolSurface (port of cpp/src/pricing/vol_surface): implied volatility by strike for each expiry of one underlying.

  build      each two-sided quote's mid -> BSM implied vol, out-of-the-money side only (put below the forward, call at
             or above it); quotes whose IV does not solve are skipped
  smile      IV linear in log-moneyness k = ln(K / F) between strikes, flat beyond the ends
  surface    total variance interpolated linearly in t at the same k; flat vol before the first and after the last
  check      calendar arbitrage: total variance must not fall with t
"""
import math
from dataclasses import dataclass, field

from ..core.contract import default_contract
from ..core.occ import Date, OptionRight
from .bsm import BsmInputs
from .inputs import years_to_expiry
from .iv import IvStatus, bsm_implied_vol


@dataclass
class SmilePoint:
    strike: float = 0.0
    k: float = 0.0
    iv: float = 0.0
    right: str = 'C'


@dataclass
class Smile:
    expiry: Date = field(default_factory=Date)
    t: float = 0.0
    forward: float = 0.0
    points: list = field(default_factory=list)

    def iv_at_k(self, k):
        p = self.points
        if not p:
            return 0
        if k <= p[0].k:
            return p[0].iv
        if k >= p[-1].k:
            return p[-1].iv
        for i in range(1, len(p)):
            if k <= p[i].k:
                a, b = p[i - 1], p[i]
                w = (k - a.k) / (b.k - a.k)
                return a.iv + w * (b.iv - a.iv)
        return p[-1].iv

    def iv_at_strike(self, strike):
        return self.iv_at_k(math.log(strike / self.forward))

    def total_variance(self, k):
        v = self.iv_at_k(k)
        return v * v * self.t


@dataclass
class VolSurface:
    underlying: str = ''
    spot: float = 0.0
    r: float = 0.0
    q: float = 0.0
    smiles: list = field(default_factory=list)

    def forward(self, t):
        return self.spot * math.exp((self.r - self.q) * t)

    def iv(self, strike, t):
        if not self.smiles or t <= 0:
            return 0 if not self.smiles else self.smiles[0].iv_at_strike(strike)
        k = math.log(strike / self.forward(t))
        if t <= self.smiles[0].t:
            return self.smiles[0].iv_at_k(k)
        if t >= self.smiles[-1].t:
            return self.smiles[-1].iv_at_k(k)
        for i in range(1, len(self.smiles)):
            if t <= self.smiles[i].t:
                a, b = self.smiles[i - 1], self.smiles[i]
                wa, wb = a.total_variance(k), b.total_variance(k)
                w = wa + (wb - wa) * (t - a.t) / (b.t - a.t)
                return math.sqrt(max(w, 0.0) / t)
        return self.smiles[-1].iv_at_k(k)

    def calendar_check(self):
        for i in range(1, len(self.smiles)):
            for p in self.smiles[i].points:
                before, after = self.smiles[i - 1].total_variance(p.k), self.smiles[i].total_variance(p.k)
                if after + 1e-12 < before:
                    return 'total variance falls from %f to %f at strike %f' % (before, after, p.strike)
        return ''


def build_surface(underlying, quotes, spot, now, r, q=0.0):
    """quotes: ooa.core QuoteUpdate (any order); now: the clock time (ns)."""
    s = VolSurface(underlying, spot, r, q)
    by_exp = {}
    for u in quotes:
        if u.bid <= 0 or u.ask <= 0 or spot <= 0:
            continue
        c = default_contract(u.contract)
        if c.underlying != underlying:
            continue
        t = years_to_expiry(now, c)
        if t <= 0:
            continue
        f, strike = s.forward(t), u.contract.strike_milli / 1000.0
        call = u.contract.right == OptionRight.CALL
        if call != (strike >= f):
            continue
        mid = (u.bid + u.ask) / 2.0 / 10000.0
        res = bsm_implied_vol(mid, BsmInputs(spot, strike, t, r, q, 0, 'C' if call else 'P'))
        if res.status != IvStatus.OK:
            continue
        e = u.contract.expiry
        key = '%04d%02d%02d' % (e.year, e.month, e.day)
        sm = by_exp.setdefault(key, Smile())
        sm.expiry, sm.t, sm.forward = e, t, f
        sm.points.append(SmilePoint(strike, math.log(strike / f), res.sigma, 'C' if call else 'P'))
    for key in sorted(by_exp):
        sm = by_exp[key]
        sm.points.sort(key=lambda p: p.strike)
        s.smiles.append(sm)
    return s
