# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OCC option symbols (cpp/src/core/occ.{h,cpp}).

The 21-character form RRRRRRYYMMDDTSSSSSDDD (root padded with spaces to 6, expiry YYMMDD, C/P, strike x 1000 in 8
digits) and the compact form without the padding (Alpaca's). parse_occ() reads either.
"""
from dataclasses import dataclass, field
from enum import Enum

K_ROOT_MAX = 6
K_TAIL = 15
K_STRIKE_MAX = 99999999


class OptionRight(Enum):
    CALL = 'C'
    PUT = 'P'


@dataclass(frozen=True, order=True)
class Date:
    year: int = 0
    month: int = 0
    day: int = 0


def valid_date(d):
    if d.month < 1 or d.month > 12 or d.day < 1:
        return False
    days = (31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31)
    mx = days[d.month - 1]
    leap = (d.year % 4 == 0 and d.year % 100 != 0) or d.year % 400 == 0
    if d.month == 2 and leap:
        mx = 29
    return d.day <= mx


def _is_root_char(c):
    return ('A' <= c <= 'Z') or ('0' <= c <= '9')


@dataclass(frozen=True)
class OccSymbol:
    root: str = ''
    expiry: Date = field(default_factory=Date)
    right: OptionRight = OptionRight.CALL
    strike_milli: int = 0

    def valid(self):
        if not self.root or len(self.root) > K_ROOT_MAX:
            return False
        if not all(_is_root_char(c) for c in self.root):
            return False
        if self.expiry.year < 2000 or self.expiry.year > 2099 or not valid_date(self.expiry):
            return False
        return 0 <= self.strike_milli <= K_STRIKE_MAX

    def _tail(self):
        return '%02d%02d%02d%s%08d' % (self.expiry.year - 2000, self.expiry.month, self.expiry.day, self.right.value,
                                       self.strike_milli)

    def to_occ21(self):
        if not self.valid():
            return ''
        return self.root.ljust(K_ROOT_MAX) + self._tail()

    def to_compact(self):
        if not self.valid():
            return ''
        return self.root + self._tail()

    def sort_key(self):
        # root, expiry, right (C before P), strike
        return (self.root, (self.expiry.year, self.expiry.month, self.expiry.day), self.right.value, self.strike_milli)

    def __lt__(self, other):
        return self.sort_key() < other.sort_key()


def parse_occ(s):
    """(OccSymbol, '') or (None, why): the same reasons as the C++."""
    if len(s) < K_TAIL + 1 or len(s) > K_ROOT_MAX + K_TAIL:
        return None, 'length must be 16-21 characters'
    head, t = s[:len(s) - K_TAIL], s[len(s) - K_TAIL:]
    end = len(head)
    while end > 0 and head[end - 1] == ' ':
        end -= 1
    root = head[:end]
    if end != len(head) and len(s) != K_ROOT_MAX + K_TAIL:
        return None, 'padded root must make 21 characters'
    if not root:
        return None, 'empty root'
    if not all(_is_root_char(c) for c in root):
        return None, 'root must be A-Z or 0-9'
    if not all('0' <= c <= '9' for c in t[0:6]):
        return None, 'expiry must be YYMMDD digits'
    if t[6] not in ('C', 'P'):
        return None, 'type must be C or P'
    if not all('0' <= c <= '9' for c in t[7:15]):
        return None, 'strike must be 8 digits'
    expiry = Date(2000 + int(t[0:2]), int(t[2:4]), int(t[4:6]))
    if not valid_date(expiry):
        return None, 'expiry is not a calendar date'
    return OccSymbol(root, expiry, OptionRight.CALL if t[6] == 'C' else OptionRight.PUT, int(t[7:15])), ''
