# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Implied volatility (port of cpp/src/pricing/iv).

bsm_implied_vol(): Newton-Raphson on vega inside a shrinking bracket, finishing with Brent's method when a Newton
step leaves the bracket, vega is tiny, or it stalls. american_implied_vol(): Brent's method on the binomial tree.
Statuses as the C++: ok, below_intrinsic, above_upper_bound, below_min_vol, no_convergence, bad_input.
"""
import math
from dataclasses import dataclass, replace

from .binomial import binomial_price
from .bsm import CALL, BsmInputs, bsm_greeks, bsm_price, european_lower_bound, european_upper_bound


class IvStatus:
    OK = 'ok'
    BELOW_INTRINSIC = 'below_intrinsic'
    ABOVE_UPPER_BOUND = 'above_upper_bound'
    BELOW_MIN_VOL = 'below_min_vol'
    NO_CONVERGENCE = 'no_convergence'
    BAD_INPUT = 'bad_input'


@dataclass
class IvOptions:
    sigma_min: float = 0.001
    sigma_max: float = 5.0
    price_tol: float = 1e-8    # dollars
    max_iter: int = 100


@dataclass
class IvResult:
    status: str = IvStatus.BAD_INPUT
    sigma: float = 0.0
    iterations: int = 0
    used_brent: bool = False


def _brent(price_of, target, a, b, fa, fb, opt):
    res = IvResult(used_brent=True)
    c, fc = a, fa
    d = e = b - a
    for it in range(1, opt.max_iter + 1):
        res.iterations = it
        if (fb > 0 and fc > 0) or (fb < 0 and fc < 0):
            c, fc = a, fa
            d = e = b - a
        if abs(fc) < abs(fb):
            a, b, c = b, c, b
            fa, fb, fc = fb, fc, fb
        tol = 2e-15 * abs(b) + 1e-12
        m = 0.5 * (c - b)
        if abs(fb) <= opt.price_tol or abs(m) <= tol:
            res.status, res.sigma = IvStatus.OK, b
            return res
        if abs(e) >= tol and abs(fa) > abs(fb):
            s = fb / fa
            if a == c:
                p = 2 * m * s
                q = 1 - s
            else:
                qq, r = fa / fc, fb / fc
                p = s * (2 * m * qq * (qq - r) - (b - a) * (r - 1))
                q = (qq - 1) * (r - 1) * (s - 1)
            if p > 0:
                q = -q
            else:
                p = -p
            if 2 * p < min(3 * m * q - abs(tol * q), abs(e * q)):
                e = d
                d = p / q
            else:
                d = e = m
        else:
            d = e = m
        a, fa = b, fb
        b += d if abs(d) > tol else (tol if m > 0 else -tol)
        fb = price_of(b) - target
        if not math.isfinite(fb):
            break
    res.status, res.sigma = IvStatus.NO_CONVERGENCE, b
    return res


def _bracket(price_of, target, opt, res):
    """(ok, flo, fhi); on failure res holds the status."""
    flo = price_of(opt.sigma_min) - target
    fhi = price_of(opt.sigma_max) - target
    if not math.isfinite(flo) or not math.isfinite(fhi):
        res.status = IvStatus.BAD_INPUT
        return False, flo, fhi
    if fhi < -opt.price_tol:
        res.status, res.sigma = IvStatus.ABOVE_UPPER_BOUND, opt.sigma_max
        return False, flo, fhi
    if flo > opt.price_tol:
        res.status, res.sigma = IvStatus.BELOW_MIN_VOL, opt.sigma_min
        return False, flo, fhi
    return True, flo, fhi


def solve_vol(price_of, target, opt=None):
    """Find sigma in [sigma_min, sigma_max] with price_of(sigma) == target (price_of increasing in sigma)."""
    opt = opt or IvOptions()
    res = IvResult()
    ok, flo, fhi = _bracket(price_of, target, opt, res)
    if not ok:
        return res
    if abs(flo) <= opt.price_tol:
        return IvResult(IvStatus.OK, opt.sigma_min, 0, False)
    if abs(fhi) <= opt.price_tol:
        return IvResult(IvStatus.OK, opt.sigma_max, 0, False)
    return _brent(price_of, target, opt.sigma_min, opt.sigma_max, flo, fhi, opt)


def _finite_pos(x):
    return x > 0   # False for NaN, as !(x > 0) in the C++


def bsm_implied_vol(price, i, opt=None):
    """i.sigma is ignored, except as the starting guess when > 0."""
    opt = opt or IvOptions()
    res = IvResult()
    if not _finite_pos(i.spot) or not _finite_pos(i.strike) or not _finite_pos(i.t) or not math.isfinite(price):
        return res
    if price < european_lower_bound(i) - opt.price_tol:
        res.status = IvStatus.BELOW_INTRINSIC
        return res
    if price > european_upper_bound(i) + opt.price_tol:
        res.status = IvStatus.ABOVE_UPPER_BOUND
        return res
    x = replace(i)

    def price_of(s):
        x.sigma = s
        return bsm_price(x)

    ok, flo, fhi = _bracket(price_of, price, opt, res)
    if not ok:
        return res
    lo, hi = opt.sigma_min, opt.sigma_max
    s = i.sigma if i.sigma > 0 else math.sqrt(2 * 3.14159265358979323846 / i.t) * price / i.spot
    s = min(max(s, lo), hi)
    for it in range(1, opt.max_iter + 1):
        x.sigma = s
        g = bsm_greeks(x)
        f = g.price - price
        res.iterations = it
        if abs(f) <= opt.price_tol:
            res.status, res.sigma = IvStatus.OK, s
            return res
        if f > 0:
            hi = s
        else:
            lo = s
        vega = g.vega_per_point * 100.0
        nxt = s - f / vega if vega > 1e-10 else -1
        if not (lo < nxt < hi) or it > 20:
            x.sigma = lo
            fl = bsm_price(x) - price
            x.sigma = hi
            fh = bsm_price(x) - price
            b = _brent(price_of, price, lo, hi, fl, fh, opt)
            b.iterations += it
            return b
        s = nxt
    res.status, res.sigma = IvStatus.NO_CONVERGENCE, s
    return res


def american_implied_vol(price, i, opt=None):
    """Brent's method on the binomial tree; i.sigma is ignored."""
    opt = opt or IvOptions()
    res = IvResult()
    if not _finite_pos(i.spot) or not _finite_pos(i.strike) or not _finite_pos(i.t) or not math.isfinite(price):
        return res
    call = i.right == CALL
    intrinsic = max(i.spot - i.strike if call else i.strike - i.spot, 0.0)
    if not i.american:
        intrinsic = european_lower_bound(BsmInputs(i.spot, i.strike, i.t, i.r, i.q, 0, i.right))
    if price < intrinsic - opt.price_tol:
        res.status = IvStatus.BELOW_INTRINSIC
        return res
    upper = i.spot if call else i.strike
    if price > upper + opt.price_tol:
        res.status = IvStatus.ABOVE_UPPER_BOUND
        return res
    x = replace(i)

    def price_of(s):
        x.sigma = s
        return binomial_price(x)

    o = replace(opt, price_tol=max(opt.price_tol, 1e-7))
    return solve_vol(price_of, price, o)
