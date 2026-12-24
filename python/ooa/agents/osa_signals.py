# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OSA's stock data for the AI trader (ooa_prod cpp/src/agents/osa_signals.cpp; 12/06/2026, the owner: "OSA and OOA
need to work together as options chains is a lead indicator for trading stocks and stock prices are a leading indicator
for trading options"). No market data calls: OSA's files only.

  read_osa_feed     OSA's market feed ($OSA_DATA/market/feed/<day>/bars.jsonl): a year of daily bars and the 5 minute
                    bars with extended hours of the symbols asked for, from the newest day folder up to the trader's
                    day, bars up to its clock only
  feed_history      the daily history from the feed's bars (for a name OSA keeps no all_stocks bars for: SPY, QQQ)
  feed_intraday     today's session from the 5 minute bars
  feed_technicals   the personal checklist (EMA9, EMA20, SMA50, SMA200, VWAP, SAR, MACD) on 5m / 15m / 60m / daily bars
  osa_inputs, short_interest   OSA's profile table ($OSA_DATA/market/inputs/inputs.json)
  flow_side         an underlying's option volume split by each contract's last trade against its quote
  publish_osa_watch the cores' underlyings to $OSA_DATA/market/inputs/extra_symbols.txt (live host only)
All are empty / None standalone (OOA_STANDALONE=1) or when OSA has nothing for the name.
"""
import os
from dataclasses import dataclass, field

from ..core.calendar import date_text, eastern_iso, utc_to_eastern_date
from ..core.occ import OptionRight
from ..core.types import K_NS_PER_SECOND
from . import njson

_KEY = '"s": "'


def _standalone():
    return os.environ.get('OOA_STANDALONE') == '1'


def _r2(v):
    return njson.c_round(v * 100) / 100


def _r1(v):
    return njson.c_round(v * 10) / 10


def _number(j, k):
    v = j.get(k)
    return float(v) if njson.is_num(v) else None


@dataclass
class OsaFeedBar:
    o: float = 0.0
    h: float = 0.0
    l: float = 0.0   # noqa: E741
    c: float = 0.0
    v: float = 0.0


@dataclass
class OsaFeedSymbol:
    daily: dict = field(default_factory=dict)     # date -> OsaFeedBar, days before the trader's day only
    minutes: dict = field(default_factory=dict)   # bar start (UTC seconds) -> OsaFeedBar, up to the trader's clock


def osa_data_dir():
    od = os.environ.get('OSA_DATA') or ''
    return od if od else os.environ.get('HOME', '') + '/osa_data'


def _line_symbol(line):
    p = line.find(_KEY)
    if p < 0:
        return ''
    p += len(_KEY)
    e = line.find('"', p)
    return '' if e < 0 else line[p:e]


def read_osa_feed(symbols, now):
    out = {}
    if _standalone() or not symbols:
        return out
    today = date_text(utc_to_eastern_date(now)[0])
    feed = os.path.join(osa_data_dir(), 'market', 'feed')
    day = ''
    try:
        names = os.listdir(feed)
    except OSError:
        names = []
    for n in names:
        if len(n) == 10 and n[4] == '-' and n <= today and n > day and os.path.exists(os.path.join(feed, n, 'bars.jsonl')):
            day = n
    if not day:
        return out
    try:
        text = open(os.path.join(feed, day, 'bars.jsonl'), 'rb').read().decode('utf-8', 'replace')
    except OSError:
        return out
    lines = text.split('\n')
    if lines and lines[-1] == '':
        lines.pop()
    for line in lines:
        s = _line_symbol(line)
        if not s or s not in symbols:
            continue
        j = njson.parse(line)
        if not isinstance(j, dict) or not isinstance(j.get('k'), str):
            continue
        vals = [_number(j, k) for k in ('o', 'h', 'l', 'c', 'v')]
        if any(v is None for v in vals):
            continue
        b = OsaFeedBar(*vals)
        if j['k'] == 'd':
            d = j.get('d')
            if not isinstance(d, str):
                continue
            if d < today:
                out.setdefault(s, OsaFeedSymbol()).daily[d] = b
        elif j['k'] == 'm':
            ts = j.get('ts')
            if not njson.is_int(ts):
                continue
            if ts * K_NS_PER_SECOND <= now:
                out.setdefault(s, OsaFeedSymbol()).minutes[ts] = b
    return out


def _history_of(dates, bars):
    n = len(bars)
    close = bars[-1].c
    out = {'date': dates[-1], 'close': _r2(close), 'source': 'OSA market feed daily bars'}
    for k in (5, 10, 20, 60):
        key = 'change_%dd_pct' % k
        if n > k:
            then = bars[n - 1 - k].c
            out[key] = _r2((close / then - 1) * 100) if then > 0 else None
        else:
            out[key] = None
    streak = 0
    for i in range(n - 1, 0, -1):
        c, p = bars[i].c, bars[i - 1].c
        d = 1 if c > p else -1 if c < p else 0
        if d == 0 or (streak != 0 and (d > 0) != (streak > 0)):
            break
        streak += d
    out['streak_days'] = streak
    hi, lo = -1e300, 1e300
    for i in range(n - 20 if n > 20 else 0, n):
        hi = max(hi, bars[i].h)
        lo = min(lo, bars[i].l)
    if hi > 0 and lo < 1e300 and lo > 0:
        out['high_20d'] = _r2(hi)
        out['low_20d'] = _r2(lo)
        out['from_high_20d_pct'] = _r2((close / hi - 1) * 100)
        out['from_low_20d_pct'] = _r2((close / lo - 1) * 100)
    if n >= 15:
        gain = loss = 0.0
        for i in range(1, 15):
            d = bars[i].c - bars[i - 1].c
            if d > 0:
                gain += d
            else:
                loss -= d
        gain /= 14
        loss /= 14
        for i in range(15, n):
            d = bars[i].c - bars[i - 1].c
            gain = (gain * 13 + (d if d > 0 else 0)) / 14
            loss = (loss * 13 + (-d if d < 0 else 0)) / 14
        out['rsi_14'] = 100.0 if loss == 0 else _r2(100 - 100 / (1 + gain / loss))
    else:
        out['rsi_14'] = None
    for k in (50, 200):
        if n >= k:
            s = 0.0
            for i in range(n - k, n):
                s += bars[i].c
            out['sma_%d' % k] = _r2(s / k)
        else:
            out['sma_%d' % k] = None
    return out


def feed_history(s):
    if len(s.daily) < 2:
        return None
    keys = sorted(s.daily)[-260:]
    return _history_of(keys, [s.daily[k] for k in keys])


def feed_intraday(s, now):
    today = utc_to_eastern_date(now)[0]
    bars, sods = [], []
    for ts in sorted(s.minutes):
        d, sod = utc_to_eastern_date(ts * K_NS_PER_SECOND)
        if d == today:
            bars.append((ts, s.minutes[ts]))
            sods.append(sod)
    if not bars:
        return None
    last_ts, lastb = bars[-1]
    last_sod = sods[-1]
    last = lastb.c
    out = {'last_bar': eastern_iso(last_ts * K_NS_PER_SECOND), 'last': _r2(last),
           'session': 'pre' if last_sod < 9 * 3600 + 30 * 60 else 'regular' if last_sod < 16 * 3600 else 'post',
           'source': 'OSA market feed 5 minute bars'}
    if s.daily:
        prev = s.daily[max(s.daily)].c
        out['prev_close'] = _r2(prev)
        out['change_today_pct'] = _r2((last / prev - 1) * 100) if prev > 0 else None
    for mins in (30, 60):
        key = 'change_%dm_pct' % mins
        out[key] = None
        for i in range(len(bars) - 1, -1, -1):
            if bars[i][0] <= last_ts - mins * 60:
                then = bars[i][1].c
                if then > 0:
                    out[key] = _r2((last / then - 1) * 100)
                break
    open_, hi, lo, pv, vol = 0.0, -1e300, 1e300, 0.0, 0.0
    for i, (_, b) in enumerate(bars):
        if sods[i] < 9 * 3600 + 30 * 60 or sods[i] >= 16 * 3600:
            continue
        if open_ == 0:
            open_ = b.o
        hi = max(hi, b.h)
        lo = min(lo, b.l)
        pv += (b.h + b.l + b.c) / 3 * b.v
        vol += b.v
    if open_ > 0:
        out['open'] = _r2(open_)
        out['from_open_pct'] = _r2((last / open_ - 1) * 100)
        out['high'] = _r2(hi)
        out['low'] = _r2(lo)
        out['range_position_pct'] = _r1((last - lo) / (hi - lo) * 100) if hi > lo else None
        out['volume'] = int(njson.c_round(vol))
        if vol > 0:
            vwap = pv / vol
            out['vwap'] = _r2(vwap)
            out['vs_vwap_pct'] = _r2((last / vwap - 1) * 100)
    return out


def _ema_of(x, n):
    """An EMA seeded with the simple average of the first n values (None before)."""
    out = [None] * len(x)
    if n == 0 or len(x) < n:
        return out
    s = 0.0
    for v in x[:n]:
        s += v
    e, k = s / n, 2.0 / (n + 1.0)
    out[n - 1] = e
    for i in range(n, len(x)):
        out[i] = e = x[i] * k + e * (1 - k)
    return out


def _sar_of(b):
    """Wilder's parabolic SAR (0.02 step, 0.2 most) at the last bar; None under 5 bars."""
    if len(b) < 5:
        return None
    up = b[1].c >= b[0].c
    sar = min(b[0].l, b[1].l) if up else max(b[0].h, b[1].h)
    ep, af = max(b[0].h, b[1].h) if up else min(b[0].l, b[1].l), 0.02
    for i in range(2, len(b)):
        sar += af * (ep - sar)
        if up:
            sar = min(sar, b[i - 1].l, b[i - 2].l)
            if b[i].l < sar:
                up, sar, ep, af = False, ep, b[i].l, 0.02
            elif b[i].h > ep:
                ep, af = b[i].h, min(0.2, af + 0.02)
        else:
            sar = max(sar, b[i - 1].h, b[i - 2].h)
            if b[i].h > sar:
                up, sar, ep, af = True, ep, b[i].h, 0.02
            elif b[i].l < ep:
                ep, af = b[i].l, min(0.2, af + 0.02)
    return sar


