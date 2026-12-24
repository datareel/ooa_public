# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Market records (cpp/src/marketdata/market_data: MarketRecord, the CSV format, CsvReplaySource, VectorSource).

CSV: time,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest (header required, '#' comments skipped);
kind O (OCC symbol) or U (ticker); money in decimal dollars; empty sizes = unknown (-1)."""
from dataclasses import dataclass, field

from ..core.calendar import parse_time
from ..core.contract import default_contract
from ..core.event_queue import POLL_NONE, QuoteUpdate, UnderlyingQuote
from ..core.money import money_text, parse_money
from ..core.occ import OccSymbol, parse_occ

OPTION = 'O'
UNDERLYING = 'U'


@dataclass
class MarketRecord:
    ts: int = 0
    kind: str = OPTION
    contract: OccSymbol = field(default_factory=OccSymbol)
    underlying: str = ''
    bid: int = 0
    ask: int = 0
    last: int = 0
    bid_size: int = -1
    ask_size: int = -1
    volume: int = -1
    open_interest: int = -1
    last_size: int = -1
    aggressor: str = ''    # 'B', 'S', 'M' or '' (unknown)
    # Live sources only (not in the CSV or the day stores; 12/22/2026): when the exchange made the quote (0: not known,
    # the record's time is used), and an underlying record's place in its poll (event_queue.py)
    quote_ts: int = 0
    poll: int = POLL_NONE
    # A quote of a core's far chain (12/23/2026; alpaca_live.FarRange): only for the cores that asked for it
    far: bool = False

    def quote(self):
        return QuoteUpdate(self.contract, self.bid, self.ask, self.bid_size, self.ask_size, self.last, self.volume,
                           self.open_interest, self.quote_ts if self.quote_ts > 0 else self.ts)

    def underlying_quote(self):
        return UnderlyingQuote(self.underlying, self.last, self.bid, self.ask,
                               self.quote_ts if self.quote_ts > 0 else self.ts, self.poll)

    def csv(self):
        sym = self.contract.to_compact() if self.kind == OPTION else self.underlying
        oi = lambda v: '' if v < 0 else str(v)  # noqa: E731
        return ','.join([str(self.ts), self.kind, sym, money_text(self.bid), money_text(self.ask), money_text(self.last),
                         oi(self.bid_size), oi(self.ask_size), oi(self.volume), oi(self.open_interest)])


def csv_header():
    return 'time,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest'


def _split(line):
    return [s.strip(' ') for s in line.replace('\r', '').split(',')]


def _int(s):
    if s == '':
        return -1
    if not all('0' <= c <= '9' for c in s):
        return None
    return int(s)


def _money(s):
    return 0 if s == '' else parse_money(s)


def parse_csv_record(line):
    """(MarketRecord, '') or (None, why): the same reasons as the C++."""
    f = _split(line)
    if len(f) != 10:
        return None, 'expected 10 fields'
    r = MarketRecord()
    ts = parse_time(f[0])
    if ts is None:
        return None, 'bad time'
    r.ts = ts
    if f[1] == 'O':
        o, _ = parse_occ(f[2])
        if o is None:
            return None, 'bad OCC symbol'
        r.kind, r.contract, r.underlying = OPTION, o, default_contract(o).underlying
    elif f[1] == 'U':
        if not f[2]:
            return None, 'empty ticker'
        r.kind, r.underlying = UNDERLYING, f[2]
    else:
        return None, 'kind must be O or U'
    bid, ask, last = _money(f[3]), _money(f[4]), _money(f[5])
    if bid is None or ask is None or last is None:
        return None, 'bad price'
    r.bid, r.ask, r.last = bid, ask, last
    if r.bid < 0 or r.ask < 0 or r.last < 0:
        return None, 'negative price'
    if r.bid > 0 and r.ask > 0 and r.bid > r.ask:
        return None, 'crossed quote (bid > ask)'
    vals = [_int(x) for x in f[6:10]]
    if any(v is None for v in vals):
        return None, 'bad size/volume/open interest'
    r.bid_size, r.ask_size, r.volume, r.open_interest = vals
    if r.kind == UNDERLYING and r.last == 0:
        if r.bid > 0 and r.ask > 0:
            r.last = (r.bid + r.ask) // 2
        else:
            return None, 'underlying needs a price'
    return r, ''


class CsvReplaySource:
    def __init__(self, path):
        self.path, self.error = path, ''
        self._line_no, self._header_seen, self._last_ts = 0, False, -(1 << 63)
        try:
            self._in = open(path)
        except OSError:
            self._in, self.error = None, 'cannot open ' + path

    def describe(self):
        return 'csv:' + self.path

    def next(self):
        """The next MarketRecord, or None at the end or on an error (see .error)."""
        if self.error:
            return None
        for line in self._in:
            line = line.rstrip('\n')
            self._line_no += 1
            if not line or line[0] == '#':
                continue
            if not self._header_seen:
                self._header_seen = True
                if line.startswith('time,'):
                    continue
            r, why = parse_csv_record(line)
            if r is None:
                self.error = '%s:%d: %s' % (self.path, self._line_no, why)
                return None
            if r.ts < self._last_ts:
                self.error = '%s:%d: rows out of time order' % (self.path, self._line_no)
                return None
            self._last_ts = r.ts
            return r
        return None


class VectorSource:
    def __init__(self, rows):
        self._rows = sorted(rows, key=lambda r: r.ts)   # stable, as std::stable_sort
        self._pos, self.error = 0, ''

    def describe(self):
        return 'memory'

    def next(self):
        if self._pos >= len(self._rows):
            return None
        self._pos += 1
        return self._rows[self._pos - 1]


def read_all(src):
    out = []
    while True:
        r = src.next()
        if r is None:
            return out
        out.append(r)
