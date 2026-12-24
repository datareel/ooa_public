# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Alpaca snapshot parsing (cpp/src/marketdata/alpaca: parse_option_snapshots, parse_stock_snapshot, aggressor_side,
strike_window). Network code is not ported: the dev version replays recordings and the shared options feed."""
import json
import math

from ..core.calendar import parse_time
from ..core.contract import default_contract
from ..core.money import llround
from ..core.occ import parse_occ
from .records import OPTION, UNDERLYING, MarketRecord


def _is_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def _field(o, k):
    return o.get(k) if isinstance(o, dict) and k in o else None


def _px(o, k):
    v = _field(o, k)
    if not _is_num(v):
        return 0
    v = float(v)
    return llround(v * 10000.0) if v > 0 and math.isfinite(v) else 0


def _num(o, k, default=-1):
    v = _field(o, k)
    return llround(float(v)) if _is_num(v) else default


def quote_time(o, k, now):
    """An exchange time ("2026-12-17T14:05:12.123456789Z", up to ns) as our Timestamp: 0 when missing or malformed,
    never after the poll's `now` (an exchange clock ahead of ours)."""
    s = _field(o, k)
    if not isinstance(s, str) or len(s) < 20 or s[-1] != 'Z':
        return 0
    ns = 0
    if len(s) > 20:   # the fraction: 1 to 9 digits
        if s[19] != '.' or not 22 <= len(s) <= 30 or not all('0' <= c <= '9' for c in s[20:-1]):
            return 0
        ns = int(s[20:-1].ljust(9, '0'))
    t = parse_time(s[:19] + 'Z')
    return min(t + ns, now) if t is not None and t > 0 else 0


def aggressor_side(trade, bid, ask):
    if trade <= 0 or (bid <= 0 and ask <= 0):
        return ''
    if ask > 0 and trade >= ask:
        return 'B'
    if bid > 0 and trade <= bid:
        return 'S'
    return 'M'


def parse_option_snapshots(body, now):
    """(records, next_page_token, '') or (None, '', why). Records in OCC key order, like nlohmann's sorted object."""
    try:
        j = json.loads(body)
    except ValueError:
        j = None
    if not isinstance(j, dict):
        return None, '', 'option snapshots: not a JSON object'
    t = _field(j, 'next_page_token')
    token = t if isinstance(t, str) else ''
    snaps = _field(j, 'snapshots')
    out = []
    if not isinstance(snaps, dict):
        return out, token, ''
    for key in sorted(snaps):
        occ, _ = parse_occ(key)
        if occ is None:
            continue
        s = snaps[key]
        q, tr, bar = _field(s, 'latestQuote'), _field(s, 'latestTrade'), _field(s, 'dailyBar')
        r = MarketRecord(ts=now, kind=OPTION, contract=occ, underlying=default_contract(occ).underlying,
                         quote_ts=quote_time(q, 't', now))
        r.bid, r.ask = _px(q, 'bp'), _px(q, 'ap')
        if r.bid > 0 and r.ask > 0 and r.bid > r.ask:
            r.bid, r.ask = r.ask, r.bid
        r.bid_size, r.ask_size = _num(q, 'bs'), _num(q, 'as')
        r.last, r.last_size = _px(tr, 'p'), _num(tr, 's')
        r.volume = _num(bar, 'v', 0)
        r.aggressor = aggressor_side(r.last, r.bid, r.ask)
        out.append(r)
    return out, token, ''


def parse_stock_snapshot(body, ticker, now):
    """(MarketRecord, '') or (None, why)."""
    try:
        j = json.loads(body)
    except ValueError:
        j = None
    if not isinstance(j, dict):
        return None, 'stock snapshot: not a JSON object'
    r = MarketRecord(ts=now, kind=UNDERLYING, underlying=ticker)
    q = _field(j, 'latestQuote')
    r.bid, r.ask = _px(q, 'bp'), _px(q, 'ap')
    r.last = _px(_field(j, 'latestTrade'), 'p')
    # The price is the last trade, checked by the quote: as fresh as the newer of the two
    r.quote_ts = max(quote_time(q, 't', now), quote_time(_field(j, 'latestTrade'), 't', now))
    if r.last == 0 and r.bid > 0 and r.ask > 0:
        r.last = (r.bid + r.ask) // 2
    if r.last == 0:
        return None, 'stock snapshot: no price for ' + ticker
    return r, ''


def strike_window(spot, pct):
    """(lower, upper) strike bounds, rounded outward to the cent; (0, 0) when there is no window."""
    if not (spot > 0) or not (pct > 0) or not math.isfinite(spot) or not math.isfinite(pct):
        return 0.0, 0.0
    lo = math.floor(spot * (1.0 - pct / 100.0) * 100.0) / 100.0
    hi = math.ceil(spot * (1.0 + pct / 100.0) * 100.0) / 100.0
    return (lo if lo > 0 else 0.0), hi