def _tf_checklist(b, vwap):
    out = {'bars': len(b)}
    if not b:
        out.update(state='no_data', bull=0, of=0)
        return out
    c = [x.c for x in b]
    last = c[-1]
    out['close'] = _r2(last)
    checks = {}

    def put(name, v):
        if v is not None:
            out[name] = _r2(v)
            checks[name] = last > v

    def sma(n):
        if len(c) < n:
            return None
        s = 0.0
        for v in c[-n:]:
            s += v
        return s / n
    put('ema9', _ema_of(c, 9)[-1])
    put('ema20', _ema_of(c, 20)[-1])
    put('sma50', sma(50))
    put('sma200', sma(200))
    if vwap > 0:
        put('vwap', vwap)
    put('sar', _sar_of(b))
    if len(c) >= 34:   # MACD 12 / 26 / 9
        e12, e26 = _ema_of(c, 12), _ema_of(c, 26)
        m = [e12[i] - e26[i] for i in range(25, len(c))]
        hist = m[-1] - _ema_of(m, 9)[-1]
        out['macd'] = njson.c_round(m[-1] * 1e4) / 1e4
        out['macd_hist'] = njson.c_round(hist * 1e4) / 1e4
        checks['macd'] = hist > 0
    bull, of = sum(checks.values()), len(checks)
    out['checks'] = checks
    out['bull'] = bull
    out['of'] = of
    out['state'] = 'no_data' if of < 3 else 'bull' if bull * 3 >= of * 2 else 'bear' if bull * 3 <= of else 'mixed'
    return out


