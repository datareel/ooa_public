# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Pricing inputs (port of cpp/src/pricing/inputs): the expiry cutoff (4:00 PM ET, 1:00 PM on an early close, on the
expiration date, or the 9:30 AM ET opening print for AM settled roots), ACT/365 time, a rate curve, cash dividends and their schedule.
"""
import bisect
import math
from dataclasses import dataclass, field

NS_PER_YEAR = 365.0 * 86400.0 * 1e9


def expiry_cutoff(contract):
    """When the contract's value is fixed (ns since the epoch, UTC)."""
    from ..core.calendar import eastern_to_utc, market_close_minute
    from ..core.contract import SettlementTime
    if contract.settle_time == SettlementTime.AM:
        return eastern_to_utc(contract.id.expiry, 9, 30)
    close = market_close_minute(contract.id.expiry)   # 1:00 PM on an early close
    return eastern_to_utc(contract.id.expiry, close // 60, close % 60)


def years_between(from_ns, to_ns):
    """ACT/365 years between two nanosecond timestamps (may be negative)."""
    return float(to_ns - from_ns) / NS_PER_YEAR


def years_to_expiry(now, contract):
    """ACT/365 years from now to the expiry cutoff, 0 once past."""
    return max(0.0, years_between(now, expiry_cutoff(contract)))


@dataclass
class RateCurve:
    points: list = field(default_factory=list)   # [(tenor years, zero rate)] sorted by tenor

    @staticmethod
    def flat(r):
        return RateCurve([(0.0, r)])

    def rate(self, t):
        p = self.points
        if not p:
            return 0.0
        if t <= p[0][0]:
            return p[0][1]
        if t >= p[-1][0]:
            return p[-1][1]
        hi = bisect.bisect_left([x[0] for x in p], t)
        lo = hi - 1
        w = (t - p[lo][0]) / (p[hi][0] - p[lo][0])
        return p[lo][1] + w * (p[hi][1] - p[lo][1])

    def discount(self, t):
        return math.exp(-self.rate(t) * t)


@dataclass
class CashDividend:
    t: float = 0.0        # years from now to the ex-date
    amount: float = 0.0   # dollars per share


def dividends_pv(divs, r, frm, to):
    """Present value at time 0 of the dividends with t in (frm, to], at a flat rate r."""
    pv = 0.0
    for d in divs:
        if d.t > frm and d.t <= to:
            pv += d.amount * math.exp(-r * d.t)
    return pv


@dataclass
class DividendEntry:
    ex_date: int = 0      # ns since the epoch
    amount: float = 0.0


@dataclass
class DividendSchedule:
    entries: list = field(default_factory=list)   # [DividendEntry]

    def times(self, now, until):
        """The dividends with now < ex_date <= until, as years from now, in date order."""
        out = [CashDividend(years_between(now, e.ex_date), e.amount) for e in self.entries
               if e.ex_date > now and e.ex_date <= until and e.amount > 0]
        out.sort(key=lambda d: d.t)   # stable, as std::sort's order only matters for equal t (same amounts kept in order)
        return out
