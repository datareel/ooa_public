# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Multi-leg order builders and the combo legs text (port of cpp/src/trading/strategies): verticals, straddles,
strangles, iron condors, calendars; "BTO:SYM*1|STO:SYM*1"."""
from ..core.event_queue import OrderLegSpec, OrderSubmit
from ..core.occ import parse_occ
from .orders import parse_intent


def _combo(legs, qty, limit, tag):
    return OrderSubmit(intent='COMBO', legs=legs, contract=legs[0].contract, quantity=qty, limit=limit,
                       type='limit' if limit != 0 else 'market', tag=tag)


def vertical(buy, sell, qty, limit=0):
    return _combo([OrderLegSpec(buy, 'BTO', 1), OrderLegSpec(sell, 'STO', 1)], qty, limit, 'vertical')


def straddle(call, put, qty, buy, limit=0):
    i = 'BTO' if buy else 'STO'
    return _combo([OrderLegSpec(call, i, 1), OrderLegSpec(put, i, 1)], qty, limit, 'long_straddle' if buy else 'short_straddle')


def strangle(call, put, qty, buy, limit=0):
    i = 'BTO' if buy else 'STO'
    return _combo([OrderLegSpec(call, i, 1), OrderLegSpec(put, i, 1)], qty, limit, 'long_strangle' if buy else 'short_strangle')


def iron_condor(long_put, short_put, short_call, long_call, qty, limit=0):
    return _combo([OrderLegSpec(long_put, 'BTO', 1), OrderLegSpec(short_put, 'STO', 1), OrderLegSpec(short_call, 'STO', 1),
                   OrderLegSpec(long_call, 'BTO', 1)], qty, limit, 'iron_condor')


def calendar(near_short, far_long, qty, limit=0):
    return _combo([OrderLegSpec(far_long, 'BTO', 1), OrderLegSpec(near_short, 'STO', 1)], qty, limit, 'calendar')


def legs_text(legs):
    return '|'.join('%s:%s*%d' % (l.intent, l.contract.to_compact(), l.ratio) for l in legs)


def _atoi(s):
    i, n, neg = 0, 0, False
    while i < len(s) and s[i] in ' \t\n\r\f\v':
        i += 1
    if i < len(s) and s[i] in '+-':
        neg, i = s[i] == '-', i + 1
    while i < len(s) and s[i].isdigit():
        n, i = n * 10 + int(s[i]), i + 1
    return -n if neg else n


def parse_legs(s):
    """([OrderLegSpec], '') or (None, why)."""
    out = []
    for l in s.split('|'):
        colon, star = l.find(':'), l.find('*')
        if colon < 0:
            return None, 'combo leg must be INTENT:SYMBOL[*RATIO]'
        intent = l[:colon]
        if parse_intent(intent) is None:
            return None, 'bad leg intent'
        occ, _ = parse_occ(l[colon + 1:star] if star >= 0 else l[colon + 1:])
        if occ is None:
            return None, 'bad leg OCC symbol'
        ratio = _atoi(l[star + 1:]) if star >= 0 else 1
        if ratio <= 0:
            return None, 'bad leg ratio'
        out.append(OrderLegSpec(occ, intent, ratio))
    return (out, '') if out else (None, '')
