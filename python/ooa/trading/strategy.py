# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The strategy hook and the example options-flow strategy (port of cpp/src/trading/strategy).

    attach_strategy(session, strategy)   the strategy sees every event (on_event) and each day's close (on_close)
    options_read(quotes, spot, now)      call / put volume, ratios, near the money and near expiry reads, the tags
    read_tag(calls, puts)                thin (< 500), heavy_calls (3x), heavy_puts (3x), balanced
    FlowStrategy(underlyings)            buys one contract on a heavy call (put) read of both the 30 and the 7 day
                                         flow; exits at +50%, -50% or one day before expiry

`python3 -m ooa.trading.run ... --strategy flow[:T1,T2]` attaches it, as ooa_prod's `ooa run --strategy`.
"""
from ..core.calendar import days_from_civil, parse_date, utc_to_eastern_date
from ..core.event_queue import EventType, OrderSubmit
from ..core.money import money_text
from ..core.occ import OccSymbol, OptionRight
from ..core.types import K_NS_PER_SECOND
from .orders import OrderState
from .session import option_instrument, stock_instrument


class StrategyContext:
    def __init__(self, s):
        self._s = s

    def submit(self, o):
        return self._s.submit(o)

    def cancel(self, id):
        return self._s.cancel(id)

    def quotes_of(self, underlying):
        return self._s.quotes_of(underlying)

    def quote(self, c):
        return self._s.quote(c)

    def spot(self, t):
        return self._s.spot(t)

    def mark(self, c):
        return self._s.mark(c)

    def quote_age_on(self):
        return self._s.cfg.max_quote_age_sec > 0

    def quote_age_sec(self, q):
        return self._s.quote_age_sec(q)

    def stale(self, q):
        return self._s.stale(q)

    def stale_at(self, q, at):
        return self._s.stale_at(q, at)

    def wall_now(self):
        """Live: the session's clock to the wall clock (after a slow model run)."""
        self._s.wall_now()

    def stock_stale(self, t):
        return self._s.stock_stale(t)

    def position(self, c):
        return self._s.ledger.position(option_instrument(c))

    # Shares (12/06/2026): the position in a ticker's stock and its last (bid, ask, last) quote (None: none seen)
    def stock_position(self, t):
        return self._s.ledger.position(stock_instrument(t))

    def stock_quote(self, t):
        return self._s.stock_quote(t)

    def account(self):
        return self._s.account()

    def order(self, id):
        return self._s.order(id)

    def now(self):
        return self._s.now


class Strategy:
    def name(self):
        raise NotImplementedError

    def on_event(self, ctx, e):
        pass

    def on_close(self, ctx, d):
        pass


def attach_strategy(s, strategy):
    def hook(ss, e, now):
        ctx = StrategyContext(ss)
        strategy.on_event(ctx, e)
        if e.type() == EventType.TIMER:
            n = e.payload.name
            if n.startswith('close:'):
                d = parse_date(n[6:])
                if d is not None:
                    strategy.on_close(ctx, d)
    s.hook = hook


def read_tag(calls, puts):
    if calls + puts < 500:
        return 'thin'
    if calls >= 3 * max(puts, 1):
        return 'heavy_calls'
    if puts >= 3 * max(calls, 1):
        return 'heavy_puts'
    return 'balanced'


class OptionsRead:
    def __init__(self):
        self.call_volume = self.put_volume = 0
        self.call_put_ratio = self.put_share = 0.0
        self.ntm_calls = self.ntm_puts = 0
        self.top_call, self.top_put = OccSymbol(), OccSymbol()
        self.has_top_call = self.has_top_put = False
        self.tag = 'thin'
        self.near_call_volume = self.near_put_volume = 0
        self.near_ratio = 0.0
        self.near_tag = 'thin'
        self.near_top = OccSymbol()
        self.has_near_top = False
        self.near_top_distance_pct = 0.0


def options_read(quotes, spot, now, max_days=30):
    r = OptionsRead()
    today = utc_to_eastern_date(now)[0]
    top_c = top_p = top_n = -1
    for q in quotes:
        if q.volume <= 0:
            continue
        days = days_from_civil(q.contract.expiry) - days_from_civil(today)
        if days < 0 or days > max_days:
            continue
        call = q.contract.right == OptionRight.CALL
        strike = q.contract.strike_milli * 10.0
        ntm = spot > 0 and abs(strike - spot) <= 0.10 * spot and days <= 14
        if call:
            r.call_volume += q.volume
        else:
            r.put_volume += q.volume
        if ntm:
            if call:
                r.ntm_calls += q.volume
            else:
                r.ntm_puts += q.volume
        if call and q.volume > top_c:
            top_c, r.top_call, r.has_top_call = q.volume, q.contract, True
        if not call and q.volume > top_p:
            top_p, r.top_put, r.has_top_put = q.volume, q.contract, True
        if days <= 7:
            if call:
                r.near_call_volume += q.volume
            else:
                r.near_put_volume += q.volume
            if q.volume > top_n:
                top_n, r.near_top, r.has_near_top = q.volume, q.contract, True
                r.near_top_distance_pct = (strike - spot) / spot * 100.0 if spot > 0 else 0
    r.call_put_ratio = r.call_volume / r.put_volume if r.put_volume else (99.0 if r.call_volume else 0.0)
    tot = r.call_volume + r.put_volume
    r.put_share = r.put_volume / tot if tot else 0.0
    r.tag = read_tag(r.call_volume, r.put_volume)
    r.near_ratio = r.near_call_volume / r.near_put_volume if r.near_put_volume else (99.0 if r.near_call_volume else 0.0)
    r.near_tag = read_tag(r.near_call_volume, r.near_put_volume)
    return r


