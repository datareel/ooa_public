# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The order ticket's payoff at a horizon (port of cpp/src/trading/ticket): the P&L curve of a set of legs, its
maximum profit and loss, breakevens and whether either side is unbounded above the range.

    payoff_at(legs, s)                    P&L at underlying price s (legs that outlive the horizon priced by BSM)
    summarize(legs, lo, hi, steps=400)    the curve over [max(lo, 0), hi] with every strike inside included
"""
from dataclasses import dataclass, field
from typing import List, Tuple

from ..core.occ import OptionRight
from ..pricing.bsm import BsmInputs, bsm_price


@dataclass
class PayoffLeg:
    stock: bool = False
    right: OptionRight = OptionRight.CALL
    strike: float = 0.0
    qty: float = 0.0          # signed contracts (or shares)
    multiplier: float = 100.0  # 1 for stock
    entry: float = 0.0        # per share: the price paid (long) or received (short)
    t_after: float = 0.0      # years left at the horizon (0: expires at the horizon)
    iv: float = 0.3           # for legs that outlive the horizon
    r: float = 0.04


@dataclass
class PayoffSummary:
    max_profit: float = 0.0
    max_loss: float = 0.0     # <= 0
    unbounded_profit: bool = False
    unbounded_loss: bool = False
    breakevens: List[float] = field(default_factory=list)
    curve: List[Tuple[float, float]] = field(default_factory=list)   # (price, P&L)


def _leg_value(l, s):
    if l.stock:
        return s
    if l.t_after <= 0:
        return max(s - l.strike, 0.0) if l.right == OptionRight.CALL else max(l.strike - s, 0.0)
    return bsm_price(BsmInputs(max(s, 1e-9), l.strike, l.t_after, l.r, 0, l.iv, l.right.value))


def payoff_at(legs, s):
    p = 0.0
    for l in legs:
        p += l.qty * l.multiplier * (_leg_value(l, s) - l.entry)
    return p


def summarize(legs, lo, hi, steps=400):
    out = PayoffSummary()
    lo = max(lo, 0.0)
    if hi <= lo or steps < 2:
        return out
    xs = [lo + (hi - lo) * i / steps for i in range(steps + 1)]
    xs += [l.strike for l in legs if not l.stock and lo < l.strike < hi]
    xs = sorted(set(xs))
    out.max_profit, out.max_loss = -1e300, 1e300
    for x in xs:
        p = payoff_at(legs, x)
        out.curve.append((x, p))
        out.max_profit = max(out.max_profit, p)
        out.max_loss = min(out.max_loss, p)
    for i in range(1, len(out.curve)):
        a, b = out.curve[i - 1][1], out.curve[i][1]
        if a == 0 and i == 1:
            out.breakevens.append(out.curve[0][0])
        if (a < 0 <= b) or (a > 0 >= b):
            x0, x1 = out.curve[i - 1][0], out.curve[i][0]
            x = x1 if b == a else x0 + (x1 - x0) * (0 - a) / (b - a)
            if not out.breakevens or abs(out.breakevens[-1] - x) > 1e-9:
                out.breakevens.append(x)
    slope = 0.0
    for l in legs:
        if l.stock or l.right == OptionRight.CALL:
            slope += l.qty * l.multiplier
    out.unbounded_profit = slope > 1e-12
    out.unbounded_loss = slope < -1e-12
    return out
