# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Live paper trading data: Alpaca's option and stock snapshots polled every few seconds (port of
cpp/src/marketdata/alpaca AlpacaLiveSource), with ooa_prod's rules for few calls and no duplicate feeds:

  - underlying prices from OSA's live minute bars when OSA streams the name (osa_bars_dir), else one batched stock
    snapshot call per stock_batch names (each name on its own when the batch is refused);
  - option snapshots only within +/- strike_pct of the price, widened to every strike the cores hold;
  - names other programs requested (requests/*.txt) polled every request_poll_seconds, with every strike;
  - every complete poll written to the shared options feed (<shared_dir>/<day>/<SYM>.json, latest.json).

    AlpacaLiveSource(cfg, get, clock)   get(url, headers) -> (status, body, why); clock() -> Timestamp (ns)
    https_get(timeout)                  the real HTTP client (urllib, the system CA bundle)
"""
import json
import math
import os
import threading
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from typing import List

from ..agents import njson
from ..core.calendar import add_days, date_text, eastern_iso, utc_to_eastern_date
from ..core.money import llround
from ..core.types import K_NS_PER_SECOND, K_PRICE_SCALE
from .alpaca_parse import parse_option_snapshots, parse_stock_snapshot, strike_window
from .records import MarketRecord, UNDERLYING


@dataclass
class AlpacaConfig:
    underlyings: List[str] = field(default_factory=list)
    feed: str = 'indicative'
    max_days: int = 30
    poll_seconds: int = 15
    max_polls: int = 0
    max_pages: int = 10
    key_env: str = 'APCA_API_KEY_ID'
    secret_env: str = 'APCA_API_SECRET_KEY'
    osa_bars_dir: str = ''
    bar_max_age_sec: int = 180
    shared_dir: str = ''
    shared_keep_days: int = 5
    strike_pct: float = 15.0
    stock_batch: int = 100
    request_poll_seconds: int = 240
    request_strike_pct: float = 0.0


def _env(name):
    return os.environ.get(name, '').rstrip(' \n\r\t')


def alpaca_keys_present(cfg):
    return bool(_env(cfg.key_env)) and bool(_env(cfg.secret_env))


def url_part(s):
    out = []
    for b in s.encode('utf-8', 'surrogateescape'):
        c = chr(b)
        out.append(c if (c.isascii() and c.isalnum()) or c in '-_.' else '%%%02X' % b)
    return ''.join(out)


def https_get(timeout_sec=10):
    def get(url, headers):
        req = urllib.request.Request(url, headers=dict(headers + [('Accept', 'application/json')]))
        try:
            with urllib.request.urlopen(req, timeout=timeout_sec) as r:
                return r.status, r.read().decode('utf-8', 'replace'), ''
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode('utf-8', 'replace'), ''
        except (urllib.error.URLError, OSError) as e:
            return 0, '', str(getattr(e, 'reason', e))
    return get


def _c_round_cents(x, up):
    return (math.ceil(x * 100.0) if up else math.floor(x * 100.0)) / 100.0


class AlpacaLiveSource:
    def __init__(self, cfg, get, clock):
        self.cfg, self.get, self.clock = cfg, get, clock
        self.key, self.secret = _env(cfg.key_env), _env(cfg.secret_env)
        self.error = ''
        self._oi_mu = threading.Lock()
        self._mu = threading.Condition()
        self.oi, self.keep_strikes, self.requested = {}, {}, set()
        self.requested_polled = {}
        self.skipped_requested = 0
        self.bars_day, self.bars_offset, self.bars = '', 0, {}
        self.bars_read_at = None
        self.prices_from_osa = 0
        self.stock_calls = self.option_calls = 0
        self.shared_latest, self.shared_day = {}, ''
        self.recorder = None
        self.inbox = []
        self.stopping = self.done = False
        self.polls = self.errors = 0
        self.last_error = ''
        self.last_ts = 0
        self._thread = None

    def describe(self):
        return 'alpaca:' + self.cfg.feed

    def set_open_interest(self, oi):
        with self._oi_mu:
            self.oi = dict(oi)

    def set_keep_strikes(self, keep):
        with self._oi_mu:
            self.keep_strikes = dict(keep)

    def set_requested(self, r):
        with self._oi_mu:
            self.requested = set(r)

    def set_underlyings(self, u):
        with self._mu:
            self.cfg.underlyings = list(u)

    def underlyings(self):
        with self._mu:
            return list(self.cfg.underlyings)

    def redact(self, s):
        for k in (self.key, self.secret):
            if k:
                s = s.replace(k, '<redacted>')
        return s

    def _note(self, why):
        self.errors += 1
        with self._mu:
            self.last_error = self.redact(why)

    def osa_price(self, u, now):
        """The latest OSA minute bar close of u (a MarketRecord), or None."""
        if not self.cfg.osa_bars_dir:
            return None
        day = date_text(utc_to_eastern_date(now)[0])
        if day != self.bars_day:
            self.bars_day, self.bars_offset, self.bars = day, 0, {}
        path = os.path.join(self.cfg.osa_bars_dir, day, 'bars.jsonl')
        if now == self.bars_read_at:   # read once a poll, not once an underlying
            path = None
        self.bars_read_at = now
        try:
            if path is None:
                raise OSError('read this poll')
            with open(path, 'rb') as f:
                f.seek(0, 2)
                size = f.tell()
                if size < self.bars_offset:
                    self.bars_offset = 0   # the file was replaced
                if size > self.bars_offset:
                    f.seek(self.bars_offset)
                    chunk = f.read(size - self.bars_offset)
                    end = chunk.rfind(b'\n')
                    if end >= 0:
                        self.bars_offset += end + 1
                        for line in chunk[:end].split(b'\n'):
                            j = njson.parse(line.decode('utf-8', 'surrogateescape'))
                            if not isinstance(j, dict) or njson.value(j, 'k', '') != 'm' or 's' not in j or 'c' not in j \
                                    or not njson.is_num(j['c']):
                                continue
                            ts = njson.value(j, 'ts', 0)
                            if not isinstance(j['s'], str):
                                raise TypeError('type must be string')
                            b = self.bars.get(j['s'], (0, 0.0))
                            if ts >= b[0]:
                                self.bars[j['s']] = (ts, float(j['c']))
        except OSError:
            pass
        b = self.bars.get(u)
        if b is None:
            return None
        now_s = now // K_NS_PER_SECOND
        if now_s - (b[0] + 60) > self.cfg.bar_max_age_sec or b[1] <= 0:   # a minute bar is complete 60 s after its start
            return None
        self.prices_from_osa += 1
        return MarketRecord(ts=now, kind=UNDERLYING, underlying=u, last=llround(b[1] * K_PRICE_SCALE))

    def share(self, u, now, snapshots, pages, spot, window, pct, requested):
        d = utc_to_eastern_date(now)[0]
        day = date_text(d)
        ddir = os.path.join(self.cfg.shared_dir, day)
        os.makedirs(ddir, exist_ok=True)
        if day != self.shared_day:   # a new day: remove the old day folders
            self.shared_day = day
            oldest = date_text(add_days(d, -self.cfg.shared_keep_days))
            try:
                for n in os.listdir(self.cfg.shared_dir):
                    p = os.path.join(self.cfg.shared_dir, n)
                    if os.path.isdir(p) and len(n) == 10 and n[4] == '-' and n.encode() < oldest.encode():
                        import shutil
                        shutil.rmtree(p, ignore_errors=True)
            except OSError:
                pass
        epoch = now // K_NS_PER_SECOND
        windowed = window[1] > 0
        doc = {'schema': 'ooa_shared_options/1', 'underlying': u, 'epoch': epoch, 'time': eastern_iso(now), 'feed': self.cfg.feed,
               'expiration_date_lte': date_text(add_days(d, self.cfg.max_days)), 'pages': pages, 'contracts': len(snapshots),
               'strike_pct': float(pct) if windowed else None, 'cycle': 'request' if requested else 'core',
               'underlying_price': float(spot) if spot > 0 else None,
               'strike_price_gte': float(window[0]) if windowed else None, 'strike_price_lte': float(window[1]) if windowed else None,
               'snapshots': snapshots}

        def write(dest, text):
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
        write(os.path.join(ddir, u + '.json'), njson.dump(doc))
        self.shared_latest[u] = epoch

    def share_latest(self, now):
        """latest.json (each underlying's last write) once a poll, after every underlying's file."""
        latest = {'schema': 'ooa_shared_options_latest/1', 'day': date_text(utc_to_eastern_date(now)[0]),
                  'poll_seconds': self.cfg.poll_seconds, 'underlyings': dict(self.shared_latest)}
        dest = os.path.join(self.cfg.shared_dir, 'latest.json')
        tmp = dest + '.tmp%d' % os.getpid()
        try:
            with open(tmp, 'w') as o:
                o.write(njson.dump(latest, 1))
            os.replace(tmp, dest)
        except OSError:
            try:
                os.remove(tmp)
            except OSError:
                pass

    def poll_once(self):
        out = []
        headers = [('APCA-API-KEY-ID', self.key), ('APCA-API-SECRET-KEY', self.secret)]
        now = self.clock()
        if now <= self.last_ts:
            now = self.last_ts + 1   # strictly increasing record times
        self.last_ts = now
        today = utc_to_eastern_date(now)[0]
        lte = date_text(add_days(today, self.cfg.max_days))
        with self._oi_mu:
            req = set(self.requested)
        now_s = now // K_NS_PER_SECOND
        us, req_now = [], set()
        for u in self.underlyings():
            if u in req:
                t = self.requested_polled.get(u)
                if t is not None and now_s - t < self.cfg.request_poll_seconds:
                    self.skipped_requested += 1
                    continue
                self.requested_polled[u] = now_s
                req_now.add(u)
            us.append(u)
        for k in [k for k in self.requested_polled if k not in req]:
            del self.requested_polled[k]
        price, fallback = {}, []
        for u in us:
            ur = self.osa_price(u, now)
            if ur is not None:
                price[u] = ur
            elif u not in fallback:
                fallback.append(u)

        def one_stock(u):
            self.stock_calls += 1
            st, body, why = self.get('https://data.alpaca.markets/v2/stocks/' + url_part(u) + '/snapshot', headers)
            ur, perr = parse_stock_snapshot(body, u, now) if st == 200 else (None, '')
            if ur is not None:
                price[u] = ur
            else:
                self._note('%s stock snapshot: %s%s' % (u, 'HTTP %d' % st if st else why, ' ' + perr if perr else ''))
        batch = max(1, self.cfg.stock_batch)
        for i in range(0, len(fallback), batch):
            chunk = fallback[i:i + batch]
            if len(chunk) == 1:
                one_stock(chunk[0])
                continue
            self.stock_calls += 1
            st, body, why = self.get('https://data.alpaca.markets/v2/stocks/snapshots?symbols=' + ','.join(url_part(s) for s in chunk), headers)
            doc = njson.parse(body) if st == 200 else None
            if st != 200 or not isinstance(doc, dict):
                self._note('stock snapshots (%d names): %s; asking each name' % (len(chunk), 'HTTP %d' % st if st else why))
                for s in chunk:
                    one_stock(s)
                continue
            for s in chunk:
                one = doc.get(s)
                ur, perr = parse_stock_snapshot(njson.dump(one), s, now) if isinstance(one, dict) else (None, '')
                if ur is not None:
                    price[s] = ur
                else:
                    self._note(s + ' stock snapshot: ' + (perr or 'not in the batch answer'))
        shared_any = False
        for u in us:
            spot = 0.0
            if u in price:
                out.append(price[u])
                spot = price[u].last / 10000.0
            requested = u in req_now
            pct = self.cfg.request_strike_pct if requested else self.cfg.strike_pct
            window = strike_window(spot, pct)
            if window[1] > 0:
                with self._oi_mu:
                    k = self.keep_strikes.get(u)
                if k is not None:
                    window = (min(window[0], math.floor(k[0] * 100.0) / 100.0), max(window[1], math.ceil(k[1] * 100.0) / 100.0))
            strikes = '&strike_price_gte=%.2f&strike_price_lte=%.2f' % window if window[1] > 0 else ''
            token, merged, pages, complete = '', {}, 0, False
            for _ in range(self.cfg.max_pages):
                url = ('https://data.alpaca.markets/v1beta1/options/snapshots/' + url_part(u) + '?feed=' + url_part(self.cfg.feed)
                       + '&limit=1000&expiration_date_lte=' + lte + strikes)
                if token:
                    url += '&page_token=' + url_part(token)
                self.option_calls += 1
                st, body, why = self.get(url, headers)
                if st != 200:
                    self._note('%s option snapshots: %s' % (u, 'HTTP %d' % st if st else why))
                    break
                rows, token, perr = parse_option_snapshots(body, now)
                if rows is None:
                    self._note(u + ' ' + perr)
                    break
                if self.cfg.shared_dir:
                    doc = njson.parse(body)
                    if isinstance(doc, dict) and isinstance(doc.get('snapshots'), dict):
                        merged.update(doc['snapshots'])
                    pages += 1
                    if not token:
                        complete = True
                for r in rows:
                    with self._oi_mu:
                        v = self.oi.get(r.contract.to_compact())
                    if v is not None:
                        r.open_interest = v
                    out.append(r)
                if not token:
                    break
            if self.cfg.shared_dir and complete:
                self.share(u, now, merged, pages, spot, window, pct, requested)
                shared_any = True
        if shared_any:
            self.share_latest(now)
        self.polls += 1
        return out

    # ---- the poller thread and the source ----
    def _loop(self):
        while not self.stopping:
            rows = self.poll_once()
            with self._mu:
                for r in rows:
                    if self.recorder:
                        self.recorder(r)
                    self.inbox.append(r)
                self._mu.notify_all()
            if self.cfg.max_polls > 0 and self.polls >= self.cfg.max_polls:
                break
            with self._mu:
                self._mu.wait_for(lambda: self.stopping, timeout=self.cfg.poll_seconds)
        with self._mu:
            self.done = True
            self._mu.notify_all()

    def start(self):
        if not self.key or not self.secret:
            self.error = 'Alpaca keys not set (%s / %s)' % (self.cfg.key_env, self.cfg.secret_env)
            self.done = True
            return
        self._thread = threading.Thread(target=self._loop, daemon=True)
        self._thread.start()

    def stop(self):
        with self._mu:
            self.stopping = True
            self._mu.notify_all()

    def next(self):
        with self._mu:
            self._mu.wait_for(lambda: self.inbox or self.done or (self.stopping and self._thread is None))
            return self.inbox.pop(0) if self.inbox else None
