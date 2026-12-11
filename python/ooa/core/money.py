# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Money as Price (ten-thousandths of a dollar) and its text (cpp/src/core/json_writer: money_text, parse_money)."""
import math

from .types import K_PRICE_SCALE


def money_text(p):
    """Shortest decimal text: 12345 -> '1.2345', 10000 -> '1', -500 -> '-0.05'."""
    neg = p < 0
    m = -p if neg else p
    whole, frac = divmod(m, K_PRICE_SCALE)
    out = ('-' if neg else '') + str(whole)
    if frac:
        out += '.' + ('%04d' % frac).rstrip('0')
    return out


def parse_money(s):
    """Price or None: optional sign, digits, at most 4 non-zero decimals (more only when zeros)."""
    if not s:
        return None
    i, neg = 0, False
    if s[0] in '-+':
        neg, i = s[0] == '-', 1
    whole = frac = digits = 0
    any_, dot = False, False
    while i < len(s):
        c = s[i]
        i += 1
        if c == '.' and not dot:
            dot = True
            continue
        if not '0' <= c <= '9':
            return None
        any_ = True
        if dot:
            digits += 1
            if digits > 4:
                if c != '0':
                    return None
                continue
            frac = frac * 10 + (ord(c) - 48)
        else:
            whole = whole * 10 + (ord(c) - 48)
            if whole > 900000000000000:
                return None
    if not any_:
        return None
    frac *= 10 ** max(0, 4 - min(digits, 4))
    out = whole * K_PRICE_SCALE + frac
    return -out if neg else out


def llround(x):
    """C llround: the nearest integer, halves away from zero (exact: no x + 0.5 rounding)."""
    if x != x or x in (math.inf, -math.inf):
        raise ValueError('llround of a non-finite value')
    a = abs(x)
    f = math.floor(a)
    r = f + 1 if a - f >= 0.5 else f
    return int(-r if x < 0 else r)
