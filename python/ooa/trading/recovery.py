# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Restart recovery from the journal (port of cpp/src/trading/recovery): rebuild the ledger and the working orders
from the order, fill and settlement events, then check the rebuilt books against the last snapshot (or end of day), at
the snapshot's own place in the journal.

    recover_journal(path)        (Recovered, '') or (None, error)
    recover_journal_text(text)   the same from the journal's text
    Recovered.check_json()       {"snapshot_found", "snapshot_time", "matches", "mismatches", "events"}
    recover_summary(r)           the second line of `ooa recover`: cash, positions, working orders, realized

`python3 -m ooa.trading.recovery --journal FILE` prints what ooa_prod's `ooa recover` prints, with the same exit code
(0 the books match, 3 they do not, 1 an error).
"""
import sys
from dataclasses import dataclass, field
from typing import List

from ..core.contract import Settlement, default_contract
from ..core.json_writer import JsonArr, JsonObj
from ..core.money import money_text
from ..core.occ import parse_occ
from ..portfolio.ledger import Ledger
from .journal_json import dump, integer, money, parse_line, string
from .orders import Order, OrderLeg, OrderState, OrderType, Side, parse_intent, side_of, working


@dataclass
class Recovered:
    ledger: Ledger = field(default_factory=Ledger)
    working: List[Order] = field(default_factory=list)
    next_order_id: int = 1
    last_ts: int = 0
    snapshot_found: bool = False
    snapshot_time: str = ''
    mismatches: List[str] = field(default_factory=list)   # empty when the books match the last snapshot
    events: int = 0

    def ok(self):
        return self.snapshot_found and not self.mismatches

    def check_json(self):
        mm = JsonArr()
        for m in self.mismatches:
            mm.push(m)
        return (JsonObj().add('snapshot_found', self.snapshot_found).add('snapshot_time', self.snapshot_time)
                .add('matches', self.ok()).add('mismatches', mm).add('events', self.events))


def _fill_leg(l, ts, symbol, intent, qty, price, fee, memo):
    occ, _ = parse_occ(symbol)
    if occ is None:
        return
    i = parse_intent(intent)
    if i is None:
        return
    c = default_contract(occ)
    l.trade(ts, 'O:' + occ.to_compact(), c.multiplier, qty if side_of(i) == Side.BUY else -qty, price, fee, memo)


def _settle(l, ts, j, event):
    """The settlement of qty (signed like the position) contracts: the same two trades as Session._settle_contracts."""
    occ, _ = parse_occ(string(j, 'symbol'))
    if occ is None:
        return
    c = default_contract(occ)
    qty = integer(j, 'qty')
    inst = 'O:' + occ.to_compact()
    if event == 'expired_worthless':
        l.trade(ts, inst, c.multiplier, -qty, 0, 0, 'expired worthless')
        return
    l.trade(ts, inst, c.multiplier, -qty, money(j, 'intrinsic'), 0, event)
    if c.settlement == Settlement.PHYSICAL and event != 'cash_settlement':
        l.trade(ts, 'S:' + c.underlying, 1, integer(j, 'shares'), money(j, 'settlement_price'), money(j, 'fee'),
                event + ' shares')


def _items(v):
    """What a C++ range-for over a nlohmann value visits: an array's elements, an object's values, else nothing."""
    if isinstance(v, list):
        return v
    if isinstance(v, dict):
        return [v[k] for k in sorted(v)]
    return [] if v is None else [v]


def _against_snapshot(ledger, s):
    """The rebuilt books against a snapshot, at the snapshot's own place in the journal: the mismatches."""
    out = []
    cash = ledger.cash()
    if money(s, 'cash') != cash:
        out.append('cash %s != snapshot %s' % (money_text(cash), money_text(money(s, 'cash'))))
    snap = {}
    for p in _items(s.get('positions')):
        snap[string(p, 'instrument')] = (integer(p, 'qty'), money(p, 'basis'))
    for inst in ledger.open_instruments():
        q, b = ledger.position(inst), ledger.basis(inst)
        if inst not in snap:
            out.append('%s: %d held, not in the snapshot' % (inst, q))
            continue
        sq, sb = snap.pop(inst)
        if sq != q:
            out.append('%s: qty %d != snapshot %d' % (inst, q, sq))
        if sb != b:
            out.append('%s: basis %s != snapshot %s' % (inst, money_text(b), money_text(sb)))
    for inst in sorted(snap):
        out.append(inst + ': in the snapshot, not in the rebuilt books')
    return out


_END_STATES = {'rejected': OrderState.REJECTED, 'cancelled': OrderState.CANCELLED, 'expired': OrderState.EXPIRED}
_SETTLEMENTS = ('exercise', 'assignment', 'early_assignment', 'cash_settlement', 'expired_worthless')


