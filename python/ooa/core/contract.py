# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Contract terms of a listed option (cpp/src/core/contract.{h,cpp}): cash-settled European for the known index
roots, physical American (100 shares) otherwise."""
from dataclasses import dataclass, field
from enum import Enum

from .occ import OccSymbol


class ExerciseStyle(Enum):
    AMERICAN = 'american'
    EUROPEAN = 'european'


class Settlement(Enum):
    PHYSICAL = 'physical'
    CASH = 'cash'


class SettlementTime(Enum):
    PM = 'pm'
    AM = 'am'


K_INDEX_ROOTS = ('SPX', 'SPXW', 'XSP', 'NDX', 'NDXP', 'RUT', 'RUTW', 'VIX', 'VIXW', 'DJX', 'OEX', 'XEO')
K_AM_ROOTS = ('SPX', 'NDX', 'RUT', 'DJX', 'VIX')
K_INDEX_OF = {'SPXW': 'SPX', 'NDXP': 'NDX', 'RUTW': 'RUT', 'VIXW': 'VIX'}


@dataclass
class Contract:
    id: OccSymbol = field(default_factory=OccSymbol)
    underlying: str = ''
    multiplier: int = 100
    exercise: ExerciseStyle = ExerciseStyle.AMERICAN
    settlement: Settlement = Settlement.PHYSICAL
    settle_time: SettlementTime = SettlementTime.PM
    currency: str = 'USD'


def default_contract(id):
    c = Contract(id=id, underlying=id.root)
    if id.root in K_INDEX_ROOTS:
        c.exercise = ExerciseStyle.AMERICAN if id.root == 'OEX' else ExerciseStyle.EUROPEAN
        c.settlement = Settlement.CASH
        c.settle_time = SettlementTime.AM if id.root in K_AM_ROOTS else SettlementTime.PM
        c.underlying = K_INDEX_OF.get(id.root, c.underlying)
        c.multiplier = 100
    else:
        u = id.root
        while len(u) > 1 and '0' <= u[-1] <= '9':
            u = u[:-1]
        c.underlying = u
    return c
