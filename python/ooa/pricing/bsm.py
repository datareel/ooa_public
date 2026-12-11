# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Black-Scholes-Merton for European options with a continuous dividend yield q (port of cpp/src/pricing/bsm).

    call = S e^-qT N(d1) - K e^-rT N(d2)      put = K e^-rT N(-d2) - S e^-qT N(-d1)
    d1 = (ln(S/K) + (r - q + sigma^2/2) T) / (sigma sqrt T),  d2 = d1 - sigma sqrt T

Units: S, K and prices in dollars; T in years; r, q, sigma as decimals. Greeks: delta and gamma per $1 of the
underlying; theta_per_year (d price / d calendar time) and theta_per_day (/365); vega_per_point (+1 vol point);
rho_per_point (+1 percentage point of r). At T <= 0 the price is intrinsic; at sigma <= 0 it is the discounted
forward intrinsic. The arithmetic follows the C++ term for term so the parity gate can hold it to 1e-12.
"""
import math
from dataclasses import dataclass, replace

CALL = 'C'
PUT = 'P'

_INV_SQRT2 = 0.70710678118654752440
_INV_SQRT2PI = 0.39894228040143267794


@dataclass
class BsmInputs:
    spot: float = 0.0
    strike: float = 0.0
    t: float = 0.0        # years to expiry
    r: float = 0.0        # continuously compounded risk-free rate
    q: float = 0.0        # continuous dividend yield
    sigma: float = 0.0    # volatility
    right: str = CALL     # 'C' or 'P'

    def with_(self, **kw):
        return replace(self, **kw)


@dataclass
class Greeks:
    price: float = 0.0
    delta: float = 0.0
    gamma: float = 0.0
    theta_per_year: float = 0.0
    theta_per_day: float = 0.0
    vega_per_point: float = 0.0
    rho_per_point: float = 0.0


def norm_cdf(x):
    return 0.5 * math.erfc(-x * _INV_SQRT2)


def norm_pdf(x):
    return _INV_SQRT2PI * math.exp(-0.5 * x * x)


def european_lower_bound(i):
    t = max(i.t, 0.0)
    fs, fk = i.spot * math.exp(-i.q * t), i.strike * math.exp(-i.r * t)
    return max(fs - fk, 0.0) if i.right == CALL else max(fk - fs, 0.0)


def european_upper_bound(i):
    t = max(i.t, 0.0)
    return i.spot * math.exp(-i.q * t) if i.right == CALL else i.strike * math.exp(-i.r * t)


def bsm_price(i):
    return bsm_greeks(i).price


def bsm_greeks(i):
    g = Greeks()
    call = i.right == CALL
    if i.t <= 0:
        iv = i.spot - i.strike if call else i.strike - i.spot
        g.price = max(iv, 0.0)
        g.delta = (1.0 if call else -1.0) if iv > 0 else 0.0
        return g
    dq, dr = math.exp(-i.q * i.t), math.exp(-i.r * i.t)
    if i.sigma <= 0 or i.spot <= 0 or i.strike <= 0:
        g.price = european_lower_bound(i)
        g.delta = (dq if call else -dq) if g.price > 0 else 0.0
        return g
    sqt = math.sqrt(i.t)
    vs = i.sigma * sqt
    d1 = (math.log(i.spot / i.strike) + (i.r - i.q + 0.5 * i.sigma * i.sigma) * i.t) / vs
    d2 = d1 - vs
    pdf1 = norm_pdf(d1)
    if call:
        n1, n2 = norm_cdf(d1), norm_cdf(d2)
        g.price = i.spot * dq * n1 - i.strike * dr * n2
        g.delta = dq * n1
        g.theta_per_year = -i.spot * dq * pdf1 * i.sigma / (2 * sqt) - i.r * i.strike * dr * n2 + i.q * i.spot * dq * n1
        g.rho_per_point = 0.01 * i.strike * i.t * dr * n2
    else:
        n1, n2 = norm_cdf(-d1), norm_cdf(-d2)
        g.price = i.strike * dr * n2 - i.spot * dq * n1
        g.delta = -dq * n1
        g.theta_per_year = -i.spot * dq * pdf1 * i.sigma / (2 * sqt) + i.r * i.strike * dr * n2 - i.q * i.spot * dq * n1
        g.rho_per_point = -0.01 * i.strike * i.t * dr * n2
    g.gamma = dq * pdf1 / (i.spot * vs)
    g.vega_per_point = 0.01 * i.spot * dq * pdf1 * sqt
    g.theta_per_day = g.theta_per_year / 365.0
    return g