def _num(v):
    return '%.3g' % v


class _Held:
    def __init__(self, contract, entry, entry_order, exiting):
        self.contract, self.entry, self.entry_order, self.exiting = contract, entry, entry_order, exiting


class FlowStrategy(Strategy):
    def __init__(self, underlyings=None, eval_minutes=30):
        self.underlyings = list(underlyings or [])
        self.eval_minutes = eval_minutes
        self.last_eval = {}
        self.held = {}

    def name(self):
        return 'flow'

    def on_event(self, ctx, e):
        if e.type() != EventType.UNDERLYING:
            return
        u = e.payload.symbol
        if self.underlyings and u not in self.underlyings:
            return
        self._manage(ctx, u)
        t = self.last_eval.get(u)
        if t is not None and ctx.now() - t < self.eval_minutes * 60 * K_NS_PER_SECOND:
            return
        self.last_eval[u] = ctx.now()
        self._evaluate(ctx, u)

    def _manage(self, ctx, u):
        h = self.held.get(u)
        if h is None:
            return
        entry = ctx.order(h.entry_order)
        if entry is None:
            return
        if entry.state in (OrderState.REJECTED, OrderState.EXPIRED, OrderState.CANCELLED):
            if entry.filled == 0:
                del self.held[u]
            return
        pos = ctx.position(h.contract)
        if pos <= 0:
            if h.exiting or entry.state == OrderState.FILLED:
                del self.held[u]
            return
        if h.entry == 0:
            h.entry = entry.average_price()
        if h.exiting:
            return
        m = ctx.mark(h.contract)
        days_left = days_from_civil(h.contract.expiry) - days_from_civil(utc_to_eastern_date(ctx.now())[0])
        why = ''
        if m.price >= _cdiv(h.entry * 3, 2):
            why = 'target +50%'
        elif m.price <= _cdiv(h.entry, 2):
            why = 'stop -50%'
        elif days_left <= 1:
            why = 'one day to expiry'
        if not why:
            return
        o = OrderSubmit(contract=h.contract, quantity=pos, intent='STC', tag='flow',
                        decision=[('strategy', 'flow'), ('exit', why), ('entry', money_text(h.entry)),
                                  ('mark', money_text(m.price)), ('mark_source', m.source)])
        ctx.submit(o)
        h.exiting = True

    def _evaluate(self, ctx, u):
        if u in self.held:
            return
        spot = ctx.spot(u)
        if spot is None:
            return
        qs = ctx.quotes_of(u)
        r = options_read(qs, spot, ctx.now())
        bull = r.tag == 'heavy_calls' and r.near_tag == 'heavy_calls'
        bear = r.tag == 'heavy_puts' and r.near_tag == 'heavy_puts'
        if not bull and not bear:
            return
        want = OptionRight.CALL if bull else OptionRight.PUT
        today = days_from_civil(utc_to_eastern_date(ctx.now())[0])
        best = None
        for q in qs:
            if q.contract.right != want or q.bid <= 0 or q.ask <= 0:
                continue
            if days_from_civil(q.contract.expiry) - today <= 2:
                continue
            if (best is None or q.contract.expiry < best.contract.expiry or
                    (q.contract.expiry == best.contract.expiry and
                     abs(q.contract.strike_milli * 10 - spot) < abs(best.contract.strike_milli * 10 - spot))):
                best = q
        if best is None:
            return
        o = OrderSubmit(contract=best.contract, quantity=1, intent='BTO', tag='flow', decision=[
            ('strategy', 'flow'), ('signal', 'heavy_calls' if bull else 'heavy_puts'), ('spot', money_text(spot)),
            ('call_volume', str(r.call_volume)), ('put_volume', str(r.put_volume)),
            ('call_put_ratio', _num(r.call_put_ratio)), ('put_share', _num(r.put_share)),
            ('ntm_calls', str(r.ntm_calls)), ('ntm_puts', str(r.ntm_puts)), ('tag', r.tag),
            ('top_call', r.top_call.to_compact() if r.has_top_call else ''),
            ('top_put', r.top_put.to_compact() if r.has_top_put else ''),
            ('near_call_volume', str(r.near_call_volume)), ('near_put_volume', str(r.near_put_volume)),
            ('near_ratio', _num(r.near_ratio)), ('near_tag', r.near_tag),
            ('near_top', r.near_top.to_compact() if r.has_near_top else ''),
            ('near_top_distance_pct', _num(r.near_top_distance_pct)),
            ('oi_change', 'unknown'), ('tape_side', 'unknown'), ('short_interest', 'unknown'),
            ('bid', money_text(best.bid)), ('ask', money_text(best.ask))])
        id = ctx.submit(o)
        ord_ = ctx.order(id)
        if ord_ is not None and ord_.state != OrderState.REJECTED:
            self.held[u] = _Held(best.contract, 0, id, False)


def _cdiv(a, b):
    """C++ integer division (truncates toward zero)."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def make_strategy(spec):
    if not spec.startswith('flow'):
        return None
    return FlowStrategy([x for x in spec[5:].split(',') if x] if len(spec) > 5 else [])