def recover_journal_text(text):
    r = Recovered()
    orders = {}
    started = False
    for line in text.split('\n'):
        if not line:
            continue
        j = parse_line(line)
        if j is None:          # a torn last line (a crash) is skipped
            continue
        r.events += 1
        ev = string(j, 'event')
        ts = integer(j, 'ts')
        r.last_ts = ts
        if ev == 'start' and not started:
            r.ledger.deposit(ts, money(j, 'cash'), 'starting cash')
            started = True
        elif ev == 'order':
            o = Order()
            o.id = integer(j, 'order_id')
            if j.get('stock') is True:   # a stock order (12/06/2026)
                o.stock = string(j, 'symbol')
                i = parse_intent(string(j, 'intent'))
                if i is not None:
                    o.intent = i
            elif isinstance(j.get('legs'), list):
                for lj in j['legs']:
                    leg = OrderLeg()
                    occ, _ = parse_occ(string(lj, 'symbol'))
                    if occ is not None:
                        leg.contract = occ
                    i = parse_intent(string(lj, 'intent'))
                    if i is not None:
                        leg.intent = i
                    leg.ratio = integer(lj, 'ratio')
                    o.legs.append(leg)
                if o.legs:
                    o.contract, o.intent = o.legs[0].contract, o.legs[0].intent
            else:
                occ, _ = parse_occ(string(j, 'symbol'))
                if occ is not None:
                    o.contract = occ
                i = parse_intent(string(j, 'intent'))
                if i is not None:
                    o.intent = i
            t = string(j, 'type')
            o.type = {'limit': OrderType.LIMIT, 'stop': OrderType.STOP, 'stop_limit': OrderType.STOP_LIMIT}.get(t, OrderType.MARKET)
            o.limit, o.stop = money(j, 'limit'), money(j, 'stop')
            o.quantity = integer(j, 'qty')
            o.tif, o.tag = string(j, 'tif'), string(j, 'tag')
            o.created = ts
            if isinstance(j.get('decision'), dict):
                d = j['decision']
                o.decision = [(k, d[k] if isinstance(d[k], str) else dump(d[k])) for k in sorted(d)]
            orders[o.id] = o
            r.next_order_id = max(r.next_order_id, o.id + 1)
        elif ev == 'accepted':
            o = orders.get(integer(j, 'order_id'))
            if o is not None:
                o.state = OrderState.ACCEPTED
        elif ev == 'stop_triggered':
            o = orders.get(integer(j, 'order_id'))
            if o is not None:
                o.triggered = True
        elif ev in _END_STATES:
            o = orders.get(integer(j, 'order_id'))
            if o is not None:
                o.state = _END_STATES[ev]
        elif ev == 'fill':
            oid = integer(j, 'order_id')
            memo = 'order %d' % oid
            combo = string(j, 'intent') == 'COMBO'
            if j.get('stock') is True:   # shares
                i = parse_intent(string(j, 'intent'))
                if i is not None:
                    q = integer(j, 'qty')
                    r.ledger.trade(ts, 'S:' + string(j, 'symbol'), 1, q if side_of(i) == Side.BUY else -q, money(j, 'price'),
                                   money(j, 'fee'), memo)
            elif combo:
                for lj in _items(j.get('legs')):
                    _fill_leg(r.ledger, ts, string(lj, 'symbol'), string(lj, 'intent'), integer(lj, 'qty'),
                              money(lj, 'price'), money(lj, 'fee'), memo)
            else:
                _fill_leg(r.ledger, ts, string(j, 'symbol'), string(j, 'intent'), integer(j, 'qty'), money(j, 'price'),
                          money(j, 'fee'), memo)
            o = orders.get(oid)
            if o is not None:
                q = integer(j, 'qty')
                o.filled = integer(j, 'filled')
                o.filled_value += q * (money(j, 'net') if combo else money(j, 'price'))
                o.fees += money(j, 'fee')
                o.state = OrderState.FILLED if integer(j, 'remaining') == 0 else OrderState.PARTIALLY_FILLED
        elif ev in _SETTLEMENTS:
            _settle(r.ledger, ts, j, ev)
        elif ev in ('snapshot', 'end_of_day'):
            # The books at this point of the journal must match it. Fills after the last snapshot (a host killed between
            # a fill and its next snapshot) are replayed on top: they are not in it, and are not a mismatch.
            r.snapshot_found = True
            r.snapshot_time = string(j, 'time')
            r.mismatches = _against_snapshot(r.ledger, j)
    if not started:
        return None, 'journal has no start record'
    r.working = [orders[k] for k in sorted(orders) if working(orders[k].state)]
    why = r.ledger.check()
    if why:
        r.mismatches.append('ledger: ' + why)
    return r, ''


def recover_journal(path):
    try:
        with open(path, encoding='utf-8', errors='surrogateescape') as f:
            text = f.read()
    except OSError:
        return None, 'cannot open ' + path
    return recover_journal_text(text)


def recover_summary(r):
    return 'cash %s, positions %d, working orders %d, realized %s' % (
        money_text(r.ledger.cash()), len(r.ledger.open_instruments()), len(r.working), money_text(r.ledger.realized_pnl()))


def main(argv):
    if len(argv) != 2 or argv[0] != '--journal':
        print('ooa: recover needs --journal FILE', file=sys.stderr)
        return 1
    r, err = recover_journal(argv[1])
    if r is None:
        print('ooa: ' + err, file=sys.stderr)
        return 1
    print(r.check_json().dump())
    print(recover_summary(r))
    return 0 if r.ok() else 3


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
