# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ChainStore on SQLite with ooa_prod's record layout and orders (see __init__)."""
import os
import sqlite3

from ..core.occ import parse_occ
from ..marketdata.records import OPTION, MarketRecord

K_SYM_SIZE = 24
INT64_MIN = -(1 << 63)


def _sym_of(r):
    s = r.contract.to_occ21() if r.kind == OPTION else '=' + r.underlying
    return s[:K_SYM_SIZE - 1]


class ChainStore:
    def __init__(self):
        self._db = None
        self._next_seq = 0

    def open(self, d, create):
        """'' or why."""
        self.close()
        path = os.path.join(d, 'quotes.sqlite')
        if not os.path.exists(path):
            if not create:
                return d + ': no chain store (quotes.sqlite)'
            os.makedirs(d, exist_ok=True)
        try:
            self._db = sqlite3.connect(path)
            self._db.execute('CREATE TABLE IF NOT EXISTS quotes (sym BLOB, underlying TEXT, ts INTEGER, seq INTEGER, '
                             'bid INTEGER, ask INTEGER, last INTEGER, bid_size INTEGER, ask_size INTEGER, volume INTEGER, '
                             'open_interest INTEGER, kind TEXT)')
            self._db.execute('CREATE INDEX IF NOT EXISTS by_contract ON quotes (sym, ts, seq)')
            self._db.execute('CREATE INDEX IF NOT EXISTS by_time ON quotes (ts, seq)')
            self._next_seq = self._db.execute('SELECT COUNT(*) FROM quotes').fetchone()[0]
        except sqlite3.Error as e:
            self._db = None
            return 'cannot open %s: %s' % (path, e)
        return ''

    def close(self):
        if self._db is not None:
            self._db.commit()
            self._db.close()
            self._db = None

    def is_open(self):
        return self._db is not None

    def put(self, r):
        if self._db is None:
            return False
        # sym as bytes: compared byte for byte (memcmp), as the C++ key's strncmp
        self._db.execute('INSERT INTO quotes VALUES (?,?,?,?,?,?,?,?,?,?,?,?)',
                         (_sym_of(r).encode(), r.underlying[:15], r.ts, self._next_seq, r.bid, r.ask, r.last, r.bid_size,
                          r.ask_size, r.volume, r.open_interest, r.kind))
        self._next_seq += 1
        return True

    def count(self):
        return self._db.execute('SELECT COUNT(*) FROM quotes').fetchone()[0] if self._db is not None else 0

    @staticmethod
    def _rec(row):
        sym, under, ts, _seq, bid, ask, last, bs, as_, vol, oi, kind = row
        r = MarketRecord(ts=ts, kind=kind, underlying=under, bid=bid, ask=ask, last=last, bid_size=bs, ask_size=as_,
                         volume=vol, open_interest=oi)
        if kind == OPTION:
            o, _ = parse_occ(sym.decode())
            if o is not None:
                r.contract = o
        return r

    def _last(self, sym, at):
        row = self._db.execute('SELECT * FROM quotes WHERE sym = ? AND ts <= ? ORDER BY ts DESC, seq DESC LIMIT 1',
                               (sym.encode(), at)).fetchone()
        return self._rec(row) if row else None

    def quote_at(self, contract, at):
        return self._last(contract.to_occ21(), at) if self._db is not None else None

    def underlying_at(self, ticker, at):
        return self._last('=' + ticker, at) if self._db is not None else None

    def chain_at(self, ticker, at):
        """The latest record at or before `at` of every contract whose padded root is the ticker, in symbol order."""
        if self._db is None or not ticker or len(ticker) > 6:
            return []
        prefix = ticker.ljust(6).encode()
        out = []
        for (sym,) in self._db.execute('SELECT DISTINCT sym FROM quotes WHERE substr(sym, 1, 6) = ? ORDER BY sym', (prefix,)):
            row = self._db.execute('SELECT * FROM quotes WHERE sym = ? AND ts <= ? ORDER BY ts DESC, seq DESC LIMIT 1',
                                   (sym, at)).fetchone()
            if row:
                out.append(self._rec(row))
        return out

    def range(self, frm, to):
        if self._db is None:
            return []
        return [self._rec(row) for row in
                self._db.execute('SELECT * FROM quotes WHERE ts >= ? AND ts <= ? ORDER BY ts, seq', (frm, to))]

    def time_span(self):
        """(first, last) or None."""
        if self._db is None:
            return None
        a, b = self._db.execute('SELECT MIN(ts), MAX(ts) FROM quotes').fetchone()
        return None if a is None else (a, b)


def import_source(src, store):
    """(count, '') or (-1, why)."""
    n = 0
    while True:
        r = src.next()
        if r is None:
            break
        if not store.put(r):
            return -1, 'store write failed'
        n += 1
    if src.error:
        return -1, src.error
    return n, ''


class DbReplaySource:
    def __init__(self, store, frm=INT64_MIN, to=(1 << 63) - 1):
        self.error, self._pos = '', 0
        if not store.is_open():
            self.error, self._rows = 'store not open', []
        else:
            self._rows = store.range(frm, to)

    def describe(self):
        return 'db'

    def next(self):
        if self._pos >= len(self._rows):
            return None
        self._pos += 1
        return self._rows[self._pos - 1]
