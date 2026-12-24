# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The live quote recorder (port of cpp/src/store/quote_recorder): one sample a minute of the polled quotes into a
chain store per day (<dir>/<YYYY-MM-DD>), the near-the-money window of the first expirations plus every contract the
cores hold, kept keep_days days, not recording when the disk has less than min_free_gb free."""
import math
import os
import shutil
import threading
from dataclasses import dataclass

from ..core.calendar import add_days, date_text, days_from_civil, parse_date, utc_to_eastern_date
from ..core.types import K_NS_PER_SECOND
from ..marketdata.records import OPTION, UNDERLYING
from .chain_store import ChainStore


@dataclass
class RecorderConfig:
    dir: str = ''
    keep_days: int = 90
    min_free_gb: float = 50.0
    expiries: int = 4
    max_days: int = 45
    strikes_each_side: int = 8
    every_sec: int = 60


class QuoteRecorder:
    def __init__(self, cfg):
        self.cfg = cfg
        self._mu = threading.Lock()
        self.latest, self.spot = {}, {}
        self.last_flush = self.last_seen = self.flushed_seen = 0
        self.day = ''
        self.rows_written = 0
        self.last_note = ''

    def set_keep(self, keep_days, min_free_gb):
        """While it runs, from the thread that calls flush(): how long days are kept, the free space it leaves."""
        self.cfg.keep_days, self.cfg.min_free_gb = keep_days, min_free_gb

    def observe(self, r):
        with self._mu:
            self.last_seen = max(self.last_seen, r.ts)
            if r.kind == UNDERLYING:
                self.latest['=' + r.underlying] = r
                if r.last > 0:
                    self.spot[r.underlying] = r.last / 1e4
            else:
                self.latest[r.contract.to_compact()] = r

    def _prune(self, today):
        d = parse_date(today)
        if d is None:
            return
        oldest = date_text(add_days(d, -self.cfg.keep_days))
        try:
            names = os.listdir(self.cfg.dir)
        except OSError:
            return
        for n in names:
            p = os.path.join(self.cfg.dir, n)
            if os.path.isdir(p) and len(n) == 10 and n[4] == '-' and n[7] == '-' and n.encode() < oldest.encode():
                shutil.rmtree(p, ignore_errors=True)

    def flush(self, now, held):
        """The rows written (0: not yet time, nothing new, or the disk guard)."""
        rows = []
        with self._mu:
            if self.last_flush and now - self.last_flush < self.cfg.every_sec * K_NS_PER_SECOND:
                return 0
            if self.last_seen <= self.flushed_seen:
                return 0
            self.last_flush, self.flushed_seen = now, self.last_seen
            today = days_from_civil(utc_to_eastern_date(now)[0])
            expiries, strikes = {}, {}
            keys = sorted(self.latest, key=lambda s: s.encode())
            for k in keys:
                r = self.latest[k]
                if r.kind != OPTION:
                    continue
                days = days_from_civil(r.contract.expiry) - today
                if days < 0 or days > self.cfg.max_days:
                    continue
                expiries.setdefault(r.underlying, set()).add(date_text(r.contract.expiry))
                strikes.setdefault(r.underlying, set()).add(r.contract.strike_milli / 1000.0)
            keep_exp, keep_k = {}, {}
            for u in expiries:
                keep_exp[u] = set(sorted(expiries[u], key=lambda s: s.encode())[:max(self.cfg.expiries, 0)])
                spot = self.spot.get(u, 0)
                ks = sorted(strikes.get(u, ()))
                if not ks or spot <= 0:
                    continue
                atm = 0
                for i in range(len(ks)):
                    if abs(ks[i] - spot) < abs(ks[atm] - spot):
                        atm = i
                n = self.cfg.strikes_each_side
                keep_k[u] = (ks[atm - n if atm >= n else 0], ks[min(len(ks) - 1, atm + n)])
            minute = (now // (60 * K_NS_PER_SECOND)) * 60 * K_NS_PER_SECOND
            for k in keys:
                r = self.latest[k]
                if r.kind == UNDERLYING or k in held:
                    keep = True
                else:
                    ke, kk = keep_exp.get(r.underlying), keep_k.get(r.underlying)
                    strike = r.contract.strike_milli / 1000.0
                    keep = ke is not None and kk is not None and date_text(r.contract.expiry) in ke and kk[0] <= strike <= kk[1]
                if not keep:
                    continue
                from dataclasses import replace
                rows.append(replace(r, ts=minute))
        if not rows:
            return 0
        os.makedirs(self.cfg.dir, exist_ok=True)
        try:
            sv = os.statvfs(self.cfg.dir)
            free_gb = sv.f_bavail * sv.f_frsize / 1e9
            if free_gb < self.cfg.min_free_gb:
                self.last_note = 'disk guard: %d GB free, under %d GB: not recording' % (int(free_gb), int(self.cfg.min_free_gb))
                return 0
        except OSError:
            pass
        day = date_text(utc_to_eastern_date(now)[0])
        store = ChainStore()
        err = store.open(os.path.join(self.cfg.dir, day), True)
        if err:
            self.last_note = 'cannot open the day store: ' + err
            return 0
        if day != self.day:
            self.day = day
            self._prune(day)
        n = sum(1 for r in rows if store.put(r))
        store.close()
        self.rows_written += n
        self.last_note = ''
        return n
