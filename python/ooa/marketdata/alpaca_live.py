# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Live paper trading data: Alpaca's option and stock snapshots polled every few seconds (port of
cpp/src/marketdata/alpaca AlpacaLiveSource), with ooa_prod's rules for few calls and no duplicate feeds:

  - underlying prices from OSA's live bars when OSA streams the name (osa_bars_dir), else one batched stock
    snapshot call per stock_batch names (each name on its own when the batch is refused);
  - option snapshots only within +/- strike_pct of the price, widened to every strike the cores hold;
  - names other programs requested (requests/*.txt) polled every request_poll_seconds, with every strike;
  - every complete poll written to the shared options feed (<shared_dir>/<day>/<SYM>.json, latest.json);
  - quote_ts is the exchange's own time of the quote (latestQuote.t), so a frozen feed that keeps answering is seen as
    old; a poll ends with a repeat of its first core name's price, marked POLL_COMPLETE: the traders decide on it;
  - the cores' far chains (FarRange) have their own requests after every common poll, on their own thread.

    AlpacaLiveSource(cfg, get, clock)   get(url, headers) -> (status, body, why); clock() -> Timestamp (ns)
    https_get(timeout)                  the real HTTP client (urllib, the system CA bundle)
"""
import json
import math
import os
import threading
import urllib.error
import urllib.request
from dataclasses import dataclass, field, replace
from typing import List

from ..agents import njson
from ..core.calendar import add_days, date_text, eastern_iso, utc_to_eastern_date
from ..core.event_queue import POLL_COMPLETE, POLL_MORE
from ..core.money import llround
from ..core.types import K_NS_PER_SECOND, K_PRICE_SCALE
from ..keys.key_source import secret
from .alpaca_parse import parse_option_snapshots, parse_stock_snapshot, strike_window
from .records import MarketRecord, UNDERLYING


@dataclass
class FarRange:
    """A core's far chain (12/23/2026): options further out in time and strike than the common poll, for the cores that
    ask for it (core.json "far_chain"). They have their own request after the common poll, so no other core waits for
    it, and their quotes go to those cores only (MarketRecord.far): never into the shared feed or the activity flags."""
    right: str = 'P'          # 'P', 'C' or 'B' (both)
    min_days: int = 30        # expirations, days from today
    max_days: int = 180
    min_otm_pct: float = 5.0  # out of the money, percent of the underlying's price
    max_otm_pct: float = 45.0
    keep_lo: float = 0.0      # strikes held: always inside the request (0: none)
    keep_hi: float = 0.0

    def add(self, o):
        """Widen to the range that holds both."""
        if self.right != o.right:
            self.right = 'B'
        self.min_days, self.max_days = min(self.min_days, o.min_days), max(self.max_days, o.max_days)
        self.min_otm_pct, self.max_otm_pct = min(self.min_otm_pct, o.min_otm_pct), max(self.max_otm_pct, o.max_otm_pct)
        if o.keep_lo > 0:
            self.keep_lo = min(self.keep_lo, o.keep_lo) if self.keep_lo > 0 else o.keep_lo
        self.keep_hi = max(self.keep_hi, o.keep_hi)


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
    # A core's own name with no complete option answer for longer than this gets a notice (take_notices); 0: none
    stale_after_sec: int = 60


def alpaca_keys_present(cfg):
    """True when both keys are in the environment or OOA's encrypted key store (their values are never returned)."""
    return bool(secret(cfg.key_env)[0]) and bool(secret(cfg.secret_env)[0])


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


def alpaca_key_error(key, secret, get):
    """One read only request with these keys (the SPY stock snapshot): '' when Alpaca accepts them, else why not (never
    a key)."""
    if not key or not secret:
        return 'no Alpaca key found'
    code, _, _ = get('https://data.alpaca.markets/v2/stocks/SPY/snapshot?feed=sip',
                     [('APCA-API-KEY-ID', key), ('APCA-API-SECRET-KEY', secret)])
    if code == 200:
        return ''
    return 'Alpaca answered HTTP %d' % code if code else 'no answer from Alpaca'


def _c_round_cents(x, up):
    return (math.ceil(x * 100.0) if up else math.floor(x * 100.0)) / 100.0


@dataclass
class OsaBar:
    """The latest bar of one symbol in OSA's bar feed, and how it was seen."""
    start: int = 0        # the bar's start (Unix seconds)
    close: float = 0.0
    final: bool = False   # "f": 1, the bar is finished
    after: int = 0        # the read before the one that found this line: it was written later (0: first read)
    seen: int = 0         # the read that found it


def osa_bar_interval(steps):
    """The length of the file's bars in seconds, one for the file; steps: {step: how often it was seen} between two
    bars of one symbol, over all symbols (one that trades seldom has gaps: by its own steps its price would look too
    new). The shortest step that is not rare (1 in 20 of the most common one or more), so a stray bar off the grid
    does not count. That step itself must have been seen 20 times, else 0 (not known): the first steps of a day can all
    be gaps, and too long an interval makes a price too new."""
    most = max(steps.values(), default=0)
    for s in sorted(steps):
        if steps[s] * 20 >= most:
            return s if steps[s] >= 20 else 0
    return 0


def osa_bar_price_time(b, interval, now):
    """When the price of OSA's bar was true, never later than it was seen (12/24/2026: OSA V2 writes five minute bars,
    and each was taken for a one minute bar). A finished bar: its end. A bar still forming: the read before the one
    that found its line; at the first read of a file, the bar's start. An interval not known yet (0), or a stray bar
    that does not start on the interval's grid, makes the stamp older, never newer."""
    if interval > 0 and b.start % interval != 0:
        interval = 0
    start = b.start * K_NS_PER_SECOND
    end = start + interval * K_NS_PER_SECOND
    if b.final:
        t = end
    else:
        t = max(start, b.after)
        if interval > 0:
            t = min(t, end)
    return min(t, b.seen, now)


class AlpacaLiveSource:
    def __init__(self, cfg, get, clock):
        self.cfg, self.get, self.clock = cfg, get, clock
        self.key, self.secret = secret(cfg.key_env)[0], secret(cfg.secret_env)[0]
        self.error = ''
        self._oi_mu = threading.Lock()
        self._mu = threading.Condition()
        self.oi, self.keep_strikes, self.requested = {}, {}, set()
        self.requested_polled = {}
        self.skipped_requested = 0
        self.bars_day, self.bars_offset, self.bars = '', 0, {}
        self.bars_read_at = None
        self.bars_checked_at = 0              # the poll time the file was last read to its end (0: not yet)
        self.bars_steps = {}                  # the day file's steps between bars (seconds): how often each was seen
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
        self.far, self.last_spot = {}, {}     # under _oi_mu: the far chains; each name's price at the last common poll
        self.far_calls = 0
        self.handed_ts = 0                    # under _mu: the time of the last common records handed out
        self._far_due = self._far_stop = False
        self._options_ok = {}                 # the poller thread only: name -> [last good poll, noticed]
        self._notices = []
        self._pending_cfg = self._pending_keys = None   # under _mu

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

    def set_far(self, far):
        """The cores' far chains, by underlying; thread safe."""
        with self._oi_mu:
            self.far = dict(far)

    def set_poll_settings(self, cfg):
        """The poll settings while running (12/23/2026): feed, poll_seconds, strike_pct, stale_after_sec and the
        requested names' cycle of `cfg` replace the poller's at the start of its next poll (never inside one)."""
        with self._mu:
            self._pending_cfg = replace(cfg)

    def set_keys(self, key, secret):
        """New keys from the next poll on; the ones in use stay until then (test them first: alpaca_key_error)."""
        with self._mu:
            self._pending_keys = (key, secret)

    def _take_pending(self):
        with self._mu:
            if self._pending_cfg is not None:
                for k in ('feed', 'poll_seconds', 'strike_pct', 'stale_after_sec', 'request_poll_seconds', 'request_strike_pct'):
                    setattr(self.cfg, k, getattr(self._pending_cfg, k))
                self._pending_cfg = None
            if self._pending_keys is not None:
                self.key, self.secret = self._pending_keys
                self._pending_keys = None

    def _feed_health(self, u, now, ok):
        """A core's own name whose option pages keep failing: one notice when its quotes pass stale_after_sec, one when
        they are back (the host prints them)."""
        if self.cfg.stale_after_sec <= 0:
            return
        st = self._options_ok.setdefault(u, [now, False])
        text = ''
        if ok:
            if st[1]:
                text = u + ' option quotes are back (none since ' + eastern_iso(st[0]) + ')'
            self._options_ok[u] = [now, False]
        elif not st[1] and now - st[0] > self.cfg.stale_after_sec * K_NS_PER_SECOND:
            st[1] = True
            text = u + ' option quotes stale since ' + eastern_iso(st[0]) + ': ' + self.last_error
        if text:
            with self._mu:
                self._notices.append(eastern_iso(now) + ' ' + text)

    def take_notices(self):
        """Notices since the last call: a name's option quotes went stale (with the poll error) or came back."""
        with self._mu:
            n, self._notices = self._notices, []
        return n

    def set_underlyings(self, u):
        with self._mu:
            self.cfg.underlyings = list(u)

    def underlyings(self):
        with self._mu:
            return list(self.cfg.underlyings)

    def redact(self, s, used=()):
        for k in (self.key, self.secret) + tuple(used):   # used: keys of a request still out when new ones came
            if k:
                s = s.replace(k, '<redacted>')
        return s

    def _note(self, why):
        self.errors += 1
        with self._mu:
            self.last_error = self.redact(why)

    def osa_price(self, u, now):
        """The latest OSA bar close of u (a MarketRecord), or None."""
        if not self.cfg.osa_bars_dir:
            return None
        day = date_text(utc_to_eastern_date(now)[0])
        if day != self.bars_day:
            self.bars_day, self.bars_offset, self.bars = day, 0, {}
            self.bars_checked_at, self.bars_steps = 0, {}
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
                    self.bars_offset = self.bars_checked_at = 0   # the file was replaced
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
                            b = self.bars.setdefault(j['s'], OsaBar())
                            if ts < b.start:
                                continue
                            # The steps between two bars of one symbol, whole minutes only: osa_bar_interval has
                            # the file's interval
                            step = ts - b.start
                            if b.start > 0 and step > 0 and step % 60 == 0:
                                self.bars_steps[step] = self.bars_steps.get(step, 0) + 1
                            f_ = j.get('f')
                            b.start, b.close = ts, float(j['c'])
                            b.final = f_ is True or (njson.is_num(f_) and f_ != 0)
                            b.after, b.seen = self.bars_checked_at, now
            self.bars_checked_at = now
        except OSError:
            pass
        b = self.bars.get(u)
        if b is None:
            return None
        at = osa_bar_price_time(b, osa_bar_interval(self.bars_steps), now)
        if now - at > self.cfg.bar_max_age_sec * K_NS_PER_SECOND or b.close <= 0:
            return None
        self.prices_from_osa += 1
        return MarketRecord(ts=now, kind=UNDERLYING, underlying=u, last=llround(b.close * K_PRICE_SCALE),
                            quote_ts=at)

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
        self._take_pending()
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
                out.append(replace(price[u], poll=POLL_MORE))   # its option quotes follow: no decision yet
                spot = price[u].last / 10000.0
                with self._oi_mu:
                    self.last_spot[u] = spot
            requested = u in req_now
            pct = self.cfg.request_strike_pct if requested else self.cfg.strike_pct
            window = strike_window(spot, pct)
            if window[1] > 0:
                with self._oi_mu:
                    k = self.keep_strikes.get(u)
                if k is not None:
                    window = (min(window[0], math.floor(k[0] * 100.0) / 100.0), max(window[1], math.ceil(k[1] * 100.0) / 100.0))
            strikes = '&strike_price_gte=%.2f&strike_price_lte=%.2f' % window if window[1] > 0 else ''
            token, merged, pages, complete, all_pages = '', {}, 0, False, False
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
                    all_pages = True
                    break
            if not requested:
                self._feed_health(u, now, all_pages)
            if self.cfg.shared_dir and complete:
                self.share(u, now, merged, pages, spot, window, pct, requested)
                shared_any = True
        # The end of the poll: the first priced core name's price again, marked complete. Every quote of this poll is in
        # before it, so the traders decide on this poll's option book, not the one before (12/22/2026)
        for u in us:
            if u in price and u not in req_now:
                out.append(replace(price[u], poll=POLL_COMPLETE))
                break
        if shared_any:
            self.share_latest(now)
        self.polls += 1
        return out

    def far_once(self):
        """One request of every far chain (_far_loop calls it after every common poll)."""
        out = []
        with self._oi_mu:
            far, spot = dict(self.far), dict(self.last_spot) if self.far else {}
        if not far:
            return out
        with self._mu:   # the poller changes them at the start of a poll (_take_pending)
            headers = [('APCA-API-KEY-ID', self.key), ('APCA-API-SECRET-KEY', self.secret)]
            feed = self.cfg.feed
        for u in sorted(far):
            if self.stopping:
                break
            f, sp = far[u], spot.get(u, 0)
            if not sp > 0:   # no price yet: the next round
                continue
            for right in 'PC':
                if f.right not in ('B', right):
                    continue
                lo = sp * (1 - f.max_otm_pct / 100 if right == 'P' else 1 + f.min_otm_pct / 100)
                hi = sp * (1 - f.min_otm_pct / 100 if right == 'P' else 1 + f.max_otm_pct / 100)
                if f.keep_lo > 0:
                    lo = min(lo, f.keep_lo)
                hi = max(hi, f.keep_hi)
                token = ''
                for _ in range(self.cfg.max_pages):
                    if self.stopping:
                        break
                    now = self.clock()
                    today = utc_to_eastern_date(now)[0]
                    url = ('https://data.alpaca.markets/v1beta1/options/snapshots/' + url_part(u) + '?feed=' + url_part(feed)
                           + '&limit=1000&type=' + ('put' if right == 'P' else 'call')
                           + '&expiration_date_gte=' + date_text(add_days(today, f.min_days))
                           + '&expiration_date_lte=' + date_text(add_days(today, f.max_days))
                           + '&strike_price_gte=%.2f&strike_price_lte=%.2f' % (max(0.0, math.floor(lo * 100) / 100), math.ceil(hi * 100) / 100))
                    if token:
                        url += '&page_token=' + url_part(token)
                    self.far_calls += 1
                    st, body, why = self.get(url, headers)
                    rows, token, perr = parse_option_snapshots(body, now) if st == 200 else (None, '', '')
                    if rows is None:
                        self.errors += 1
                        with self._mu:
                            self.last_error = self.redact(u + ' far chain: ' + (perr if st == 200 else 'HTTP %d' % st if st else why),
                                                          (headers[0][1], headers[1][1]))
                        break
                    with self._oi_mu:
                        for r in rows:
                            r.far = True
                            r.open_interest = self.oi.get(r.contract.to_compact(), r.open_interest)
                            out.append(r)
                    if not token:
                        break
        return out

    # ---- the poller thread and the source ----
    def _hand_out(self, rows, far):
        """Records to next(), in one piece. A far chain's answer can come back while a newer common poll is already out:
        its records take the time of the last records handed out, so record times never go back. How old a quote is comes
        from its own Alpaca time (quote_ts), which stays."""
        with self._mu:
            for r in rows:
                if far:
                    r.ts = self.handed_ts
                else:
                    self.handed_ts = max(self.handed_ts, r.ts)
                if self.recorder:
                    self.recorder(r)
                self.inbox.append(r)
            self._mu.notify_all()

    def _far_loop(self):
        """The far chains on their own thread (12/23/2026): asked once after every common poll. A slow or failed answer
        costs the far quotes only: the common poll never waits for it. One round at a time; a poll that ends during a
        round asks for one more round after it, not for one each."""
        while True:
            with self._mu:
                self._mu.wait_for(lambda: self._far_due or self._far_stop)
                if self._far_stop:
                    return
                self._far_due = False
            self._hand_out(self.far_once(), True)

    def _loop(self):
        far = threading.Thread(target=self._far_loop, daemon=True)
        far.start()
        while not self.stopping:
            self._hand_out(self.poll_once(), False)
            if self.cfg.max_polls > 0 and self.polls >= self.cfg.max_polls:
                break
            with self._mu:
                self._far_due = True   # the common poll is out: its prices place the far strikes
                self._mu.notify_all()
                self._mu.wait_for(lambda: self.stopping, timeout=self.cfg.poll_seconds)
        with self._mu:
            self._far_stop = True
            self._mu.notify_all()
        far.join()   # a request still out ends at the HTTP time limit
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
