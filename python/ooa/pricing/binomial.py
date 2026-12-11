# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Binomial tree pricer for American (and European) options (port of cpp/src/pricing/binomial).

Methods: CRR (u = e^(sigma sqrt dt), d = 1/u) and Leisen-Reimer (Peizer-Pratt method 2; an even step count is
raised to the next odd one). Dividends: a continuous yield q, and cash dividends by the escrowed-dividend approach
(the tree is built on S* = S - PV(dividends before expiry); a node's stock price is its S* value plus the PV at that
node's time of the dividends still to come). Greeks: delta and gamma from the tree's first two steps; theta, vega
and rho by repricing (theta one calendar day; vega and rho central differences of 1 point).
"""
import math
from dataclasses import dataclass, field, replace

from .bsm import CALL, BsmInputs, Greeks, bsm_greeks
from .inputs import CashDividend

CRR = 'crr'
LEISEN_REIMER = 'lr'


@dataclass
class TreeInputs:
    spot: float = 0.0
    strike: float = 0.0
    t: float = 0.0         # years to expiry
    r: float = 0.0
    q: float = 0.0         # continuous dividend yield
    sigma: float = 0.0
    right: str = CALL
    american: bool = True
    steps: int = 201
    method: str = LEISEN_REIMER
    dividends: list = field(default_factory=list)   # [CashDividend], t in years from now

    def with_(self, **kw):
        return replace(self, **kw)


def _peizer_pratt(z, n):
    a = z / (n + 1.0 / 3.0 + 0.1 / (n + 1.0))
    return 0.5 + math.copysign(0.5, z) * math.sqrt(1.0 - math.exp(-a * a * (n + 1.0 / 6.0)))


def _remaining_div_pv(divs, r, at, expiry):
    pv = 0.0
    for d in divs:
        if d.t > at and d.t <= expiry:
            pv += d.amount * math.exp(-r * (d.t - at))
    return pv


def _run_tree(i):
    """(price, delta, gamma)"""
    call = i.right == CALL
    k = i.strike

    def payoff(s):
        return max(s - k if call else k - s, 0.0)

    if i.t <= 0 or i.sigma <= 0:
        g = bsm_greeks(BsmInputs(i.spot, i.strike, i.t, i.r, i.q, i.sigma, i.right))
        return (max(g.price, payoff(i.spot)) if i.american else g.price), g.delta, 0.0
    n = max(i.steps, 3)
    if i.method == LEISEN_REIMER and n % 2 == 0:
        n += 1
    dt = i.t / n
    growth = math.exp((i.r - i.q) * dt)
    disc = math.exp(-i.r * dt)
    s_star = i.spot - _remaining_div_pv(i.dividends, i.r, 0.0, i.t)

    if i.method == CRR:
        u = math.exp(i.sigma * math.sqrt(dt))
        d = 1.0 / u
        p = (growth - d) / (u - d)
    else:
        vs = i.sigma * math.sqrt(i.t)
        try:
            d1 = (math.log(s_star / i.strike) + (i.r - i.q + 0.5 * i.sigma * i.sigma) * i.t) / vs
        except ValueError:          # s_star <= 0: the C++ gets a NaN here and falls back below
            d1 = math.nan
        d2 = d1 - vs
        p = _peizer_pratt(d2, n)
        pbar = _peizer_pratt(d1, n)
        u = growth * pbar / p if p != 0 else math.inf
        d = (growth - p * u) / (1.0 - p) if p != 1 else math.nan
    # Degenerate parameters: the drift-centred CRR tree, whose p stays near 1/2
    if not (1e-12 < p < 1 - 1e-12) or not (u > d) or not (d > 0) or not math.isfinite(u):
        c, w = (i.r - i.q) * dt, i.sigma * math.sqrt(dt)
        u = math.exp(c + w)
        d = math.exp(c - w)
        p = (growth - d) / (u - d)
    lu, ld, ls = math.log(u), math.log(d), math.log(s_star)

    def node_star(a, j):
        return math.exp(ls + j * lu + (a - j) * ld)

    v = [payoff(node_star(n, j)) for j in range(n + 1)]
    v1 = [0.0, 0.0]
    v2 = [0.0, 0.0, 0.0]
    q1 = 1 - p
    am = i.american
    for a in range(n - 1, -1, -1):
        extra = _remaining_div_pv(i.dividends, i.r, a * dt, i.t) if am else 0.0
        for j in range(a + 1):
            cont = disc * (p * v[j + 1] + q1 * v[j])
            v[j] = max(cont, payoff(node_star(a, j) + extra)) if am else cont
        if a == 2:
            v2 = v[:3]
        if a == 1:
            v1 = v[:2]

    def real(a, j):
        return node_star(a, j) + _remaining_div_pv(i.dividends, i.r, a * dt, i.t)

    delta = (v1[1] - v1[0]) / (real(1, 1) - real(1, 0))
    s20, s21, s22 = real(2, 0), real(2, 1), real(2, 2)
    du, dd = (v2[2] - v2[1]) / (s22 - s21), (v2[1] - v2[0]) / (s21 - s20)
    gamma = (du - dd) / (0.5 * (s22 - s20))
    return v[0], delta, gamma


def _shifted_time(i, h):
    return replace(i, t=max(i.t - h, 0.0),
                   dividends=[CashDividend(d.t - h, d.amount) for d in i.dividends if d.t - h > 0])


def binomial_price(i):
    return _run_tree(i)[0]


def binomial_greeks(i):
    g = Greeks()
    g.price, g.delta, g.gamma = _run_tree(i)
    day = 1.0 / 365.0
    if i.t > day:
        g.theta_per_day = _run_tree(_shifted_time(i, day))[0] - g.price
        g.theta_per_year = g.theta_per_day * 365.0
    up = replace(i, sigma=i.sigma + 0.01)
    dn = replace(i, sigma=max(i.sigma - 0.01, 1e-6))
    g.vega_per_point = (_run_tree(up)[0] - _run_tree(dn)[0]) / ((up.sigma - dn.sigma) / 0.01)
    up = replace(i, r=i.r + 0.01)
    dn = replace(i, r=i.r - 0.01)
    g.rho_per_point = (_run_tree(up)[0] - _run_tree(dn)[0]) / 2.0
    return g
