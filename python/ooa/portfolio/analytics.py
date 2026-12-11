# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Model values, Greek P&L attribution and what-if grids (port of cpp/src/portfolio/analytics).

    model_value(p, m)            BSM value of a position (signed qty x multiplier x price; shares: qty x spot)
    attribute(p, from_, to)      the model value change split into delta, gamma, vega, theta, rho, vanna, volga and
                                 a residual; vanna and volga by central differences of the closed-form vega
                                 (spot step spot x 1e-4, vol step 1e-4)
    what_if(book, now, spot_pcts, vol_points, days)
                                 P&L of the book for every (spot %, vol points) pair, spot % outer, days forward

The arithmetic follows the C++ term for term so the analytics parity gate holds it to 1e-12 relative.
"""
from dataclasses import dataclass, field, replace
from typing import List

from ..pricing.bsm import CALL, BsmInputs, bsm_greeks, bsm_price


@dataclass
class ModelPosition:
    name: str = ''            # e.g. the OCC id or "S:XYZ"
    stock: bool = False
    right: str = CALL         # 'C' or 'P'
    strike: float = 0.0
    qty: float = 0.0          # signed contracts or shares
    multiplier: float = 100.0


@dataclass
class MarketState:
    spot: float = 0.0
    vol: float = 0.0          # the position's implied vol
    t: float = 0.0            # years to expiry
    r: float = 0.0
    q: float = 0.0


_PARTS = ('total', 'delta', 'gamma', 'vega', 'theta', 'rho', 'vanna', 'volga', 'residual')


@dataclass
class Attribution:
    total: float = 0.0        # model value change
    delta: float = 0.0
    gamma: float = 0.0
    vega: float = 0.0
    theta: float = 0.0
    rho: float = 0.0
    vanna: float = 0.0
    volga: float = 0.0
    residual: float = 0.0

    def explained(self):
        return self.delta + self.gamma + self.vega + self.theta + self.rho + self.vanna + self.volga

    def __iadd__(self, o):
        for k in _PARTS:
            setattr(self, k, getattr(self, k) + getattr(o, k))
        return self


@dataclass
class Scenario:
    spot_pct: float = 0.0     # +5 = spot x 1.05
    vol_points: float = 0.0   # +2 = vol + 0.02
    days: float = 0.0         # calendar days forward


@dataclass
class ScenarioResult:
    s: Scenario = field(default_factory=Scenario)
    pnl: float = 0.0                                          # the whole book
    by_position: List[float] = field(default_factory=list)    # in the input order


def _inputs(p, m):
    return BsmInputs(m.spot, p.strike, max(m.t, 0.0), m.r, m.q, m.vol, p.right)


def model_value(p, m):
    if p.stock:
        return p.qty * m.spot
    return p.qty * p.multiplier * bsm_price(_inputs(p, m))


def attribute(p, from_, to):
    a = Attribution()
    a.total = model_value(p, to) - model_value(p, from_)
    ds = to.spot - from_.spot
    if p.stock:
        a.delta = p.qty * ds
        a.residual = a.total - a.explained()
        return a
    n = p.qty * p.multiplier
    g = bsm_greeks(_inputs(p, from_))
    dv, dt, dr = to.vol - from_.vol, from_.t - to.t, to.r - from_.r   # dt: calendar time passed (years)

    def vega_at(spot, vol):
        return bsm_greeks(_inputs(p, replace(from_, spot=spot, vol=vol))).vega_per_point * 100.0   # per 1.00 of vol

    hs, hv = from_.spot * 1e-4, 1e-4
    vanna = (vega_at(from_.spot + hs, from_.vol) - vega_at(from_.spot - hs, from_.vol)) / (2 * hs)
    volga = (vega_at(from_.spot, from_.vol + hv) - vega_at(from_.spot, from_.vol - hv)) / (2 * hv)
    a.delta = n * g.delta * ds
    a.gamma = n * 0.5 * g.gamma * ds * ds
    a.vega = n * g.vega_per_point * 100.0 * dv
    a.theta = n * g.theta_per_year * dt
    a.rho = n * g.rho_per_point * 100.0 * dr
    a.vanna = n * vanna * ds * dv
    a.volga = n * 0.5 * volga * dv * dv
    a.residual = a.total - a.explained()
    return a


def what_if(book, now, spot_pcts, vol_points, days):
    out = []
    for sp in spot_pcts:
        for vp in vol_points:
            r = ScenarioResult(Scenario(sp, vp, days))
            for p, m0 in zip(book, now):
                m = replace(m0, spot=m0.spot * (1.0 + sp / 100.0), vol=max(m0.vol + vp / 100.0, 1e-4),
                            t=max(m0.t - days / 365.0, 0.0))
                pnl = model_value(p, m) - model_value(p, m0)
                r.by_position.append(pnl)
                r.pnl += pnl
            out.append(r)
    return out