def _group_bars(b, secs):
    """b: [(start, OsaFeedBar)]; the bars of each secs seconds as one."""
    out = []
    for t, x in b:
        k = t // secs * secs
        if not out or out[-1][0] != k:
            out.append((k, OsaFeedBar(x.o, x.h, x.l, x.c, x.v)))
        else:
            o = out[-1][1]
            o.h, o.l, o.c, o.v = max(o.h, x.h), min(o.l, x.l), x.c, o.v + x.v
    return [x for _, x in out]


def feed_technicals(s, now):
    today = utc_to_eastern_date(now)[0]
    timed = []
    pv, vol, rh, rl, ro = 0.0, 0.0, -1e300, 1e300, 0.0
    for ts in sorted(s.minutes):
        d, sod = utc_to_eastern_date(ts * K_NS_PER_SECOND)
        if d != today:
            continue
        x = s.minutes[ts]
        timed.append((ts, x))
        if 9 * 3600 + 30 * 60 <= sod < 16 * 3600:
            if ro == 0:
                ro = x.o
            rh, rl = max(rh, x.h), min(rl, x.l)
            pv += (x.h + x.l + x.c) / 3 * x.v
            vol += x.v
    m5 = [x for _, x in timed]
    if not m5 and not s.daily:
        return None
    vwap = pv / vol if vol > 0 else 0.0
    out = {'source': 'OSA market feed bars: the personal checklist (EMA9, EMA20, SMA50, SMA200, VWAP, SAR, MACD)'}
    f5 = _tf_checklist(m5, vwap)
    if len(m5) >= 2:
        f5.update(last_low=_r2(m5[-1].l), prev_low=_r2(m5[-2].l), last_high=_r2(m5[-1].h), prev_high=_r2(m5[-2].h))
    out['5m'] = f5
    out['15m'] = _tf_checklist(_group_bars(timed, 900), vwap)
    out['60m'] = _tf_checklist(_group_bars(timed, 3600), vwap)
    d = [s.daily[k] for k in sorted(s.daily)[-260:]]
    if ro > 0:
        d.append(OsaFeedBar(ro, rh, rl, m5[-1].c, vol))   # today so far
    fd = _tf_checklist(d, 0)
    if len(d) >= 15:   # the average true range of the last 14 days, percent of the price
        tr = 0.0
        for i in range(len(d) - 14, len(d)):
            tr += max(d[i].h - d[i].l, abs(d[i].h - d[i - 1].c), abs(d[i].l - d[i - 1].c))
        if d[-1].c > 0:
            fd['atr14_pct'] = _r2(tr / 14 / d[-1].c * 100)
    out['daily'] = fd
    if vwap > 0:
        out['vwap'], out['session_high'], out['session_low'] = _r2(vwap), _r2(rh), _r2(rl)
    return out


