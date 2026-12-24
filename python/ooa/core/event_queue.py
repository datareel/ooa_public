# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""EventQueue (cpp/src/core/event_queue.{h,cpp}): the one time-ordered queue of a session. Events come out by time,
then by push order (sequence number); an event pushed for a time before the floor (the clock's now while the loop
runs) is queued at the floor, after what is already queued there."""
import heapq
from dataclasses import dataclass, field
from enum import Enum
from typing import List, Tuple

from .occ import OccSymbol

INT64_MIN = -(1 << 63)


@dataclass
class QuoteUpdate:
    contract: OccSymbol = field(default_factory=OccSymbol)
    bid: int = 0
    ask: int = 0
    bid_size: int = 0
    ask_size: int = 0
    last: int = 0
    volume: int = -1
    open_interest: int = -1
    # When the exchange made this quote (12/22/2026; the poll or record time when the source has no quote time;
    # 0: unknown, never judged stale). SessionConfig.max_quote_age_sec compares it with the session's clock.
    ts: int = 0


class Side(Enum):
    BUY = 'buy'
    SELL = 'sell'


@dataclass
class OrderLegSpec:
    contract: OccSymbol = field(default_factory=OccSymbol)
    intent: str = ''
    ratio: int = 1


@dataclass
class OrderSubmit:
    order_id: int = 0
    contract: OccSymbol = field(default_factory=OccSymbol)
    side: Side = Side.BUY
    quantity: int = 0
    limit: int = 0
    intent: str = ''
    tif: str = 'DAY'
    tag: str = ''
    decision: List[Tuple[str, str]] = field(default_factory=list)
    type: str = ''
    stop: int = 0
    legs: List[OrderLegSpec] = field(default_factory=list)
    # A stock order (12/06/2026): the ticker; contract and legs are unused. Intents as for options: BTO buys shares,
    # STC sells them, STO sells short, BTC buys to cover. Market or limit, DAY or GTC.
    stock: str = ''


@dataclass
class Timer:
    timer_id: int = 0
    name: str = ''


# Where an underlying's record stands in a live poll (12/22/2026). NONE: a source without polls (a replay, a CSV),
# traders act on every price. MORE: the poll's other records (its option quotes) are still to come, traders wait.
# COMPLETE: the poll's last record, every quote of it is in: traders decide now.
POLL_NONE, POLL_MORE, POLL_COMPLETE = 0, 1, 2


@dataclass
class UnderlyingQuote:
    symbol: str = ''
    price: int = 0
    bid: int = 0   # the stock's quote when the source has one (0: last price only)
    ask: int = 0
    ts: int = 0    # when this price was made (0: unknown), as QuoteUpdate.ts
    poll: int = POLL_NONE


class EventType(Enum):
    QUOTE = 0
    ORDER = 1
    TIMER = 2
    UNDERLYING = 3


_TYPES = {QuoteUpdate: EventType.QUOTE, OrderSubmit: EventType.ORDER, Timer: EventType.TIMER,
          UnderlyingQuote: EventType.UNDERLYING}


@dataclass
class Event:
    ts: int = 0
    seq: int = 0
    payload: object = None

    def type(self):
        return _TYPES[type(self.payload)]


class EventQueue:
    def __init__(self):
        self._heap = []
        self._next_seq = 1
        self._floor = INT64_MIN

    def push(self, ts, payload):
        """Queue an event; returns its sequence number."""
        e = Event(self._floor if ts < self._floor else ts, self._next_seq, payload)
        self._next_seq += 1
        heapq.heappush(self._heap, (e.ts, e.seq, e))
        return e.seq

    def empty(self):
        return not self._heap

    def size(self):
        return len(self._heap)

    def top(self):
        return self._heap[0][2]

    def pop(self):
        return heapq.heappop(self._heap)[2]

    def set_floor(self, floor):
        self._floor = floor

    def floor(self):
        return self._floor


def run_events(queue, clock, handler, max_events=0):
    """handler(event, now, queue). Returns the number of events run."""
    n = 0
    while not queue.empty() and (max_events == 0 or n < max_events):
        e = queue.pop()
        now = clock.advance_to(e.ts)
        queue.set_floor(now)
        handler(e, now, queue)
        n += 1
    return n
