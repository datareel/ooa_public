# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Option pricing: Black-Scholes-Merton, binomial trees (CRR and Leisen-Reimer), implied volatility.

Port of ooa_prod cpp/src/pricing: bsm, binomial, iv, inputs (expiry cutoff, years to expiry, rates, dividends) and the
volatility surface (the last two use ooa.core).
"""
from .bsm import (CALL, PUT, BsmInputs, Greeks, bsm_greeks, bsm_price, european_lower_bound,
                  european_upper_bound, norm_cdf, norm_pdf)
from .binomial import CRR, LEISEN_REIMER, TreeInputs, binomial_greeks, binomial_price
from .inputs import (NS_PER_YEAR, CashDividend, DividendEntry, DividendSchedule, RateCurve, dividends_pv,
                     expiry_cutoff, years_between, years_to_expiry)
from .vol_surface import Smile, SmilePoint, VolSurface, build_surface
from .iv import IvOptions, IvResult, IvStatus, american_implied_vol, bsm_implied_vol, solve_vol

__all__ = [
    'CALL', 'PUT', 'BsmInputs', 'Greeks', 'bsm_greeks', 'bsm_price', 'european_lower_bound', 'european_upper_bound',
    'norm_cdf', 'norm_pdf', 'CRR', 'LEISEN_REIMER', 'TreeInputs', 'binomial_greeks', 'binomial_price',
    'NS_PER_YEAR', 'CashDividend', 'DividendEntry', 'DividendSchedule', 'RateCurve', 'dividends_pv', 'expiry_cutoff',
    'years_between', 'years_to_expiry', 'Smile', 'SmilePoint', 'VolSurface', 'build_surface',
    'IvOptions', 'IvResult', 'IvStatus', 'american_implied_vol', 'bsm_implied_vol', 'solve_vol',
]
