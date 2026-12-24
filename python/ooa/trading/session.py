# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Session: the virtual trading engine (port of ooa_prod cpp/src/trading/session, step 4c).

One event queue and one clock drive market data, orders and timers; the ledger keeps the books; the journal records
every order, fill and lifecycle event, one JSON object a line, byte for byte the same as ooa_prod's for the same
inputs (the parity gate runs `ooa run` and this module on the same data and orders and compares the journals).

Ported: order validation (cash and Reg T margin accounts), working orders and combos, DAY order expiry at the close,
end-of-day snapshots, expiry settlement (exercise, assignment, cash settlement, expired worthless), early assignment,
the margin call check, marks (mid, model, last), the account and positions, the invariant check, and the orders
script; the windows' helpers (port step 5b): the model book and its Greeks, the order preview (fills, fees, buying
power, requirement, Greeks before and after, the payoff), replace, restore after a restart, snapshot_now, the recent
journal lines; live mode (cfg.live: the wall clock, ooa.marketdata.alpaca_live)."""
import copy
import math
import threading
from collections import deque

from ..core.calendar import add_days, date_text, days_from_civil, eastern_iso, eastern_to_utc, market_close_minute, parse_date, parse_time, utc_to_eastern_date, weekday
from ..core.clock import SimClock
from ..core.contract import Settlement, SettlementTime, ExerciseStyle, default_contract
from ..core.event_queue import EventQueue, EventType, OrderLegSpec, OrderSubmit, QuoteUpdate, Side, Timer  # noqa: F401
from ..core.json_writer import JsonArr, JsonObj
from ..core.money import llround, money_text, parse_money
from ..core.occ import Date, OptionRight, parse_occ
from ..core.types import K_NS_PER_SECOND, K_PRICE_SCALE
from ..marketdata.records import OPTION
from ..marketdata.synthetic import SplitMix64
from ..portfolio.ledger import Ledger
from ..portfolio.margin import MarginInputs, MarginPosition, compute_margin
from ..portfolio.analytics import MarketState, ModelPosition
from ..pricing.bsm import BsmInputs, bsm_greeks, bsm_price
from ..pricing.iv import IvStatus, bsm_implied_vol
from .ticket import PayoffLeg, PayoffSummary, summarize
from ..pricing.inputs import expiry_cutoff, years_to_expiry
from .orders import (FeeSchedule, FillConfig, Intent, Order, OrderLeg, OrderState, OrderType, is_open, liquidity_floor,
                     parse_intent, side_of, simulate_combo, simulate_fill, stop_triggered, working)
from dataclasses import dataclass, field, replace

INT64_MAX = (1 << 63) - 1


@dataclass
class EarlyAssignmentConfig:
    enabled: bool = False
    p_dividend: float = 0.90
    p_deep_itm: float = 0.20
    deep_time_value: int = 500
    seed: int = 1


@dataclass
class DividendEvent:
    ticker: str = ''
    ex_date: object = None
    amount: int = 0


@dataclass
class SessionConfig:
    starting_cash: int = 100000 * K_PRICE_SCALE
    account_type: str = 'cash'
    fees: FeeSchedule = field(default_factory=FeeSchedule)
    fill: FillConfig = field(default_factory=FillConfig)
    model_vol: float = 0.30
    rate: float = 0.04
    check_invariants: bool = True
    live: bool = False   # the clock follows the wall clock (live paper trading)
    # The oldest option quote an order may fill on, a position may be marked at or a take profit / stop judged on
    # (12/22/2026: in an Alpaca outage an order filled on a 345 s old quote). 0: off (replays); the live commands set 60.
    # A stale quote keeps the order working until a fresh one comes. max_stock_age_sec: the same for stock orders,
    # whose price may be OSA's latest bar (up to 180 s old by AlpacaConfig.bar_max_age_sec).
    max_quote_age_sec: int = 0
    max_stock_age_sec: int = 0
    early: EarlyAssignmentConfig = field(default_factory=EarlyAssignmentConfig)
    dividends: list = field(default_factory=list)


class Journal:
    def __init__(self, out):
        self._out, self.lines = out, 0
        self.recent = deque()   # the last 300 lines written (the activity log of the windows), oldest first

    def append(self, ts, event, fields):
        rec = JsonObj().add('time', eastern_iso(ts)).add('event', event).add('ts', ts)
        body, line = fields.dump(), rec.dump()
        if len(body) > 2:
            line = line[:-1] + ', ' + body[1:]
        self._out.write(line + '\n')
        self.lines += 1
        self.recent.append(line)
        if len(self.recent) > 300:
            self.recent.popleft()


@dataclass
class Mark:
    price: int = 0
    source: str = 'none'


@dataclass
class PositionView:
    instrument: str = ''
    qty: int = 0
    multiplier: int = 1
    basis: int = 0
    mark: Mark = field(default_factory=Mark)
    market_value: int = 0
    unrealized: int = 0


@dataclass
class AccountSummary:
    type: str = 'cash'
    cash: int = 0
    collateral: int = 0
    reserved: int = 0
    buying_power: int = 0
    long_option_value: int = 0
    initial_requirement: int = 0
    maintenance_requirement: int = 0
    excess: int = 0
    margin_call: bool = False
    market_value: int = 0
    equity: int = 0
    realized: int = 0
    unrealized: int = 0
    fees: int = 0
    model_marks: bool = False


@dataclass
class DaySummary:
    date: str = ''
    equity: int = 0
    cash: int = 0
    realized: int = 0
    unrealized: int = 0
    fees: int = 0


@dataclass
class BookGreeks:
    """Dollar Greeks of a book: delta in shares (per $1 of the underlying), gamma per $1, theta per calendar day,
    vega per vol point."""
    delta: float = 0.0
    gamma: float = 0.0
    theta: float = 0.0
    vega: float = 0.0


@dataclass
class PreviewLeg:
    contract: object = None
    intent: str = ''
    qty: int = 0
    price: int = 0     # the estimated fill: the ask (buy) or bid (sell) with slippage, or the limit
    bid: int = 0
    ask: int = 0


@dataclass
class OrderPreview:
    """What an order would do, without placing it (the Manual Trader's preview)."""
    ok: bool = False
    reason: str = ''              # why the order would be rejected ('' when ok)
    legs: list = field(default_factory=list)
    net: int = 0                  # per combo, per share (debit > 0, credit < 0)
    fees: int = 0
    cash_change: int = 0          # the whole order, fees included
    bp_before: int = 0
    bp_after: int = 0
    requirement_before: int = 0   # margin: initial requirement; cash: put collateral
    requirement_after: int = 0
    greeks_before: BookGreeks = field(default_factory=BookGreeks)
    greeks_after: BookGreeks = field(default_factory=BookGreeks)
    payoff: PayoffSummary = field(default_factory=PayoffSummary)   # the ticket alone, at the first expiry of its legs


def greeks_of(book):
    g = BookGreeks()
    for p, m in book:
        if p.stock:
            g.delta += p.qty
            continue
        x = bsm_greeks(BsmInputs(m.spot, p.strike, m.t, m.r, m.q, m.vol, p.right))
        n = p.qty * p.multiplier
        g.delta += n * x.delta
        g.gamma += n * x.gamma
        g.theta += n * x.theta_per_day
        g.vega += n * x.vega_per_point
    return g


def _decision_obj(d):
    o = JsonObj()
    for k, v in d:
        o.add(k, v)
    return o


def option_instrument(c):
    return 'O:' + c.to_compact()


def stock_instrument(t):
    return 'S:' + t


def _cdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


class Session:
    def __init__(self, cfg, journal_out, start):
        self.cfg = replace(cfg, fill=replace(cfg.fill))   # its own: the live settings change it (set_fees, set_combo_payoff_cap)
        self.journal = Journal(journal_out)
        self.queue = EventQueue()
        self.clock = SimClock.live() if cfg.live else SimClock.replay(start)
        self.ledger = Ledger()
        self.orders = {}
        self.quotes = {}
        self.spots = {}
        self.spot_times = {}
        self.stock_quotes = {}   # each underlying's last (bid, ask, last) (stock orders, 12/06/2026)
        self.stock_quote_times = {}   # when each of them was made (0: unknown)
        self._stale_noted = set()     # the orders with a quote_stale line
        self.timers = set()
        self.next_order_id = 1
        self.next_timer_id = 1
        self.now = start
        self.violations = []
        self.events = 0
        self.margin_call = False
        self.hook = None
        self.mutex = threading.RLock()   # readers on other threads (the cores host) hold it while they read
        self.history = []                 # DaySummary by end of day
        self.close_states = {}            # instrument -> (ModelPosition, MarketState) at the last close
        self.ledger.deposit(start, cfg.starting_cash, 'starting cash')
        self.journal_cash = cfg.starting_cash
        self.rng = SplitMix64(cfg.early.seed)
        f = (JsonObj().money('cash', cfg.starting_cash).add('account', cfg.account_type)
             .add('fees', JsonObj().money('per_contract', cfg.fees.per_contract).money('min_per_order', cfg.fees.min_per_order)
                  .money('regulatory_per_contract', cfg.fees.regulatory_per_contract)
                  .money('exercise_fee', cfg.fees.exercise_fee).money('assignment_fee', cfg.fees.assignment_fee))
             .add('fill', JsonObj().add('slippage_ticks', cfg.fill.slippage_ticks).money('tick', cfg.fill.tick)
                  .add('cap_by_displayed_size', cfg.fill.cap_by_displayed_size).add('min_open_interest', cfg.fill.min_open_interest)
                  .add('min_volume', cfg.fill.min_volume).add('unknown_passes', cfg.fill.unknown_passes))
             .add('early_assignment', JsonObj().add('enabled', cfg.early.enabled).add('p_dividend', float(cfg.early.p_dividend))
                  .add('p_deep_itm', float(cfg.early.p_deep_itm)).money('deep_time_value', cfg.early.deep_time_value)
                  .add('seed', cfg.early.seed))
             .add('mode', 'virtual'))
        self.journal.append(start, 'start', f)

    # ---- queue and lookups ----
    def schedule_order(self, ts, o):
        self.queue.push(ts, o)

    def schedule_cancel(self, ts, order_id):
        self.queue.push(ts, Timer(self.next_timer_id, 'cancel:%d' % order_id))
        self.next_timer_id += 1

    def order(self, id):
        return self.orders.get(id)

    def quote(self, c):
        return self.quotes.get(c.to_compact())

    # Seconds since the quote was made (0: its time is unknown); stale(): older than max_quote_age_sec (off: never)
    def quote_age_sec(self, q):
        return (self.now - q.ts) / 1e9 if 0 < q.ts < self.now else 0.0

    def stale_at(self, q, at):
        return self.cfg.max_quote_age_sec > 0 and q.ts > 0 and at - q.ts > self.cfg.max_quote_age_sec * K_NS_PER_SECOND

    def stale(self, q):
        return self.stale_at(q, self.now)

    def stock_stale(self, ticker):
        ts = self.stock_quote_times.get(ticker, 0)
        return self.cfg.max_stock_age_sec > 0 and ts > 0 and self.now - ts > self.cfg.max_stock_age_sec * K_NS_PER_SECOND

    # The live settings of a running session (the session lock held): the fees of the next fills, the oldest quotes to
    # act on, a core's combo_width_cap (multi-leg fills held inside the combination's payoff range)
    def set_fees(self, fees):
        self.cfg.fees = fees

    def set_max_quote_age(self, option_sec, stock_sec):
        self.cfg.max_quote_age_sec, self.cfg.max_stock_age_sec = option_sec, stock_sec

    def set_combo_payoff_cap(self, on):
        self.cfg.fill.combo_payoff_cap = on

    def wall_now(self):
        """Live: bring now to the wall clock (the session lock held)."""
        self._stamp_live()

    def _note_stale(self, o, symbol, quote_ts):
        """One "quote_stale" journal line per order, the first time a stale quote keeps it from filling."""
        if o.id in self._stale_noted:
            return
        self._stale_noted.add(o.id)
        self.journal.append(self.now, 'quote_stale', JsonObj().add('order_id', o.id).add('symbol', symbol)
                            .add('quote_time', eastern_iso(quote_ts)).add('age_sec', _cdiv(self.now - quote_ts, K_NS_PER_SECOND))
                            .add('reason', 'no fill on a stale quote: the order waits for a fresh one'))

    def quotes_of(self, underlying):
        v = [q for q in self.quotes.values() if default_contract(q.contract).underlying == underlying]
        return sorted(v, key=lambda q: q.contract.sort_key())

    def spot(self, ticker):
        return self.spots.get(ticker)

    # ---- the loop ----
    def run(self, src, until=INT64_MAX):
        state = {'feed_seq': 0, 'feed_live': True}

        def push(r):
            state['feed_seq'] = self.queue.push(r.ts, r.quote() if r.kind == OPTION else r.underlying_quote())

        r = src.next()
        if r is None:
            state['feed_live'] = False
            if src.error:
                self.journal.append(self.now, 'data_error', JsonObj().add('error', src.error))
        else:
            push(r)
        while True:
            with self.mutex:
                if self.queue.empty() or self.queue.top().ts > until:
                    break
                # Live: once the feed has ended, stop instead of waiting on the wall clock for future timers
                if self.cfg.live and not state['feed_live'] and self.queue.top().ts > self.clock.now():
                    break
                e = self.queue.pop()
            t = self.clock.advance_to(e.ts)
            with self.mutex:
                self.now = max(self.now, t)
                self.queue.set_floor(self.now)
                self._handle(e)
                self.events += 1
                from_feed = state['feed_live'] and e.seq == state['feed_seq']
                if self.hook:
                    self.hook(self, e, self.now)
                if self.cfg.check_invariants:
                    self._check_if_changed()
            if from_feed:
                r = src.next()
                if r is None:
                    state['feed_live'] = False
                    if src.error:
                        self.journal.append(self.now, 'data_error', JsonObj().add('error', src.error))
                else:
                    with self.mutex:
                        push(r)
        with self.mutex:
            self._write_snapshot('snapshot')

    def _handle(self, e):
        t = e.type()
        if t == EventType.QUOTE:
            self._on_quote(e.payload)
        elif t == EventType.UNDERLYING:
            self.spots[e.payload.symbol] = e.payload.price
            self.spot_times[e.payload.symbol] = self.now
            u = e.payload
            self.stock_quotes[u.symbol] = (u.bid, u.ask, u.price)
            self.stock_quote_times[u.symbol] = u.ts
            for oid in sorted(self.orders):   # the stock orders working on this ticker
                o = self.orders[oid]
                if o.is_stock() and o.stock == u.symbol and working(o.state):
                    self._work_stock(o)
        elif t == EventType.ORDER:
            self.submit(e.payload)
        elif t == EventType.TIMER:
            self._on_timer(e.payload)

    def _on_quote(self, q):
        self.quotes[q.contract.to_compact()] = q
        for oid in sorted(self.orders):
            o = self.orders[oid]
            if not working(o.state):
                continue
            if o.combo():
                if any(l.contract == q.contract for l in o.legs):
                    self._work_combo(o)
            elif o.contract == q.contract:
                self._work(o, q)

    # ---- orders ----
    def _order_fields(self, o):
        f = JsonObj().add('order_id', o.id)
        if o.is_stock():
            f.add('symbol', o.stock).add('stock', True).add('intent', o.intent).add('side', 'buy' if side_of(o.intent) == Side.BUY else 'sell')
        elif o.combo():
            legs = JsonArr()
            for l in o.legs:
                legs.push(JsonObj().add('symbol', l.contract.to_compact()).add('intent', l.intent).add('ratio', l.ratio))
            f.add('symbol', 'COMBO').add('intent', 'COMBO').add('legs', legs)
        else:
            f.add('symbol', o.contract.to_compact()).add('intent', o.intent).add('side', 'buy' if side_of(o.intent) == Side.BUY else 'sell')
        f.add('type', o.type)
        if o.type in (OrderType.LIMIT, OrderType.STOP_LIMIT):
            f.money('limit', o.limit)
        else:
            f.null('limit')
        if o.type in (OrderType.STOP, OrderType.STOP_LIMIT):
            f.money('stop', o.stop)
        f.add('qty', o.quantity).add('tif', o.tif).add('tag', o.tag).add('state', o.state)
        return f

    def _make_order(self, s):
        bad = ''
        o = Order(contract=s.contract if not s.legs else s.legs[0].contract, quantity=s.quantity, limit=s.limit, stop=s.stop,
                  tif=s.tif or 'DAY', tag=s.tag, decision=list(s.decision), created=self.now)
        if not s.type:
            o.type = OrderType.LIMIT if s.limit != 0 else OrderType.MARKET
        elif s.type in ('market', 'limit', 'stop', 'stop_limit'):
            o.type = s.type
        else:
            bad = 'unknown order type ' + s.type
        o.stock = s.stock
        if o.is_stock():
            i = parse_intent(s.intent)
            if i is None:
                if not bad:
                    bad = 'unknown intent ' + s.intent
            else:
                o.intent = i
            if s.legs and not bad:
                bad = 'a stock order has no legs'
            if o.type in (OrderType.STOP, OrderType.STOP_LIMIT) and not bad:
                bad = 'stock orders are market or limit'
        elif not s.legs:
            i = parse_intent(s.intent)
            if i is None:
                if not bad:
                    bad = 'unknown intent ' + s.intent
            else:
                o.intent = i
        else:
            for l in s.legs:
                i = parse_intent(l.intent)
                leg = OrderLeg(l.contract, i if i is not None else Intent.BTO, l.ratio)
                if i is None and not bad:
                    bad = 'unknown leg intent ' + l.intent
                o.legs.append(leg)
            o.intent = o.legs[0].intent
        return o, bad

    def submit(self, s):
        o, bad = self._make_order(s)
        o.id = s.order_id if s.order_id else self.next_order_id
        if o.id in self.orders:
            o.id = self.next_order_id
        self.next_order_id = max(self.next_order_id, o.id + 1)
        self.orders[o.id] = o
        self.journal.append(self.now, 'order', self._order_fields(o).add('decision', _decision_obj(o.decision)))
        if bad:
            self._reject(o, bad)
            return o.id
        why = self._validate_stock(o) if o.is_stock() else self._validate_combo(o) if o.combo() else self._validate(o)
        if why:
            self._reject(o, why)
            return o.id
        o.state = OrderState.ACCEPTED
        o.reserved = self._reserve_for(o, o.quantity)
        self.journal.append(self.now, 'accepted', JsonObj().add('order_id', o.id).money('reserved', o.reserved))
        if o.tif == 'DAY':
            self._schedule_close(self.now)
        if o.is_stock():
            self._work_stock(o)
        elif o.combo():
            self._work_combo(o)
        else:
            q = self.quote(o.contract)
            if q is not None:
                self._work(o, q)
        return o.id

    def _reject(self, o, why):
        o.state, o.reason, o.reserved = OrderState.REJECTED, why, 0
        self.journal.append(self.now, 'rejected', JsonObj().add('order_id', o.id).add('reason', why))

    def _collateral(self):
        if self.cfg.account_type == 'margin':
            return 0
        c = 0
        for inst in self.ledger.open_instruments():
            if not inst.startswith('O:'):
                continue
            q = self.ledger.position(inst)
            occ, _ = parse_occ(inst[2:])
            if q < 0 and occ is not None and occ.right == OptionRight.PUT:
                c += (-q) * (occ.strike_milli * 10) * self.ledger.multiplier(inst)
        return c

    def _reserved_total(self):
        return sum(o.reserved for o in self.orders.values() if working(o.state))

    def _leg_estimate(self, q, buy):
        if q is None:
            return 0
        f = self.cfg.fill
        return q.ask + f.slippage_ticks * f.tick if buy else max(q.bid - f.slippage_ticks * f.tick, 0)

    def _margin_now(self):
        inp = MarginInputs()
        for p in self.positions():
            if p.instrument.startswith('O:'):
                occ, _ = parse_occ(p.instrument[2:])
                if occ is not None:
                    inp.options.append(MarginPosition(occ, p.qty, p.multiplier, p.mark.price))
            else:
                inp.shares[p.instrument[2:]] = inp.shares.get(p.instrument[2:], 0) + p.qty
        inp.spots = dict(self.spots)
        return compute_margin(inp)

    def _margin_bp_after(self, o, qty):
        opts, shares = {}, {}
        cash, mv, long_value = self.ledger.cash(), 0, 0
        for p in self.positions():
            if p.instrument.startswith('O:'):
                occ, _ = parse_occ(p.instrument[2:])
                if occ is not None:
                    opts[p.instrument] = MarginPosition(occ, p.qty, p.multiplier, p.mark.price)
            else:
                shares[p.instrument[2:]] = shares.get(p.instrument[2:], 0) + p.qty
                mv += p.market_value
        if o.is_stock():   # shares: the cash at the estimated fill, the shares at the stock's mark
            buy = side_of(o.intent) == Side.BUY
            px = o.limit if o.type == OrderType.LIMIT else self._stock_price(o.stock, buy)
            mark = self.spots.get(o.stock, 0)
            cash -= (1 if buy else -1) * qty * px + self.cfg.fees.stock_fee(qty)
            shares[o.stock] = shares.get(o.stock, 0) + (qty if buy else -qty)
            mv += (1 if buy else -1) * qty * mark
        legs = [] if o.is_stock() else o.legs if o.combo() else [OrderLeg(o.contract, o.intent, 1)]
        for l in legs:
            buy = side_of(l.intent) == Side.BUY
            n = qty * l.ratio
            c = default_contract(l.contract)
            if not o.combo() and o.type in (OrderType.LIMIT, OrderType.STOP_LIMIT):
                px = o.limit
            else:
                px = self._leg_estimate(self.quote(l.contract), buy)
            cash -= (1 if buy else -1) * n * px * c.multiplier
            cash -= self.cfg.fees.fill_fee(n, True)
            inst = option_instrument(l.contract)
            if inst not in opts:
                opts[inst] = MarginPosition(l.contract, 0, c.multiplier, self.mark(l.contract).price)
            opts[inst].qty += n if buy else -n
        inp = MarginInputs()
        for inst in sorted(opts):
            m = opts[inst]
            inp.options.append(m)
            v = m.qty * m.mark * m.multiplier
            mv += v
            if m.qty > 0:
                long_value += v
        inp.shares = shares
        inp.spots = dict(self.spots)
        m = compute_margin(inp)
        return cash + mv - long_value - m.initial()

    def _reserve_for(self, o, qty):
        if qty <= 0:
            return 0
        f = self.cfg.fill
        if o.is_stock():
            if self.cfg.account_type == 'margin':
                before = self.account().buying_power + self._reserved_total() - o.reserved
                return max(before - self._margin_bp_after(o, qty), 0)
            # Cash account: a buy holds its cost; a sale holds nothing (short sales need a margin account)
            if side_of(o.intent) != Side.BUY:
                return 0
            px = o.limit if o.type == OrderType.LIMIT else self._stock_price(o.stock, True)
            return qty * px + self.cfg.fees.stock_fee(qty)
        if self.cfg.account_type == 'margin' or o.combo():
            before = self.account().buying_power + self._reserved_total() - o.reserved
            after = self._margin_bp_after(o, qty)
            if self.cfg.account_type != 'margin':
                debit = 0
                for l in o.legs:
                    buy = side_of(l.intent) == Side.BUY
                    px = self._leg_estimate(self.quote(l.contract), buy)
                    debit += (1 if buy else -1) * qty * l.ratio * px * default_contract(l.contract).multiplier + (
                        self.cfg.fees.fill_fee(qty * l.ratio, True) if buy else 0)
                return max(debit, 0)
            return max(before - after, 0)
        c = default_contract(o.contract)
        q = self.quote(o.contract)
        if o.type in (OrderType.LIMIT, OrderType.STOP_LIMIT):
            px = o.limit
        elif o.type == OrderType.STOP:
            px = max(o.stop, q.ask if q is not None else 0) + f.slippage_ticks * f.tick
        else:
            px = q.ask + f.slippage_ticks * f.tick if q is not None else 0
        if o.intent in (Intent.BTO, Intent.BTC):
            return qty * px * c.multiplier + self.cfg.fees.fill_fee(qty, o.filled == 0)
        if o.intent == Intent.STO:
            return qty * (o.contract.strike_milli * 10) * c.multiplier if o.contract.right == OptionRight.PUT else 0
        return 0

    def _validate(self, o):
        if o.quantity <= 0:
            return 'quantity must be positive'
        if o.tif not in ('DAY', 'GTC'):
            return 'time in force %s not supported (DAY or GTC)' % o.tif
        if o.type in (OrderType.LIMIT, OrderType.STOP_LIMIT) and o.limit <= 0:
            return 'limit must be positive'
        if o.type in (OrderType.STOP, OrderType.STOP_LIMIT) and o.stop <= 0:
            return 'stop must be positive'
        if not o.contract.valid():
            return 'bad contract'
        c = default_contract(o.contract)
        if self.now >= expiry_cutoff(c):
            return 'contract expired'
        q = self.quote(o.contract)
        buy = side_of(o.intent) == Side.BUY
        if o.type == OrderType.MARKET:
            if q is None:
                return 'no quote (market order)'
            if buy and q.ask <= 0:
                return 'no ask (market order)'
            if not buy and q.bid <= 0:
                return 'zero bid (market order)'
        if is_open(o.intent) and (self.cfg.fill.min_open_interest > 0 or self.cfg.fill.min_volume > 0):
            if q is None:
                return 'no quote for the liquidity floor'
            fl = liquidity_floor(q, self.cfg.fill)
            if fl:
                return 'liquidity floor: ' + fl
        inst = option_instrument(o.contract)
        pos = self.ledger.position(inst)
        working_close = working_sto_calls = 0
        for w in self.orders.values():
            if not working(w.state) or w.id == o.id or w.combo():
                continue
            if w.contract == o.contract and w.intent in (Intent.BTC, Intent.STC):
                working_close += w.remaining()
            if w.intent == Intent.STO and w.contract.right == OptionRight.CALL and w.contract.root == o.contract.root:
                working_sto_calls += w.remaining()
        if o.intent == Intent.BTO and pos < 0:
            return 'position is short: close it with BTC'
        if o.intent == Intent.STO and pos > 0:
            return 'position is long: close it with STC'
        if o.intent == Intent.STC and pos - working_close < o.quantity:
            return 'not enough long contracts to close'
        if o.intent == Intent.BTC and -pos - working_close < o.quantity:
            return 'not enough short contracts to close'
        if self.cfg.account_type == 'margin':
            if is_open(o.intent) or o.intent == Intent.BTC:
                after = self._margin_bp_after(o, o.quantity) - self._reserved_total()
                if after < 0 and not (o.intent == Intent.BTC and after >= self.account().buying_power):
                    return 'insufficient buying power (margin: short %s)' % money_text(-after)
            return ''
        if o.intent == Intent.STO and o.contract.right == OptionRight.CALL:
            shares = self.ledger.position(stock_instrument(c.underlying))
            short_calls = 0
            for i in self.ledger.open_instruments():
                occ = parse_occ(i[2:])[0] if i.startswith('O:') else None
                if occ is not None and occ.right == OptionRight.CALL and default_contract(occ).underlying == c.underlying:
                    short_calls += max(-self.ledger.position(i), 0)
            if shares < (short_calls + working_sto_calls + o.quantity) * c.multiplier:
                return 'naked short call not allowed in a cash account'
        need = self._reserve_for(o, o.quantity)
        bp = self.ledger.cash() - self._collateral() - self._reserved_total()
        if o.intent == Intent.BTC and o.contract.right == OptionRight.PUT:
            bp += o.quantity * (o.contract.strike_milli * 10) * c.multiplier
        if need > bp:
            return 'insufficient buying power (need %s, have %s)' % (money_text(need), money_text(bp))
        return ''

    def _validate_combo(self, o):
        if o.quantity <= 0:
            return 'quantity must be positive'
        if len(o.legs) < 2:
            return 'a combo needs two or more legs'
        if o.tif not in ('DAY', 'GTC'):
            return 'time in force %s not supported (DAY or GTC)' % o.tif
        if o.type in (OrderType.STOP, OrderType.STOP_LIMIT):
            return 'stop orders are single leg only'
        shorts = False
        for l in o.legs:
            if l.ratio <= 0:
                return 'leg ratio must be positive'
            if not l.contract.valid():
                return 'bad leg contract'
            if self.now >= expiry_cutoff(default_contract(l.contract)):
                return 'leg contract expired: ' + l.contract.to_compact()
            pos = self.ledger.position(option_instrument(l.contract))
            n = o.quantity * l.ratio
            if l.intent in (Intent.STO, Intent.BTC):
                shorts = True
            if l.intent == Intent.STC and pos < n:
                return 'not enough long contracts to close: ' + l.contract.to_compact()
            if l.intent == Intent.BTC and -pos < n:
                return 'not enough short contracts to close: ' + l.contract.to_compact()
            if l.intent == Intent.BTO and pos < 0:
                return 'leg position is short: use BTC for ' + l.contract.to_compact()
            if l.intent == Intent.STO and pos > 0:
                return 'leg position is long: use STC for ' + l.contract.to_compact()
            if is_open(l.intent) and (self.cfg.fill.min_open_interest > 0 or self.cfg.fill.min_volume > 0):
                q = self.quote(l.contract)
                if q is None:
                    return 'no quote for the liquidity floor: ' + l.contract.to_compact()
                fl = liquidity_floor(q, self.cfg.fill)
                if fl:
                    return 'liquidity floor (%s): %s' % (l.contract.to_compact(), fl)
        if self.cfg.account_type != 'margin' and shorts:
            return 'multi-leg orders with short legs need a margin account'
        if o.type == OrderType.MARKET:
            for l in o.legs:
                if self.quote(l.contract) is None:
                    return 'no quote for leg %s (market order)' % l.contract.to_compact()
        if self.cfg.account_type == 'margin':
            after = self._margin_bp_after(o, o.quantity) - self._reserved_total()
            if after < 0:
                return 'insufficient buying power (margin: short %s)' % money_text(-after)
        else:
            need = self._reserve_for(o, o.quantity)
            bp = self.ledger.cash() - self._collateral() - self._reserved_total()
            if need > bp:
                return 'insufficient buying power (need %s, have %s)' % (money_text(need), money_text(bp))
        return ''

    def _work(self, o, q):
        if self.stale(q):   # neither a stop nor a fill on it
            self._note_stale(o, o.contract.to_compact(), q.ts)
            return
        if o.type in (OrderType.STOP, OrderType.STOP_LIMIT) and not o.triggered:
            if not stop_triggered(o, q):
                return
            o.triggered = True
            self.journal.append(self.now, 'stop_triggered', JsonObj().add('order_id', o.id).money('stop', o.stop)
                                .money('bid', q.bid).money('ask', q.ask))
        d = simulate_fill(o, q, self.cfg.fill)
        if d.qty <= 0:
            return
        c = default_contract(o.contract)
        first = o.filled == 0
        fee = self.cfg.fees.fill_fee(d.qty, first)
        signed = d.qty if side_of(o.intent) == Side.BUY else -d.qty
        tr = self.ledger.trade(self.now, option_instrument(o.contract), c.multiplier, signed, d.price, fee,
                               '%s order %d' % (o.intent, o.id))
        self.journal_cash += tr.cash
        o.filled += d.qty
        o.filled_value += d.qty * d.price
        o.fees += fee
        o.state = OrderState.FILLED if o.remaining() == 0 else OrderState.PARTIALLY_FILLED
        o.reserved = 0
        o.reserved = 0 if o.state == OrderState.FILLED else self._reserve_for(o, o.remaining())
        f = (JsonObj().add('order_id', o.id).add('symbol', o.contract.to_compact()).add('intent', o.intent).add('qty', d.qty)
             .money('price', d.price).money('fee', fee).money('cash', tr.cash).money('realized', tr.realized)
             .money('bid', q.bid).money('ask', q.ask).add('filled', o.filled).add('remaining', o.remaining())
             .add('state', o.state).add('position', self.ledger.position(option_instrument(o.contract)))
             .add('decision', _decision_obj(o.decision)))
        self.journal.append(self.now, 'fill', f)
        if is_open(o.intent):
            self._schedule_expiry(c)

    # ---- stock orders (12/06/2026): the AI trader may trade the underlying's shares ----
    def stock_quote(self, ticker):
        """A stock's last (bid, ask, last) (bid / ask may be 0: last price only); None when none was seen."""
        return self.stock_quotes.get(ticker)

    def _stock_price(self, ticker, buy):
        """The estimated per-share fill: a buy at the ask, a sale at the bid (with the fill config's slippage); with no
        quote (a last price only) the last price plus / minus a half spread of max(1 tick, 0.05%)."""
        q = self.stock_quote(ticker)
        if q is None:
            return 0
        bid, ask, last = q
        slip = self.cfg.fill.slippage_ticks * self.cfg.fill.tick
        if buy and ask > 0:
            return ask + slip
        if not buy and bid > 0:
            return max(bid - slip, 0)
        if last <= 0:
            return 0
        half = max(self.cfg.fill.tick, _cdiv(last, 2000))
        return last + half + slip if buy else max(last - half - slip, 0)

    def _validate_stock(self, o):
        if o.quantity <= 0:
            return 'quantity must be positive'
        if o.tif not in ('DAY', 'GTC'):
            return 'time in force %s not supported (DAY or GTC)' % o.tif
        if o.type == OrderType.LIMIT and o.limit <= 0:
            return 'limit must be positive'
        if len(o.stock) > 6 or not ('A' <= o.stock[0] <= 'Z'):
            return 'bad ticker ' + o.stock
        for ch in o.stock:
            if not ('A' <= ch <= 'Z' or '0' <= ch <= '9' or ch == '.'):
                return 'bad ticker ' + o.stock
        buy = side_of(o.intent) == Side.BUY
        if o.type == OrderType.MARKET and self._stock_price(o.stock, buy) <= 0:
            return 'no price for %s (market order)' % o.stock
        pos = self.ledger.position(stock_instrument(o.stock))
        working_close = 0
        for w in self.orders.values():
            if working(w.state) and w.id != o.id and w.is_stock() and w.stock == o.stock and w.intent in (Intent.BTC, Intent.STC):
                working_close += w.remaining()
        if o.intent == Intent.BTO and pos < 0:
            return 'position is short: buy to cover with BTC'
        if o.intent == Intent.STO:
            if pos > 0:
                return 'position is long: sell it with STC'
            if self.cfg.account_type != 'margin':
                return 'short stock needs a margin account'
        if o.intent == Intent.STC and pos - working_close < o.quantity:
            return 'not enough shares to sell'
        if o.intent == Intent.BTC and -pos - working_close < o.quantity:
            return 'not enough short shares to cover'
        if self.cfg.account_type == 'margin':
            if o.intent != Intent.STC:
                after = self._margin_bp_after(o, o.quantity) - self._reserved_total()
                if after < 0 and not (o.intent == Intent.BTC and after >= self.account().buying_power):
                    return 'insufficient buying power (margin: short %s)' % money_text(-after)
            return ''
        need = self._reserve_for(o, o.quantity)
        bp = self.ledger.cash() - self._collateral() - self._reserved_total()
        if need > bp:
            return 'insufficient buying power (need %s, have %s)' % (money_text(need), money_text(bp))
        return ''

    def _work_stock(self, o):
        if self.stock_stale(o.stock):
            self._note_stale(o, o.stock, self.stock_quote_times[o.stock])
            return
        buy = side_of(o.intent) == Side.BUY
        px = self._stock_price(o.stock, buy)
        if px <= 0:
            return
        if o.type == OrderType.LIMIT and (px > o.limit if buy else px < o.limit):
            return
        n = o.remaining()
        fee = self.cfg.fees.stock_fee(n)
        tr = self.ledger.trade(self.now, stock_instrument(o.stock), 1, n if buy else -n, px, fee, '%s stock order %d' % (o.intent, o.id))
        self.journal_cash += tr.cash
        o.filled += n
        o.filled_value += n * px
        o.fees += fee
        o.state, o.reserved = OrderState.FILLED, 0
        bid, ask, last = self.stock_quote(o.stock) or (0, 0, 0)
        f = (JsonObj().add('order_id', o.id).add('symbol', o.stock).add('stock', True).add('intent', o.intent).add('qty', n)
             .money('price', px).money('fee', fee).money('cash', tr.cash).money('realized', tr.realized)
             .money('bid', bid).money('ask', ask).money('last', last).add('multiplier', 1).add('filled', o.filled)
             .add('remaining', o.remaining()).add('state', o.state).add('position', self.ledger.position(stock_instrument(o.stock)))
             .add('decision', _decision_obj(o.decision)))
        self.journal.append(self.now, 'fill', f)

    def _work_combo(self, o):
        qs = [self.quote(l.contract) for l in o.legs]
        for l, q in zip(o.legs, qs):
            if q is not None and self.stale(q):   # one old leg makes the whole net old
                self._note_stale(o, l.contract.to_compact(), q.ts)
                return
        cf = simulate_combo(o, qs, self.cfg.fill)
        if not cf.fills:
            return
        n = o.remaining()
        cash = realized = fees = 0
        legs = JsonArr()
        for i, l in enumerate(o.legs):
            c = default_contract(l.contract)
            q = n * l.ratio
            buy = side_of(l.intent) == Side.BUY
            fee = self.cfg.fees.fill_fee(q, True)
            tr = self.ledger.trade(self.now, option_instrument(l.contract), c.multiplier, q if buy else -q, cf.leg_prices[i], fee,
                                   '%s combo %d' % (l.intent, o.id))
            cash += tr.cash
            realized += tr.realized
            fees += fee
            legs.push(JsonObj().add('symbol', l.contract.to_compact()).add('intent', l.intent).add('qty', q)
                      .money('price', cf.leg_prices[i]).money('fee', fee).money('bid', qs[i].bid).money('ask', qs[i].ask)
                      .add('position', self.ledger.position(option_instrument(l.contract))))
            if is_open(l.intent):
                self._schedule_expiry(c)
        self.journal_cash += cash
        o.filled += n
        o.filled_value += n * cf.net
        o.fees += fees
        o.state, o.reserved = OrderState.FILLED, 0
        f = (JsonObj().add('order_id', o.id).add('symbol', 'COMBO').add('intent', 'COMBO').add('qty', n).money('net', cf.net)
             .money('fee', fees).money('cash', cash).money('realized', realized).add('legs', legs).add('filled', o.filled)
             .add('remaining', o.remaining()).add('state', o.state).add('decision', _decision_obj(o.decision)))
        self.journal.append(self.now, 'fill', f)

    def cancel(self, order_id, why='cancel requested'):
        o = self.orders.get(order_id)
        if o is None or not working(o.state):
            self.journal.append(self.now, 'cancel_refused', JsonObj().add('order_id', order_id)
                                .add('reason', 'unknown order' if o is None else 'order not working'))
            return False
        o.state, o.reason, o.reserved = OrderState.CANCELLED, why, 0
        self.journal.append(self.now, 'cancelled', JsonObj().add('order_id', o.id).add('filled', o.filled)
                            .add('unfilled', o.remaining()).add('reason', why))
        return True

    def _end_orders(self, state, why, which):
        for oid in sorted(self.orders):
            o = self.orders[oid]
            if not working(o.state) or not which(o):
                continue
            o.state, o.reason, o.reserved = state, why, 0
            self.journal.append(self.now, 'expired' if state == OrderState.EXPIRED else 'cancelled',
                                JsonObj().add('order_id', o.id).add('filled', o.filled).add('unfilled', o.remaining()).add('reason', why))

    # ---- timers ----
    def _push_timer(self, ts, name):
        self.queue.push(ts, Timer(self.next_timer_id, name))
        self.next_timer_id += 1

    def _schedule_close(self, t):
        d, _ = utc_to_eastern_date(t)
        name = 'close:' + date_text(d)
        if name in self.timers:
            return
        self.timers.add(name)
        # One second after the close (4:00 PM, 1:00 PM on an early close), so prints stamped at the close are seen first
        close = market_close_minute(d)
        self._push_timer(eastern_to_utc(d, close // 60, close % 60, 1), name)

    def _schedule_expiry(self, c):
        name = 'expiry:%s:%s' % (date_text(c.id.expiry), c.settle_time.value)
        if name in self.timers:
            return
        self.timers.add(name)
        self._push_timer(expiry_cutoff(c) + K_NS_PER_SECOND, name)
        d, _ = utc_to_eastern_date(self.now)
        i = 0
        while i < 400 and not (c.id.expiry < d):
            if weekday(d) not in (0, 6):
                self._schedule_close(eastern_to_utc(d, 12, 0))
            i += 1
            d = add_days(d, 1)

    def _on_timer(self, t):
        n = t.name
        if n.startswith('cancel:'):
            digits = ''
            for ch in n[7:]:
                if not ch.isdigit():
                    break
                digits += ch
            self.cancel(int(digits) if digits else 0)
        elif n.startswith('close:'):
            d = parse_date(n[6:])
            self._end_orders(OrderState.EXPIRED, 'day order expired at the close',
                             lambda o: o.tif == 'DAY' and not (d < utc_to_eastern_date(o.created)[0]))
            if self.cfg.early.enabled:
                self._early_assignments(d)
            if self.cfg.account_type == 'margin':
                self._margin_check()
            self._write_snapshot('end_of_day')
        elif n.startswith('expiry:'):
            d = parse_date(n[7:17])
            self._settle_expiry(d, SettlementTime.AM if n[18:] == 'am' else SettlementTime.PM)

    # ---- expiry ----
    def _settle_contracts(self, inst, qty, s, event, why):
        occ, _ = parse_occ(inst[2:])
        c = default_contract(occ)
        k = occ.strike_milli * 10
        intrinsic = max(s - k, 0) if occ.right == OptionRight.CALL else max(k - s, 0)
        f = JsonObj().add('symbol', occ.to_compact()).add('qty', qty).money('strike', k).money('settlement_price', s).money('intrinsic', intrinsic)
        if why:
            f.add('reason', why)
        longpos = qty > 0
        if c.settlement == Settlement.CASH:
            tr = self.ledger.trade(self.now, inst, c.multiplier, -qty, intrinsic, 0, event)
            self.journal_cash += tr.cash
            f.money('cash', tr.cash).money('realized', tr.realized)
        else:
            close = self.ledger.trade(self.now, inst, c.multiplier, -qty, intrinsic, 0, event)
            shares = qty * c.multiplier * (1 if occ.right == OptionRight.CALL else -1)
            fee = self.cfg.fees.exercise_fee if longpos else self.cfg.fees.assignment_fee
            stock = self.ledger.trade(self.now, stock_instrument(c.underlying), 1, shares, s, fee, event + ' shares')
            self.journal_cash += close.cash + stock.cash
            (f.add('shares', shares).add('underlying', c.underlying).money('fee', fee).money('cash', close.cash + stock.cash)
             .money('realized', close.realized + stock.realized).add('share_position', self.ledger.position(stock_instrument(c.underlying))))
        return f

    def _settle_expiry(self, d, st):
        def which(o):
            if o.combo():
                return any(l.contract.expiry == d and default_contract(l.contract).settle_time == st for l in o.legs)
            return o.contract.expiry == d and default_contract(o.contract).settle_time == st
        self._end_orders(OrderState.EXPIRED, 'contract expired', which)
        for inst in self.ledger.open_instruments():
            if not inst.startswith('O:'):
                continue
            occ, _ = parse_occ(inst[2:])
            if occ is None or occ.expiry != d:
                continue
            c = default_contract(occ)
            if c.settle_time != st:
                continue
            qty = self.ledger.position(inst)
            if qty == 0:
                continue
            s = self.spot(c.underlying)
            have = s is not None
            s = s if have else 0
            k = occ.strike_milli * 10
            intrinsic = 0 if not have else (max(s - k, 0) if occ.right == OptionRight.CALL else max(k - s, 0))
            if intrinsic >= 100:
                ev = 'cash_settlement' if c.settlement == Settlement.CASH else ('exercise' if qty > 0 else 'assignment')
                f = self._settle_contracts(inst, qty, s, ev, '')
                f.add('settlement_price_time', eastern_iso(self.spot_times.get(c.underlying, 0)))
                self.journal.append(self.now, ev, f)
            else:
                f = JsonObj().add('symbol', occ.to_compact()).add('qty', qty).money('strike', k)
                if have:
                    f.money('settlement_price', s).add('settlement_price_time', eastern_iso(self.spot_times.get(c.underlying, 0)))
                else:
                    f.null('settlement_price')
                f.money('intrinsic', intrinsic)
                tr = self.ledger.trade(self.now, inst, c.multiplier, -qty, 0, 0, 'expired worthless')
                self.journal_cash += tr.cash
                f.money('realized', tr.realized)
                if not have:
                    f.add('note', 'no settlement price: expired worthless')
                self.journal.append(self.now, 'expired_worthless', f)

    def _early_assignments(self, d):
        nxt = add_days(d, 1)
        while weekday(nxt) in (0, 6):
            nxt = add_days(nxt, 1)
        for inst in self.ledger.open_instruments():
            if not inst.startswith('O:'):
                continue
            qty = self.ledger.position(inst)
            if qty >= 0:
                continue
            occ, _ = parse_occ(inst[2:])
            if occ is None:
                continue
            c = default_contract(occ)
            if c.exercise != ExerciseStyle.AMERICAN or occ.expiry == d:
                continue
            s = self.spot(c.underlying)
            if s is None:
                continue
            k = occ.strike_milli * 10
            intrinsic = max(s - k, 0) if occ.right == OptionRight.CALL else max(k - s, 0)
            if intrinsic < 100:
                continue
            time_value = max(self.mark(occ).price - intrinsic, 0)
            p, why = 0.0, ''
            if occ.right == OptionRight.CALL:
                for dv in self.cfg.dividends:
                    if dv.ticker == c.underlying and dv.ex_date == nxt and time_value < dv.amount:
                        p = self.cfg.early.p_dividend
                        why = 'dividend %s goes ex %s, time value %s' % (money_text(dv.amount), date_text(nxt), money_text(time_value))
            if p == 0 and time_value < self.cfg.early.deep_time_value:
                p = self.cfg.early.p_deep_itm
                why = 'deep in the money, time value ' + money_text(time_value)
            if p <= 0:
                continue
            assigned = sum(1 for _ in range(-qty) if self.rng.uniform() < p)
            if assigned == 0:
                continue
            f = self._settle_contracts(inst, -assigned, s, 'early_assignment', why)
            f.add('probability', float(p))
            self.journal.append(self.now, 'early_assignment', f)

    def _margin_check(self):
        a = self.account()
        if a.margin_call and not self.margin_call:
            self.journal.append(self.now, 'margin_call', JsonObj().money('equity', a.equity)
                                .money('maintenance', a.maintenance_requirement).money('deficit', -a.excess))
        elif not a.margin_call and self.margin_call:
            self.journal.append(self.now, 'margin_call_met', JsonObj().money('excess', a.excess))
        self.margin_call = a.margin_call

    # ---- marks, positions, account ----
    def mark(self, c):
        m = Mark()
        q = self.quote(c)
        if q is not None and q.bid > 0 and q.ask > 0:
            m.price, m.source = _cdiv(q.bid + q.ask, 2), 'stale' if self.stale(q) else 'mid'   # stale: no reason to trade
            return m
        ct = default_contract(c)
        s = self.spot(ct.underlying)
        if s is not None:
            t = years_to_expiry(self.now, ct)
            m.price = llround(bsm_price(BsmInputs(s / 10000.0, c.strike_milli / 1000.0, t, self.cfg.rate, 0.0, self.cfg.model_vol,
                                                  c.right.value)) * 10000.0)
            m.source = 'model'
            return m
        if q is not None and q.last > 0:
            m.price, m.source = q.last, 'last'
        return m

    def positions(self):
        out = []
        for inst in self.ledger.open_instruments():
            p = PositionView(inst, self.ledger.position(inst), self.ledger.multiplier(inst), self.ledger.basis(inst))
            if inst.startswith('O:'):
                occ, _ = parse_occ(inst[2:])
                if occ is not None:
                    p.mark = self.mark(occ)
            else:
                s = self.spot(inst[2:])
                if s is not None:
                    p.mark = Mark(s, 'last')
            p.market_value = p.qty * p.mark.price * p.multiplier
            p.unrealized = p.market_value - p.basis
            out.append(p)
        return out

    def account(self):
        a = AccountSummary(type=self.cfg.account_type, cash=self.ledger.cash(), collateral=self._collateral(), reserved=self._reserved_total())
        for p in self.positions():
            a.market_value += p.market_value
            a.unrealized += p.unrealized
            if p.instrument.startswith('O:') and p.qty > 0:
                a.long_option_value += p.market_value
            if p.mark.source != 'mid' and p.instrument.startswith('O:'):
                a.model_marks = True
        a.equity = a.cash + a.market_value
        a.realized = self.ledger.realized_pnl()
        a.fees = self.ledger.fees_paid()
        if self.cfg.account_type == 'margin':
            m = self._margin_now()
            a.initial_requirement, a.maintenance_requirement = m.initial(), m.maintenance()
            a.excess = a.equity - a.long_option_value - a.maintenance_requirement
            a.margin_call = a.excess < 0
            a.buying_power = a.equity - a.long_option_value - a.initial_requirement - a.reserved
        else:
            a.buying_power = a.cash - a.collateral - a.reserved
        return a

    # ---- the windows' helpers: snapshot, restore, model book, Greeks, preview, replace ----
    def _stamp_live(self):
        if self.cfg.live:
            self.now = max(self.now, self.clock.now())

    def snapshot_now(self):
        """Write a snapshot line now: the books after orders taken outside run()."""
        with self.mutex:
            self._stamp_live()
            self._write_snapshot('snapshot')

    def try_snapshot_now(self):
        """A snapshot line now if the session's lock is free (a core busy in a model run is not waited for)."""
        if not self.mutex.acquire(blocking=False):
            return False
        try:
            self._stamp_live()
            self._write_snapshot('snapshot')
        finally:
            self.mutex.release()
        return True

    def submit_now(self, o):
        with self.mutex:
            self._stamp_live()
            return self.submit(o)

    def cancel_now(self, order_id):
        with self.mutex:
            self._stamp_live()
            return self.cancel(order_id, 'cancel requested')

    def restore(self, ledger, working_orders, next_order_id, check):
        """The books and working orders recovered from a journal (ooa.trading.recovery), before run()."""
        self.ledger = copy.deepcopy(ledger)
        self.journal_cash = self.ledger.cash()
        for o in working_orders:
            self.orders[o.id] = copy.deepcopy(o)
            if o.tif == 'DAY':
                self._schedule_close(self.now)
        self.next_order_id = max(self.next_order_id, next_order_id)
        for inst in self.ledger.open_instruments():
            if inst.startswith('O:'):
                occ, _ = parse_occ(inst[2:])
                if occ is not None:
                    self._schedule_expiry(default_contract(occ))
        for o in self.orders.values():
            o.reserved = self._reserve_for(o, o.remaining()) if working(o.state) else 0
        self.journal.append(self.now, 'restart', JsonObj().money('cash', self.ledger.cash())
                            .add('positions', len(self.ledger.open_instruments()))
                            .add('working_orders', len(working_orders)).add('check', check))

    def model_book(self):
        """Each position with its market state: spot, the IV of its mark (else the model vol), time, rate."""
        out = []
        for v in self.positions():
            mp, ms = ModelPosition(name=v.instrument, qty=float(v.qty)), MarketState(r=self.cfg.rate)
            if v.instrument.startswith('S:'):
                mp.stock, mp.multiplier = True, 1.0
                ms.spot = v.mark.price / 10000.0
            else:
                occ, _ = parse_occ(v.instrument[2:])
                if occ is None:
                    continue
                c = default_contract(occ)
                sp = self.spot(c.underlying)
                if sp is None:
                    continue
                mp.right, mp.strike, mp.multiplier = occ.right.value, occ.strike_milli / 1000.0, float(c.multiplier)
                ms.spot = sp / 10000.0
                ms.t = years_to_expiry(self.now, c)
                iv = bsm_implied_vol(v.mark.price / 10000.0, BsmInputs(ms.spot, mp.strike, ms.t, ms.r, 0, 0, occ.right.value))
                ms.vol = iv.sigma if iv.status == IvStatus.OK else self.cfg.model_vol
            out.append((mp, ms))
        return out

    def greeks(self):
        return greeks_of(self.model_book())

    def preview(self, s):
        pv = OrderPreview()
        o, bad = self._make_order(s)
        o.id = 0
        if not bad:
            bad = self._validate_stock(o) if o.is_stock() else self._validate_combo(o) if o.combo() else self._validate(o)
        pv.reason, pv.ok = bad, not bad
        a = self.account()
        margin = self.cfg.account_type == 'margin'
        pv.bp_before = a.buying_power
        pv.requirement_before = a.initial_requirement if margin else a.collateral
        pv.greeks_before = self.greeks()
        if o.is_stock():   # shares: no option legs; the fill, the cash, buying power, the delta after and the payoff
            buy = side_of(o.intent) == Side.BUY
            px = o.limit if o.type == OrderType.LIMIT else self._stock_price(o.stock, buy)
            n = o.quantity
            pv.net = px if buy else -px
            pv.fees = self.cfg.fees.stock_fee(n)
            pv.cash_change = (-1 if buy else 1) * n * px - pv.fees
            pv.greeks_after = copy.copy(pv.greeks_before)
            pv.greeks_after.delta += n if buy else -n
            if margin:
                pv.bp_after = self._margin_bp_after(o, n) - self._reserved_total()
                inp = MarginInputs()
                for p in self.positions():
                    if p.instrument.startswith('O:'):
                        occ, _ = parse_occ(p.instrument[2:])
                        if occ is not None:
                            inp.options.append(MarginPosition(occ, p.qty, p.multiplier, p.mark.price))
                    else:
                        inp.shares[p.instrument[2:]] = inp.shares.get(p.instrument[2:], 0) + p.qty
                inp.shares[o.stock] = inp.shares.get(o.stock, 0) + (n if buy else -n)
                inp.spots = dict(self.spots)
                pv.requirement_after = compute_margin(inp).initial()
            else:
                pv.bp_after = pv.bp_before + pv.cash_change
                pv.requirement_after = pv.requirement_before
            sp = self.spots.get(o.stock, 0)
            if sp > 0:
                pl = PayoffLeg(stock=True, qty=float(n if buy else -n), multiplier=1, entry=px / 10000.0)
                pv.payoff = summarize([pl], sp / 10000.0 * 0.6, sp / 10000.0 * 1.4, 300)
            return pv
        legs = o.legs if o.combo() else [OrderLeg(o.contract, o.intent, 1)]
        book = self.model_book()
        pay = []
        horizon = Date(9999, 12, 31)
        for l in legs:
            if l.contract.expiry < horizon:
                horizon = l.contract.expiry
        collateral_change = 0
        f = self.cfg.fill
        for l in legs:
            if not l.contract.valid():
                continue
            q = self.quote(l.contract)
            buy = side_of(l.intent) == Side.BUY
            n = o.quantity * l.ratio
            if not o.combo() and o.type in (OrderType.LIMIT, OrderType.STOP_LIMIT):
                px = o.limit
            elif not o.combo() and o.type == OrderType.STOP:
                px = o.stop
            elif q is None:
                px = 0
            else:
                px = q.ask + f.slippage_ticks * f.tick if buy else max(q.bid - f.slippage_ticks * f.tick, 0)
            c = default_contract(l.contract)
            fee = self.cfg.fees.fill_fee(n, True)
            pv.legs.append(PreviewLeg(l.contract, l.intent, n, px, q.bid if q is not None else 0, q.ask if q is not None else 0))
            pv.net += (1 if buy else -1) * px * l.ratio
            pv.fees += fee
            pv.cash_change += (-1 if buy else 1) * n * px * c.multiplier - fee
            if l.contract.right == OptionRight.PUT and not margin:
                k = l.contract.strike_milli * 10 * c.multiplier * n
                if l.intent == Intent.STO:
                    collateral_change += k
                if l.intent == Intent.BTC:
                    collateral_change -= k
            mp = ModelPosition(option_instrument(l.contract), False, l.contract.right.value, l.contract.strike_milli / 1000.0,
                               float(n if buy else -n), float(c.multiplier))
            iv = self.cfg.model_vol
            sp = self.spot(c.underlying)
            if sp is not None:
                ms = MarketState(sp / 10000.0, 0.0, years_to_expiry(self.now, c), self.cfg.rate, 0.0)
                mk = self.mark(l.contract)
                r = bsm_implied_vol(mk.price / 10000.0, BsmInputs(ms.spot, mp.strike, ms.t, ms.r, 0, 0, mp.right))
                if r.status == IvStatus.OK:
                    iv = r.sigma
                ms.vol = iv
                book.append((mp, ms))
            t_after = 0.0 if l.contract.expiry == horizon else (
                days_from_civil(l.contract.expiry) - days_from_civil(horizon)) / 365.0
            pay.append(PayoffLeg(False, l.contract.right, mp.strike, mp.qty, float(c.multiplier), px / 10000.0, t_after, iv,
                                 self.cfg.rate))
        pv.greeks_after = greeks_of(book)
        if margin:
            pv.bp_after = self._margin_bp_after(o, o.quantity) - self._reserved_total() if pv.ok or o.quantity > 0 else pv.bp_before
            inp = MarginInputs()
            opts = {}
            for p, _ in book:
                if not p.stock:
                    occ, _ = parse_occ(p.name[2:])
                    if occ is None:
                        continue
                    mpos = opts.setdefault(p.name, MarginPosition())
                    mpos.contract = occ
                    mpos.multiplier = int(p.multiplier)
                    mpos.qty += int(p.qty)
                    mpos.mark = self.mark(occ).price
                else:
                    inp.shares[p.name[2:]] = inp.shares.get(p.name[2:], 0) + int(p.qty)
            inp.options = [opts[k] for k in sorted(opts)]
            inp.spots = dict(self.spots)
            pv.requirement_after = compute_margin(inp).initial()
        else:
            pv.bp_after = pv.bp_before + pv.cash_change - collateral_change
            pv.requirement_after = pv.requirement_before + collateral_change
        lo, hi = 1e300, 0.0
        if legs:
            sp = self.spot(default_contract(legs[0].contract).underlying)
            if sp is not None:
                lo, hi = min(lo, sp / 10000.0), max(hi, sp / 10000.0)
        for l in pay:
            lo, hi = min(lo, l.strike), max(hi, l.strike)
        if hi > 0:
            pv.payoff = summarize(pay, lo * 0.6, hi * 1.4, 300)
        return pv

    def replace_now(self, order_id, qty, limit, stop):
        """Cancel + a new order with the changes (qty / limit / stop when > 0; limit when != 0): (new id, why) or
        (0, why)."""
        with self.mutex:
            self._stamp_live()
            return self._replace(order_id, qty, limit, stop)

    def _replace(self, order_id, qty, limit, stop):
        old = self.orders.get(order_id)
        if old is None or not working(old.state):
            return 0, 'unknown order' if old is None else 'order not working'
        s = OrderSubmit(contract=old.contract, intent='COMBO' if old.combo() else old.intent,
                        legs=[OrderLegSpec(l.contract, l.intent, l.ratio) for l in old.legs])
        s.quantity = (qty if qty > 0 else old.quantity) - old.filled
        if s.quantity <= 0:
            return 0, 'the new quantity is not above what has filled'
        s.type = old.type
        s.limit = limit if limit != 0 else old.limit
        s.stop = stop if stop > 0 else old.stop
        s.tif, s.tag = old.tif, old.tag
        s.decision = list(old.decision) + [('replaces', str(order_id))]
        self.cancel(order_id, 'replaced')
        self.journal.append(self.now, 'replace', JsonObj().add('order_id', order_id).add('qty', s.quantity)
                            .money('limit', s.limit).money('stop', s.stop))
        id = self.submit(s)
        n = self.order(id)
        return id, (n.reason if n is not None and n.state == OrderState.REJECTED else '')

    def _write_snapshot(self, event):
        a = self.account()
        pos = JsonArr()
        for p in self.positions():
            pos.push(JsonObj().add('instrument', p.instrument).add('qty', p.qty).add('multiplier', p.multiplier).money('basis', p.basis)
                     .money('mark', p.mark.price).add('mark_source', p.mark.source).money('market_value', p.market_value)
                     .money('unrealized', p.unrealized))
        f = (JsonObj().add('account', a.type).money('cash', a.cash).money('collateral', a.collateral).money('reserved', a.reserved)
             .money('buying_power', a.buying_power).money('market_value', a.market_value).money('equity', a.equity)
             .money('realized', a.realized).money('unrealized', a.unrealized).money('fees', a.fees).add('model_marks', a.model_marks))
        if a.type == 'margin':
            (f.money('initial_requirement', a.initial_requirement).money('maintenance_requirement', a.maintenance_requirement)
             .money('excess', a.excess).add('margin_call', a.margin_call))
        f.add('positions', pos)
        self.journal.append(self.now, event, f)
        if event == 'end_of_day':
            d = DaySummary(date_text(utc_to_eastern_date(self.now)[0]), a.equity, a.cash, a.realized, a.unrealized, a.fees)
            if self.history and self.history[-1].date == d.date:
                self.history[-1] = d
            else:
                self.history.append(d)
            self.close_states = {p.name: (p, m) for p, m in self.model_book()}

    def _check_if_changed(self):
        """The invariants hold over the ledger and the orders, which change only with a journal line or a ledger
        transaction: the full check runs only after a change, and after every event while one is broken."""
        state = (self.journal.lines, len(self.ledger.transactions()), len(self.orders))
        if not getattr(self, '_check_failed', False) and state == getattr(self, '_checked', None):
            return
        before = len(self.violations)
        self._check()
        self._check_failed = len(self.violations) != before
        self._checked = (self.journal.lines, len(self.ledger.transactions()), len(self.orders))

    def _check(self):
        why = self.ledger.check()
        if not why and self.ledger.cash() != self.journal_cash:
            why = 'journal cash %s != ledger cash %s' % (money_text(self.journal_cash), money_text(self.ledger.cash()))
        if not why:
            for oid in sorted(self.orders):
                o = self.orders[oid]
                if o.filled < 0 or o.filled > o.quantity:
                    why = 'order %d filled out of range' % o.id
                elif o.reserved < 0:
                    why = 'order %d negative reserve' % o.id
                elif not working(o.state) and o.reserved != 0:
                    why = 'order %d holds cash after it ended' % o.id
                elif o.state == OrderState.FILLED and o.filled != o.quantity:
                    why = 'order %d filled state mismatch' % o.id
                if why:
                    break
        if not why:
            basis = sum(self.ledger.basis(i) for i in self.ledger.open_instruments())
            if self.ledger.cash() + basis != self.ledger.capital() + self.ledger.realized_pnl() - self.ledger.fees_paid():
                why = 'cash + basis != capital + realized - fees'
        if why:
            self.violations.append(eastern_iso(self.now) + ': ' + why)
            self.journal.append(self.now, 'invariant_violation', JsonObj().add('reason', why))


# ---- the orders script ----
def load_orders_csv(path):
    """([(ts, OrderSubmit)], '') or (None, why): time,intent,symbol,qty[,type,limit,tif,tag,decision,stop]."""
    try:
        lines = open(path).read().split('\n')
    except OSError:
        return None, 'cannot open ' + path
    if lines and lines[-1] == '':
        lines.pop()
    out, header = [], False
    for n, line in enumerate(lines, 1):
        if line.endswith('\r'):
            line = line[:-1]
        if not line or line[0] == '#':
            continue
        if not header:
            header = True
            if line.startswith('time,'):
                continue
        f = line.split(',')

        def bad(w):
            return None, '%s:%d: %s' % (path, n, w)
        if len(f) < 4:
            return bad('expected time,intent,symbol,qty[,type,limit,tif,tag,decision,stop]')
        f = (f + [''] * 10)[:10]
        ts = parse_time(f[0])
        if ts is None:
            return bad('bad time')
        o = OrderSubmit(intent=f[1])
        if o.intent == 'COMBO':
            for l in f[2].split('|'):
                colon, star = l.find(':'), l.find('*')
                if colon < 0:
                    return bad('combo leg must be INTENT:SYMBOL[*RATIO]')
                intent = l[:colon]
                if parse_intent(intent) is None:
                    return bad('bad leg intent')
                occ, _ = parse_occ(l[colon + 1:star] if star >= 0 else l[colon + 1:])
                if occ is None:
                    return bad('bad leg OCC symbol')
                ratio = 1
                if star >= 0:
                    digits = ''
                    for ch in l[star + 1:].lstrip(' '):
                        if not (ch.isdigit() or (not digits and ch in '+-')):
                            break
                        digits += ch
                    try:
                        ratio = int(digits)
                    except ValueError:
                        ratio = 0
                if ratio <= 0:
                    return bad('bad leg ratio')
                o.legs.append(OrderLegSpec(occ, intent, ratio))
            o.contract = o.legs[0].contract
        else:
            i = parse_intent(o.intent)
            if i is None:
                return bad('intent must be BTO, STO, BTC, STC or COMBO')
            if f[2].startswith('S:') and len(f[2]) > 2:   # shares (12/06/2026): S:TICKER
                o.stock = f[2][2:]
            else:
                occ, _ = parse_occ(f[2])
                if occ is None:
                    return bad('bad OCC symbol or S:TICKER')
                o.contract = occ
            o.side = side_of(i)
        q = f[3]
        if not q or not (q.lstrip('+-').isdigit() if q else False) or int(q) <= 0:
            return bad('bad quantity')
        o.quantity = int(q)
        o.type = f[4]
        if o.type and o.type not in ('market', 'limit', 'stop', 'stop_limit'):
            return bad('type must be market, limit, stop or stop_limit')
        if f[5]:
            v = parse_money(f[5])
            if v is None:
                return bad('bad limit')
            o.limit = v
        if o.type in ('limit', 'stop_limit') and not f[5]:
            return bad('limit price missing')
        if f[9]:
            v = parse_money(f[9])
            if v is None:
                return bad('bad stop')
            o.stop = v
        if o.type in ('stop', 'stop_limit') and o.stop <= 0:
            return bad('stop price missing')
        o.tif = f[6] or 'DAY'
        o.tag = f[7]
        for kv in f[8].split(';') if f[8] else []:
            if kv:
                eq = kv.find('=')
                o.decision.append((kv[:eq] if eq >= 0 else kv, kv[eq + 1:] if eq >= 0 else ''))
        out.append((ts, o))
    return out, ''
