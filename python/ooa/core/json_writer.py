# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The journal's JSON writer (cpp/src/core/json_writer): ordered keys, ", " and ": " separators, ASCII only, money
written exactly from Price units, doubles in the shortest round-trip form of C++'s std::to_chars (the shorter of
fixed and scientific, fixed on a tie, exponent with at least two digits)."""
import math

from .money import money_text


def json_quote(s):
    out = ['"']
    for ch in s.encode('utf-8'):
        if ch == 0x22:
            out.append('\\"')
        elif ch == 0x5c:
            out.append('\\\\')
        elif ch == 0x0a:
            out.append('\\n')
        elif ch == 0x0d:
            out.append('\\r')
        elif ch == 0x09:
            out.append('\\t')
        elif ch == 0x08:
            out.append('\\b')
        elif ch == 0x0c:
            out.append('\\f')
        elif ch < 0x20 or ch >= 0x7f:
            out.append('\\u%04x' % ch)
        else:
            out.append(chr(ch))
    out.append('"')
    return ''.join(out)


def json_double(v):
    """std::to_chars(double) shortest form."""
    if not math.isfinite(v):
        return 'null'
    if v == 0:
        return '-0' if math.copysign(1.0, v) < 0 else '0'
    r = repr(float(v))   # shortest round-trip digits
    neg = r.startswith('-')
    if neg:
        r = r[1:]
    if 'e' in r:
        mant, exp = r.split('e')
        exp = int(exp)
    else:
        mant, exp = r, 0
    if '.' in mant:
        ip, fp = mant.split('.')
    else:
        ip, fp = mant, ''
    if fp == '0':
        fp = ''
    digits = (ip + fp).lstrip('0')
    # decimal exponent of the first significant digit
    point = len(ip) + exp            # the decimal point's position counted from the start of ip+fp
    lead = len(ip + fp) - len((ip + fp).lstrip('0'))
    e10 = point - lead - 1
    digits = digits.rstrip('0') or '0'
    n = len(digits)
    # scientific: d[.ddd]e±XX
    sci = digits[0] + ('.' + digits[1:] if n > 1 else '') + 'e' + ('-' if e10 < 0 else '+') + '%02d' % abs(e10)
    # fixed
    if e10 >= 0:
        if n <= e10 + 1:
            fixed = str(int(abs(v)))   # an integral value: its exact digits, as std::to_chars writes them
        else:
            fixed = digits[:e10 + 1] + '.' + digits[e10 + 1:]
    else:
        fixed = '0.' + '0' * (-e10 - 1) + digits
    out = fixed if len(fixed) <= len(sci) else sci
    return ('-' if neg else '') + out


class JsonArr:
    def __init__(self):
        self._items = []

    def push(self, v):
        if isinstance(v, JsonObj):
            self._items.append(v.dump())
        elif isinstance(v, str):
            self._items.append(json_quote(v))
        else:
            self._items.append(str(int(v)))
        return self

    def raw(self, j):
        self._items.append(j)
        return self

    def empty(self):
        return not self._items

    def dump(self):
        return '[' + ', '.join(self._items) + ']'


class JsonObj:
    def __init__(self):
        self._items = []

    def add(self, key, v):
        if isinstance(v, bool):
            j = 'true' if v else 'false'
        elif isinstance(v, (JsonObj, JsonArr)):
            j = v.dump()
        elif isinstance(v, str):
            j = json_quote(v)
        elif isinstance(v, int):
            j = str(v)
        elif isinstance(v, float):
            j = json_double(v)
        else:
            raise TypeError('JsonObj.add: %r' % (v,))
        self._items.append((key, j))
        return self

    def money(self, key, p):
        self._items.append((key, money_text(p)))
        return self

    def null(self, key):
        self._items.append((key, 'null'))
        return self

    def raw(self, key, j):
        self._items.append((key, j))
        return self

    def empty(self):
        return not self._items

    def dump(self):
        return '{' + ', '.join('%s: %s' % (json_quote(k), v) for k, v in self._items) + '}'
