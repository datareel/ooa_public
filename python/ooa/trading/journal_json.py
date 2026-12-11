# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Reading journal lines the way ooa_prod's C++ reads them with nlohmann::json (shared by recovery and report).

    parse_line(line)    the object, or None for a line that is not a JSON object (a torn last line after a crash)
    money(j, k)         a number re-read as Price through its JSON text (nlohmann's dump), 0 when absent or not a number
    integer(j, k)       an integer number, else 0 (nlohmann is_number_integer: no '.' or exponent; true / false are not)
    string(j, k)        a string, else ''
"""
import json

from ..core.money import parse_money


def _reject_constant(s):
    raise ValueError('not JSON: ' + s)   # NaN / Infinity: nlohmann rejects them


def parse_line(line):
    try:
        j = json.loads(line, parse_constant=_reject_constant)
    except (ValueError, RecursionError):
        return None
    return j if isinstance(j, dict) else None


def is_number(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def is_integer(v):
    return isinstance(v, int) and not isinstance(v, bool)


def number_text(v):
    """nlohmann's dump of a number: integers as digits, doubles shortest round trip ('12.5', '12.0', '1e+20')."""
    if is_integer(v):
        return str(v)
    t = repr(float(v))
    if 'e' in t:
        m, e = t.split('e')
        sign = '-' if e.startswith('-') else '+'
        t = '%se%s%02d' % (m, sign, int(e.lstrip('+-')))
    return t


def money(j, k):
    if not isinstance(j, dict) or not is_number(j.get(k)):
        return 0
    p = parse_money(number_text(j[k]))
    return p if p is not None else 0


def integer(j, k):
    v = j.get(k) if isinstance(j, dict) else None
    return v if is_integer(v) else 0


def string(j, k):
    v = j.get(k) if isinstance(j, dict) else None
    return v if isinstance(v, str) else ''


def dump(v):
    """nlohmann's compact dump (keys sorted, no spaces) for a value that is not a string."""
    return json.dumps(v, separators=(',', ':'), sort_keys=True, ensure_ascii=False)
