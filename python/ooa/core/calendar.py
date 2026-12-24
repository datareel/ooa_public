# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Calendar helpers (cpp/src/core/calendar.{h,cpp}): civil dates <-> days since 1970-01-01, and US Eastern time
(the US daylight saving rule since 2007: EDT from the second Sunday of March 2:00 AM to the first Sunday of November
2:00 AM). Integer arithmetic only, the same as the C++ (Howard Hinnant's days_from_civil / civil_from_days)."""
from .occ import Date, valid_date
from .types import K_NS_PER_SECOND


def _cdiv(a, b):
    """C++ integer division (truncates toward zero)."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def _cmod(a, b):
    return a - _cdiv(a, b) * b


def days_from_civil(dt):
    y, m, d = dt.year, dt.month, dt.day
    y -= 1 if m <= 2 else 0
    era = _cdiv(y if y >= 0 else y - 399, 400)
    yoe = y - era * 400
    doy = (153 * (m - 3 if m > 2 else m + 9) + 2) // 5 + d - 1
    doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
    return era * 146097 + doe - 719468


def civil_from_days(z):
    z += 719468
    era = _cdiv(z if z >= 0 else z - 146096, 146097)
    doe = z - era * 146097
    yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
    y = yoe + era * 400
    doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
    mp = (5 * doy + 2) // 153
    d = doy - (153 * mp + 2) // 5 + 1
    m = mp + 3 if mp < 10 else mp - 9
    return Date(y + (1 if m <= 2 else 0), m, d)


def weekday(d):
    """0 = Sunday ... 6 = Saturday."""
    z = days_from_civil(d)
    return _cmod(_cmod(z, 7) + 11, 7)


def add_days(d, n):
    return civil_from_days(days_from_civil(d) + n)


# NYSE early closes (1:00 PM ET: the day after Thanksgiving, Christmas Eve; from the NYSE 2026-2028 calendar). On
# those days equity trading, and so the 4:00 PM settlement of PM settled options, ends at 1:00 PM.
_EARLY_CLOSES = ((2026, 11, 27), (2026, 12, 24), (2027, 11, 26), (2028, 11, 24))


def early_close_day(d):
    return (d.year, d.month, d.day) in _EARLY_CLOSES


def market_close_minute(d):
    """ET minutes after midnight of the stock close: 780 on an early close, else 960."""
    return 13 * 60 if early_close_day(d) else 16 * 60


def _nth_sunday(year, month, n):
    w = weekday(Date(year, month, 1))
    return Date(year, month, 1 + (7 - w) % 7 + 7 * (n - 1))


def eastern_dst(d, hour):
    start, end = _nth_sunday(d.year, 3, 2), _nth_sunday(d.year, 11, 1)
    if d < start or end < d:
        return False
    if d == start:
        return hour >= 2
    if d == end:
        return hour < 2
    return True


def eastern_to_utc(d, hour, minute, second=0):
    offset_h = 4 if eastern_dst(d, hour) else 5
    secs = days_from_civil(d) * 86400 + (hour + offset_h) * 3600 + minute * 60 + second
    return secs * K_NS_PER_SECOND


def _floor_day(local):
    return _cdiv(local, 86400) if local >= 0 else _cdiv(local - 86399, 86400)


def utc_to_eastern_date(t):
    """(Date, seconds after local midnight)."""
    secs = _cdiv(t, K_NS_PER_SECOND) - (1 if _cmod(t, K_NS_PER_SECOND) < 0 else 0)
    for offset_h in (4, 5):
        local = secs - offset_h * 3600
        days = _floor_day(local)
        d = civil_from_days(days)
        sod = local - days * 86400
        if eastern_dst(d, sod // 3600) == (offset_h == 4):
            return d, sod
    local = secs - 5 * 3600
    days = _floor_day(local)
    return civil_from_days(days), local - days * 86400


def date_text(d):
    return '%04d-%02d-%02d' % (d.year, d.month, d.day)


def eastern_iso(t):
    d, sod = utc_to_eastern_date(t)
    return '%04d-%02d-%02dT%02d:%02d:%02d' % (d.year, d.month, d.day, sod // 3600, sod // 60 % 60, sod % 60)


def _num(s, pos, n):
    if pos + n > len(s):
        return None
    out = 0
    for c in s[pos:pos + n]:
        if not '0' <= c <= '9':
            return None
        out = out * 10 + (ord(c) - 48)
    return out


def parse_date(s):
    """Date or None."""
    if len(s) < 10 or s[4] != '-' or s[7] != '-':
        return None
    y, m, d = _num(s, 0, 4), _num(s, 5, 2), _num(s, 8, 2)
    if y is None or m is None or d is None:
        return None
    dt = Date(y, m, d)
    return dt if valid_date(dt) else None


def parse_time(s):
    """Timestamp (int) or None: YYYY-MM-DDTHH:MM[:SS] (Eastern), the same ending in Z (UTC), YYYY-MM-DD (Eastern
    midnight), or an integer count of ns."""
    if not s:
        return None
    digits_only = all(('0' <= c <= '9') or (i == 0 and c == '-') for i, c in enumerate(s))
    if digits_only and len(s) != 10:
        neg = s[0] == '-'
        v = 0
        for c in s[1 if neg else 0:]:
            v = v * 10 + (ord(c) - 48)
        return -v if neg else v
    d = parse_date(s)
    if d is None:
        return None
    if len(s) == 10:
        return eastern_to_utc(d, 0, 0)
    utc = s[-1] == 'Z'
    rest = s[10:len(s) - (1 if utc else 0)]
    if len(rest) < 6 or rest[0] not in ('T', ' ') or rest[3] != ':':
        return None
    hh, mm, ss = _num(rest, 1, 2), _num(rest, 4, 2), 0
    if hh is None or mm is None:
        return None
    if len(rest) > 6:
        if len(rest) != 9 or rest[6] != ':':
            return None
        ss = _num(rest, 7, 2)
        if ss is None:
            return None
    if hh > 23 or mm > 59 or ss > 59:
        return None
    if utc:
        return (days_from_civil(d) * 86400 + hh * 3600 + mm * 60 + ss) * K_NS_PER_SECOND
    return eastern_to_utc(d, hh, mm, ss)