def osa_inputs():
    if _standalone():
        return None
    try:
        text = open(os.path.join(osa_data_dir(), 'market', 'inputs', 'inputs.json'), 'rb').read().decode('utf-8', 'replace')
    except OSError:
        return None
    j = njson.parse(text)
    return j if isinstance(j, dict) else None


def short_interest(inputs, sym):
    if not isinstance(inputs, dict) or not isinstance(inputs.get('symbols'), dict):
        return None
    it = inputs['symbols'].get(sym)
    if not isinstance(it, dict):
        return None
    pct, ratio, fl = _number(it, 'shortPercentOfFloat'), _number(it, 'shortRatio'), _number(it, 'floatShares')
    if pct is None and ratio is None:
        return None
    out = {'short_pct_of_float': _r2(pct * 100) if pct is not None else None,
           'days_to_cover': _r2(ratio) if ratio is not None else None,
           'source': "OSA inputs: Yahoo's short interest (reported twice a month)"}
    if fl is not None:
        out['float_shares'] = int(njson.c_round(fl))
    if isinstance(inputs.get('updated'), str):
        out['as_of'] = inputs['updated']
    return out


def flow_side(qs):
    v = [[0, 0, 0, 0], [0, 0, 0, 0]]   # [call, put][at_ask, at_bid, between, unknown]
    for q in qs:
        if q.volume <= 0:
            continue
        side = 3
        if q.last > 0 and (q.bid > 0 or q.ask > 0):
            side = 0 if q.ask > 0 and q.last >= q.ask else 1 if q.bid > 0 and q.last <= q.bid else 2
        v[0 if q.contract.right == OptionRight.CALL else 1][side] += q.volume
    out, tags = {}, []
    for r, n in enumerate(('call', 'put')):
        out[n + '_volume_at_ask'] = v[r][0]
        out[n + '_volume_at_bid'] = v[r][1]
        out[n + '_volume_between'] = v[r][2]
        out[n + '_volume_unknown'] = v[r][3]
        sided = v[r][0] + v[r][1]
        out[n + 's_bought_pct'] = _r1(100.0 * float(v[r][0]) / float(sided)) if sided > 0 else None
        if v[r][0] >= 200 and v[r][0] >= 2 * v[r][1]:
            tags.append(n + '_buying')
        if v[r][1] >= 200 and v[r][1] >= 2 * v[r][0]:
            tags.append(n + '_selling')
    out['tags'] = tags
    out['method'] = ("each contract's volume today by its last trade against its quote: at or over the ask bought, at or "
                     "under the bid sold (covered calls and other premium selling); a proxy")
    return out


def publish_osa_watch(underlyings):
    """False when nothing was written (standalone, no OSA market folder, unchanged). Only where OSA_DATA is set: ooa_prod's
    host owns the list in the default folder, and this version never writes the live data on its own."""
    if _standalone() or not os.environ.get('OSA_DATA'):
        return False
    d = os.path.join(osa_data_dir(), 'market', 'inputs')
    if not os.path.isdir(d):
        return False
    text = ("# OOA's watch list (the model cores' underlyings), written by the OOA cores host; OSA's market feed\n"
            "# follows these too (bars, profile, short interest) for the AI options traders\n")
    for s in sorted(set(underlyings)):
        text += s + '\n'
    f = os.path.join(d, 'extra_symbols.txt')
    try:
        if open(f).read() == text:
            return False
    except OSError:
        pass
    tmp = os.path.join(d, 'extra_symbols.txt.ooa_tmp')
    try:
        with open(tmp, 'w') as o:
            o.write(text)
        os.replace(tmp, f)
    except OSError:
        return False
    return True

