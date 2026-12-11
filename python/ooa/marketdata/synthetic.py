# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The seeded synthetic market (cpp/src/marketdata/market_data: SplitMix64, SyntheticSource): a random walk of an
underlying and BSM-priced quotes on a strike / expiry grid, every 30 minutes of each weekday session. Deterministic:
the same seed gives the same records as ooa_prod's C++ (own 64-bit generator and Box-Muller draws)."""
import math
from dataclasses import dataclass, field

from ..core.calendar import add_days, eastern_to_utc, weekday
from ..core.contract import default_contract
from ..core.money import llround
from ..core.occ import Date, OccSymbol, OptionRight
from ..pricing.bsm import BsmInputs, bsm_price
from ..pricing.inputs import years_to_expiry
from .records import OPTION, UNDERLYING, MarketRecord

M64 = (1 << 64) - 1


class SplitMix64:
    def __init__(self, seed):
        self._s = seed & M64
        self._spare = None

    def next(self):
        self._s = (self._s + 0x9E3779B97F4A7C15) & M64
        z = self._s
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M64
        return z ^ (z >> 31)

    def uniform(self):
        return (float(self.next() >> 11) + 0.5) * (1.0 / 9007199254740992.0)

    def normal(self):
        if self._spare is not None:
            s, self._spare = self._spare, None
            return s
        u1, u2 = self.uniform(), self.uniform()
        m = math.sqrt(-2.0 * math.log(u1))
        self._spare = m * math.sin(2 * 3.14159265358979323846 * u2)
        return m * math.cos(2 * 3.14159265358979323846 * u2)


@dataclass
class SyntheticConfig:
    underlying: str = 'SYN'
    spot: float = 100.0
    vol: float = 0.30
    drift: float = 0.0
    r: float = 0.04
    strikes: list = field(default_factory=lambda: [90, 95, 100, 105, 110])
    expiries: list = field(default_factory=list)   # [Date]
    start: Date = field(default_factory=Date)
    days: int = 5
    steps_per_day: int = 13
    half_spread_min: int = 100
    half_spread_pct: float = 0.02
    size: int = 50
    open_interest: int = 1000
    seed: int = 1
    skew_flow: bool = True


def _round_cents(dollars):
    return llround(dollars * 100.0) * 100


class SyntheticSource:
    def __init__(self, cfg):
        self.cfg, self.error = cfg, ''
        self._rng = SplitMix64(cfg.seed)
        self._flow = SplitMix64((cfg.seed ^ 0x5DEECE66D) & M64)
        self._spot = cfg.spot
        self._day = self._step = 0
        self._date = cfg.start
        while weekday(self._date) in (0, 6):
            self._date = add_days(self._date, 1)
        cfg.expiries = sorted(cfg.expiries)
        self._pending, self._pos = [], 0
        self._volume = 0
        self._call_mult = self._put_mult = 1

    def describe(self):
        return 'synthetic:%s seed %d' % (self.cfg.underlying, self.cfg.seed)

    def _fill_step(self):
        c = self.cfg
        self._pending, self._pos = [], 0
        if self._day >= c.days:
            return
        minutes = 9 * 60 + 30 + self._step * 390 // max(c.steps_per_day - 1, 1)
        ts = eastern_to_utc(self._date, minutes // 60, minutes % 60)
        if self._step > 0 or self._day > 0:
            dt = 1.0 / (252.0 * max(c.steps_per_day - 1, 1))
            if self._step == 0:
                dt = 1.0 / 252.0 * 0.3
            self._spot *= math.exp((c.drift - 0.5 * c.vol * c.vol) * dt + c.vol * math.sqrt(dt) * self._rng.normal())
        if self._step == 0:
            self._volume = 0
            self._call_mult = self._put_mult = 1
            if c.skew_flow:
                u = self._flow.uniform()
                if u < 1.0 / 3:
                    self._call_mult = 4
                elif u < 2.0 / 3:
                    self._put_mult = 4
        self._volume += 10
        self._pending.append(MarketRecord(ts=ts, kind=UNDERLYING, underlying=c.underlying, last=_round_cents(self._spot)))
        for exp in c.expiries:
            if exp < self._date:
                continue
            for k in c.strikes:
                for right in (OptionRight.CALL, OptionRight.PUT):
                    occ = OccSymbol(c.underlying, exp, right, llround(k * 1000))
                    t = years_to_expiry(ts, default_contract(occ))
                    p = bsm_price(BsmInputs(self._spot, k, t, c.r, 0.0, c.vol, right.value))
                    half = max(c.half_spread_min / 10000.0, p * c.half_spread_pct)
                    bid, ask = max(p - half, 0.0), p + half
                    o = MarketRecord(ts=ts, kind=OPTION, contract=occ, underlying=c.underlying)
                    o.bid = _round_cents(bid)
                    o.ask = max(_round_cents(ask), o.bid + 100)
                    o.last = _round_cents(p)
                    o.bid_size = c.size if o.bid > 0 else 0
                    o.ask_size = c.size
                    o.volume = self._volume * (self._call_mult if right == OptionRight.CALL else self._put_mult)
                    o.open_interest = c.open_interest
                    self._pending.append(o)
        self._step += 1
        if self._step >= c.steps_per_day:
            self._step = 0
            self._day += 1
            self._date = add_days(self._date, 1)
            while weekday(self._date) in (0, 6):
                self._date = add_days(self._date, 1)

    def next(self):
        if self._pos >= len(self._pending):
            self._fill_step()
        if self._pos >= len(self._pending):
            return None
        self._pos += 1
        return self._pending[self._pos - 1]
