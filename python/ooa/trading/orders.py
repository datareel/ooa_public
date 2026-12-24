# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Virtual orders, fees and the fill simulator (cpp/src/trading/orders).

Fills always come from the displayed quote, never the mid: buys at the ask + slippage, sells at the bid - slippage, a
limit caps the price, the quantity is capped by the displayed size when known; combos fill all or none at the net of
their legs. Opening orders face the liquidity floor (open interest / volume); closing orders never do."""
from dataclasses import dataclass, field
from typing import List, Tuple

from ..core.event_queue import Side
from ..core.money import parse_money
from ..core.occ import OccSymbol, OptionRight


class OrderState:
    NEW, ACCEPTED, REJECTED, PARTIALLY_FILLED, FILLED, CANCELLED, EXPIRED = (
        'new', 'accepted', 'rejected', 'partially_filled', 'filled', 'cancelled', 'expired')


class OrderType:
    MARKET, LIMIT, STOP, STOP_LIMIT = 'market', 'limit', 'stop', 'stop_limit'


class Intent:
    BTO, STO, BTC, STC = 'BTO', 'STO', 'BTC', 'STC'


def parse_intent(s):
    return s if s in ('BTO', 'STO', 'BTC', 'STC') else None


def is_open(i):
    return i in (Intent.BTO, Intent.STO)


def side_of(i):
    return Side.BUY if i in (Intent.BTO, Intent.BTC) else Side.SELL


def working(s):
    return s in (OrderState.ACCEPTED, OrderState.PARTIALLY_FILLED)


@dataclass
class OrderLeg:
    contract: OccSymbol = field(default_factory=OccSymbol)
    intent: str = Intent.BTO
    ratio: int = 1


@dataclass
class Order:
    id: int = 0
    contract: OccSymbol = field(default_factory=OccSymbol)
    intent: str = Intent.BTO
    type: str = OrderType.MARKET
    limit: int = 0
    stop: int = 0
    triggered: bool = False
    legs: List[OrderLeg] = field(default_factory=list)
    stock: str = ''   # a stock order: the ticker (contract unused; 12/06/2026)
    quantity: int = 0
    tif: str = 'DAY'
    tag: str = ''
    decision: List[Tuple[str, str]] = field(default_factory=list)
    state: str = OrderState.NEW
    filled: int = 0
    filled_value: int = 0
    fees: int = 0
    created: int = 0
    reason: str = ''
    reserved: int = 0

    def remaining(self):
        return self.quantity - self.filled

    def combo(self):
        return bool(self.legs)

    def is_stock(self):
        return bool(self.stock)

    def working_type(self):
        if self.type == OrderType.STOP:
            return OrderType.MARKET if self.triggered else OrderType.STOP
        if self.type == OrderType.STOP_LIMIT:
            return OrderType.LIMIT if self.triggered else OrderType.STOP_LIMIT
        return self.type

    def average_price(self):
        if not self.filled:
            return 0
        q = abs(self.filled_value) // abs(self.filled)   # C++ truncating division
        return q if (self.filled_value >= 0) == (self.filled >= 0) else -q


@dataclass
class FeeSchedule:
    per_contract: int = 6500
    min_per_order: int = 0
    regulatory_per_contract: int = 0
    exercise_fee: int = 0
    assignment_fee: int = 0
    per_share: int = 0   # stock orders (12/06/2026): commission per share (0: commission free)

    def stock_fee(self, n):
        return self.per_share * n

    def fill_fee(self, n, first):
        commission = self.per_contract * n
        if first:
            commission = max(commission, self.min_per_order)
        return commission + self.regulatory_per_contract * n

    def load(self, path):
        """Read "name = value" lines (dollars; '#' comments); '' or why. Only the names given change."""
        try:
            lines = open(path).read().split('\n')
        except OSError:
            return 'cannot read fee schedule ' + path
        vals = {}
        for line in lines:
            line = line.split('#', 1)[0].strip()
            if '=' in line:
                k, v = line.split('=', 1)
                vals[k.strip()] = v.strip()
        new = {}
        for name in ('per_contract', 'min_per_order', 'regulatory_per_contract', 'exercise_fee', 'assignment_fee', 'per_share'):
            if name not in vals:
                continue
            v = parse_money(vals[name])
            if v is None or v < 0:
                return '%s: bad value for %s' % (path, name)
            new[name] = v
        for k, v in new.items():
            setattr(self, k, v)
        return ''


@dataclass
class FillConfig:
    slippage_ticks: int = 0
    tick: int = 100
    cap_by_displayed_size: bool = True
    min_open_interest: int = 0
    min_volume: int = 0
    unknown_passes: bool = False
    # 12/14/2026 (off: legacy): a multi-leg order on one underlying and one expiry whose payoff at expiry is bounded
    # (a vertical, an iron condor, a butterfly) fills at a net inside that payoff range: a market order closing a
    # $5 wide credit spread never pays more than $5, one selling a debit spread never pays to sell it. Each leg still
    # fills at its far side; the difference goes to one leg's price. Real combo books quote inside this range.
    combo_payoff_cap: bool = False


@dataclass
class FillDecision:
    qty: int = 0
    price: int = 0
    why_not: str = ''


@dataclass
class ComboFill:
    fills: bool = False
    net: int = 0
    leg_prices: list = field(default_factory=list)
    why_not: str = ''


def liquidity_floor(q, cfg):
    if cfg.min_open_interest > 0:
        if q.open_interest < 0 and not cfg.unknown_passes:
            return 'open interest unknown (floor %d)' % cfg.min_open_interest
        if 0 <= q.open_interest < cfg.min_open_interest:
            return 'open interest %d below floor %d' % (q.open_interest, cfg.min_open_interest)
    if cfg.min_volume > 0:
        if q.volume < 0 and not cfg.unknown_passes:
            return 'volume unknown (floor %d)' % cfg.min_volume
        if 0 <= q.volume < cfg.min_volume:
            return 'volume %d below floor %d' % (q.volume, cfg.min_volume)
    return ''


def stop_triggered(o, q):
    if side_of(o.intent) == Side.BUY:
        return q.ask > 0 and q.ask >= o.stop
    return q.bid > 0 and q.bid <= o.stop


def combo_payoff_range(o):
    """(lo, hi), the payoff range at expiry (per share, the order's buy side: debit > 0) of a multi-leg order on one
    root and one expiry; None when the legs differ in root or expiry or the payoff is unbounded."""
    if len(o.legs) < 2:
        return None
    first = o.legs[0].contract
    points, slope = [0], 0   # slope: the payoff's above the highest strike, the calls bought less the calls sold
    for l in o.legs:
        if l.contract.root != first.root or l.contract.expiry != first.expiry:
            return None
        points.append(l.contract.strike_milli * 10)
        if l.contract.right == OptionRight.CALL:
            slope += (1 if side_of(l.intent) == Side.BUY else -1) * l.ratio
    if slope != 0:
        return None
    vals = []
    for s in points:
        v = 0
        for l in o.legs:
            k = l.contract.strike_milli * 10
            intrinsic = max(s - k, 0) if l.contract.right == OptionRight.CALL else max(k - s, 0)
            v += (1 if side_of(l.intent) == Side.BUY else -1) * intrinsic * l.ratio
        vals.append(v)
    return min(vals), max(vals)


def simulate_combo(o, quotes, cfg):
    """quotes: one per leg, in leg order (None = no quote)."""
    f = ComboFill()
    slip = cfg.slippage_ticks * cfg.tick
    for i, l in enumerate(o.legs):
        q = quotes[i] if i < len(quotes) else None
        if q is None:
            f.why_not = 'no quote for leg ' + l.contract.to_compact()
            return f
        buy = side_of(l.intent) == Side.BUY
        shown = q.ask_size if buy else q.bid_size
        if buy and q.ask <= 0:
            f.why_not = 'no ask for leg ' + l.contract.to_compact()
            return f
        if not buy and q.bid <= 0:
            f.why_not = 'zero bid for leg ' + l.contract.to_compact()
            return f
        px = q.ask + slip if buy else q.bid - slip
        if px <= 0:
            f.why_not = 'leg price after slippage is zero'
            return f
        if cfg.cap_by_displayed_size and shown >= 0 and shown < o.remaining() * l.ratio:
            f.why_not = 'all or none: not enough displayed size on ' + l.contract.to_compact()
            return f
        f.leg_prices.append(px)
        f.net += (1 if buy else -1) * px * l.ratio
    rng = combo_payoff_range(o) if cfg.combo_payoff_cap else None
    if rng is not None and (f.net < rng[0] or f.net > rng[1]):
        # Held inside the payoff range: the difference goes to one leg, a sold leg's price up (net lower) or a bought
        # leg's price up (net higher), so every leg price stays above zero
        d = min(max(f.net, rng[0]), rng[1]) - f.net
        for i, l in enumerate(o.legs):
            buy = side_of(l.intent) == Side.BUY
            if buy == (d > 0):
                f.leg_prices[i] += abs(d) // l.ratio
                f.net = sum((1 if side_of(x.intent) == Side.BUY else -1) * px * x.ratio for x, px in zip(o.legs, f.leg_prices))
                break
    if o.working_type() == OrderType.LIMIT and f.net > o.limit:
        f.why_not = 'net %d worse than limit' % f.net
        f.leg_prices = []
        return f
    f.fills = True
    return f


def simulate_fill(o, q, cfg):
    d = FillDecision()
    if o.working_type() in (OrderType.STOP, OrderType.STOP_LIMIT):
        d.why_not = 'stop not triggered'
        return d
    buy = side_of(o.intent) == Side.BUY
    slip = cfg.slippage_ticks * cfg.tick
    shown = q.ask_size if buy else q.bid_size
    if buy:
        if q.ask <= 0:
            d.why_not = 'no ask'
            return d
        px = q.ask + slip
        if o.working_type() == OrderType.LIMIT:
            if q.ask > o.limit:
                d.why_not = 'ask above limit'
                return d
            px = min(px, o.limit)
        d.price = px
    else:
        if q.bid <= 0:
            d.why_not = 'zero bid'
            return d
        px = q.bid - slip
        if o.working_type() == OrderType.LIMIT:
            if q.bid < o.limit:
                d.why_not = 'bid below limit'
                return d
            px = max(px, o.limit)
        if px <= 0:
            d.why_not = 'bid less slippage is zero'
            return d
        d.price = px
    qty = o.remaining()
    if cfg.cap_by_displayed_size and shown >= 0:
        qty = min(qty, shown)
    if qty <= 0:
        d.why_not, d.price = 'no displayed size', 0
        return d
    d.qty = qty
    return d
