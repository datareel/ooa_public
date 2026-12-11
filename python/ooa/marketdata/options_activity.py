# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Unusual options activity for OSA (port of cpp/src/marketdata/options_activity): every polled ticker's call / put
volume, near-expiry and OTM volume, the contracts trading unusually (volume over open interest, heavy volume, a
5 minute burst) and flags (heavy_call_volume, call_buying_at_ask, otm_call_buying, ...), written beside the shared
options feed: activity/<day>/<SYM>.json and activity_latest.json."""
import os
import threading

from ..agents import njson
from ..core.calendar import date_text, days_from_civil, eastern_iso, utc_to_eastern_date
from ..core.cxxsort import cxx_sort
from ..core.occ import OptionRight
from ..core.types import K_NS_PER_SECOND
from .records import UNDERLYING


class ActivityTracker:
    def __init__(self):
        self._mu = threading.Lock()
        self.by_ticker = {}    # ticker -> compact OCC -> [last record, [(ts, volume)]]
        self.spot = {}
        self.day = ''
        self.last_record = self.last_written = 0

    def observe(self, r):
        with self._mu:
            day = date_text(utc_to_eastern_date(r.ts)[0])
            if day != self.day:   # a new trading day: volumes start again
                self.day = day
                self.by_ticker, self.spot = {}, {}
            self.last_record = max(self.last_record, r.ts)
            if r.kind == UNDERLYING:
                if r.last > 0:
                    self.spot[r.underlying] = r.last / 1e4
                return
            c = self.by_ticker.setdefault(r.underlying, {}).setdefault(r.contract.to_compact(), [None, []])
            c[0] = r
            if r.volume >= 0:
                c[1].append((r.ts, r.volume))
                while c[1] and r.ts - c[1][0][0] > 600 * K_NS_PER_SECOND:
                    c[1].pop(0)

    def snapshot(self, now):
        with self._mu:
            out = {}
            today = days_from_civil(utc_to_eastern_date(now)[0])
            for sym in sorted(self.by_ticker, key=lambda s: s.encode()):
                contracts = self.by_ticker[sym]
                spot = self.spot.get(sym, 0)
                keys = sorted(contracts, key=lambda s: s.encode())
                vols = sorted(contracts[k][0].volume for k in keys if contracts[k][0].volume > 0)
                median = vols[len(vols) // 2] if vols else 0
                cv = pv = near_c = near_p = otm_c = otm_p = 0
                un_call = un_call_ask = un_put = un_put_ask = otm_c_ask = over_oi = 0
                unusual = []
                for key in keys:
                    r, hist = contracts[key]
                    v = max(r.volume, 0)
                    call = r.contract.right == OptionRight.CALL
                    k = r.contract.strike_milli / 1000.0
                    days = days_from_civil(r.contract.expiry) - today
                    otm = spot > 0 and (k > spot if call else k < spot)
                    if call:
                        cv += v
                    else:
                        pv += v
                    if days <= 7:
                        if call:
                            near_c += v
                        else:
                            near_p += v
                    if otm:
                        if call:
                            otm_c += v
                        else:
                            otm_p += v
                    if call and otm and r.aggressor == 'B':
                        otm_c_ask += v
                    burst = 0
                    for ts, hv in hist:
                        if r.ts - ts <= 300 * K_NS_PER_SECOND:
                            burst = v - hv
                            break
                    why = []
                    if v >= 100 and r.open_interest > 0 and v > r.open_interest:
                        why.append('volume_over_open_interest')
                    if v >= 500 and median > 0 and v >= 5 * median:
                        why.append('heavy_volume')
                    if v >= 100 and burst >= 200:
                        why.append('burst')
                    if not why:
                        continue
                    if 'volume_over_open_interest' in why:
                        over_oi += 1
                    if call:
                        un_call += v
                        if r.aggressor == 'B':
                            un_call_ask += v
                    else:
                        un_put += v
                        if r.aggressor == 'B':
                            un_put_ask += v
                    u = {'contract': key, 'right': 'C' if call else 'P', 'strike': k, 'expiry': date_text(r.contract.expiry), 'days': days,
                         'volume': v, 'volume_5m': burst, 'open_interest': r.open_interest, 'last': r.last / 1e4, 'last_size': r.last_size,
                         'bid': r.bid / 1e4, 'ask': r.ask / 1e4,
                         'side': {'B': 'at_ask', 'S': 'at_bid', 'M': 'between'}.get(r.aggressor, 'unknown'), 'why': why}
                    if spot > 0:
                        u['moneyness_pct'] = njson.c_round((k / spot - 1) * 1000) / 10
                    unusual.append(u)
                cxx_sort(unusual, lambda a, b: a['volume'] > b['volume'])
                del unusual[25:]
                flags = []
                if cv >= 500 and cv >= 3 * max(pv, 1):
                    flags.append('heavy_call_volume')
                if pv >= 500 and pv >= 3 * max(cv, 1):
                    flags.append('heavy_put_volume')
                if un_call >= 500 and 2 * un_call_ask > un_call:
                    flags.append('call_buying_at_ask')
                if un_put >= 500 and 2 * un_put_ask > un_put:
                    flags.append('put_buying_at_ask')
                if cv >= 500 and 10 * otm_c >= 6 * cv and 2 * otm_c_ask > otm_c:
                    flags.append('otm_call_buying')
                if near_c >= 300 and near_c >= 3 * max(near_p, 1):
                    flags.append('near_expiry_calls')
                if near_p >= 300 and near_p >= 3 * max(near_c, 1):
                    flags.append('near_expiry_puts')
                if over_oi > 0:
                    flags.append('volume_over_open_interest')
                out[sym] = {'ticker': sym, 'spot': float(spot), 'call_volume': cv, 'put_volume': pv,
                            'call_put_ratio': njson.c_round(100.0 * cv / pv) / 100 if pv > 0 else (99.0 if cv > 0 else 0.0),
                            'near_call_volume': near_c, 'near_put_volume': near_p, 'otm_call_volume': otm_c, 'otm_put_volume': otm_p,
                            'unusual_call_volume': un_call, 'unusual_call_at_ask': un_call_ask, 'unusual_put_volume': un_put,
                            'unusual_put_at_ask': un_put_ask, 'unusual_contracts': len(unusual), 'flags': flags, 'unusual': unusual}
            return out

    def write(self, d, now):
        with self._mu:
            if self.last_record <= self.last_written:
                return False
            self.last_written = self.last_record
        alls = self.snapshot(now)
        day = date_text(utc_to_eastern_date(now)[0])
        ddir = os.path.join(d, 'activity', day)
        os.makedirs(ddir, exist_ok=True)

        def put(dest, text):
            tmp = dest + '.tmp%d' % os.getpid()
            try:
                with open(tmp, 'w') as o:
                    o.write(text)
                os.replace(tmp, dest)
            except OSError:
                try:
                    os.remove(tmp)
                except OSError:
                    pass
        epoch = now // K_NS_PER_SECOND
        latest = {'schema': 'ooa_options_activity_latest/1', 'day': day, 'epoch': epoch, 'time': eastern_iso(now),
                  'notice': 'Rules based reads of public option quotes, not advice', 'tickers': []}
        order = []
        for sym in sorted(alls, key=lambda s: s.encode()):
            doc = dict(alls[sym])
            doc['schema'], doc['epoch'], doc['time'] = 'ooa_options_activity/1', epoch, eastern_iso(now)
            put(os.path.join(ddir, sym + '.json'), njson.dump(doc, 1))
            order.append((len(doc['flags']) * 1000 + doc['unusual_contracts'], sym))
        cxx_sort(order, lambda a, b: a[0] > b[0])
        for _, sym in order:
            s = dict(alls[sym])
            s.pop('unusual', None)
            latest['tickers'].append(s)
        put(os.path.join(d, 'activity_latest.json'), njson.dump(latest, 1))
        return True
