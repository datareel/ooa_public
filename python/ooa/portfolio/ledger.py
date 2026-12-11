# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Ledger (cpp/src/portfolio/ledger): double-entry bookkeeping in integer Price units with FIFO lots.

Accounts (debit positive; each transaction sums to zero): cash, pos:<instrument> (open lots' basis), capital
(deposits, credit), realized (realized P&L, credit: realized_pnl() gives a gain > 0), fees (debit)."""
from collections import deque
from dataclasses import dataclass, field


@dataclass
class Posting:
    account: str = ''
    amount: int = 0


@dataclass
class Transaction:
    id: int = 0
    ts: int = 0
    memo: str = ''
    postings: list = field(default_factory=list)


@dataclass
class Lot:
    qty: int = 0
    unit: int = 0
    opened: int = 0


@dataclass
class TradeResult:
    cash: int = 0
    realized: int = 0
    closed: int = 0
    opened: int = 0


class UnbalancedTransaction(Exception):
    pass


class Ledger:
    def __init__(self):
        self._txns = []
        self._balances = {}
        self._lots = {}
        self._mult = {}

    def _post(self, ts, memo, postings):
        if sum(p.amount for p in postings) != 0:
            raise UnbalancedTransaction('ledger: unbalanced transaction (%s)' % memo)
        nz = [p for p in postings if p.amount != 0]
        if not nz:
            return
        for p in nz:
            self._balances[p.account] = self._balances.get(p.account, 0) + p.amount
        self._txns.append(Transaction(len(self._txns) + 1, ts, memo, nz))

    def deposit(self, ts, amount, memo='deposit'):
        self._post(ts, memo, [Posting('cash', amount), Posting('capital', -amount)])

    def fee(self, ts, amount, memo):
        self._post(ts, memo, [Posting('cash', -amount), Posting('fees', amount)])

    def trade(self, ts, instrument, multiplier, qty, unit, fee_amount, memo):
        res = TradeResult()
        if qty == 0:
            return res
        self._mult[instrument] = multiplier
        lots = self._lots.setdefault(instrument, deque())
        basis_change = realized = 0
        left = qty
        while left != 0 and lots and ((lots[0].qty > 0) != (left > 0)):
            lot = lots[0]
            take = min(abs(left), abs(lot.qty))
            sign = 1 if lot.qty > 0 else -1
            lot_basis = sign * take * lot.unit * multiplier
            value = sign * take * unit * multiplier
            realized += value - lot_basis
            basis_change -= lot_basis
            lot.qty -= sign * take
            left += sign * take
            res.closed += take
            if lot.qty == 0:
                lots.popleft()
        if left != 0:
            lots.append(Lot(left, unit, ts))
            basis_change += left * unit * multiplier
            res.opened = abs(left)
        res.cash = -(qty * unit * multiplier) - fee_amount
        res.realized = realized
        self._post(ts, memo, [Posting('cash', res.cash), Posting('pos:' + instrument, basis_change),
                              Posting('realized', -realized), Posting('fees', fee_amount)])
        if not lots:
            del self._lots[instrument]
        return res

    def balance(self, account):
        return self._balances.get(account, 0)

    def cash(self):
        return self.balance('cash')

    def realized_pnl(self):
        return -self.balance('realized')

    def fees_paid(self):
        return self.balance('fees')

    def capital(self):
        return -self.balance('capital')

    def position(self, instrument):
        return sum(l.qty for l in self._lots.get(instrument, ()))

    def basis(self, instrument):
        return self.balance('pos:' + instrument)

    def lots(self, instrument):
        return self._lots.get(instrument, deque())

    def multiplier(self, instrument):
        return self._mult.get(instrument, 1)

    def open_instruments(self):
        return sorted(k for k, v in self._lots.items() if v)

    def transactions(self):
        return self._txns

    def check(self):
        re = {}
        for t in self._txns:
            s = 0
            for p in t.postings:
                re[p.account] = re.get(p.account, 0) + p.amount
                s += p.amount
            if s != 0:
                return 'transaction %d does not balance' % t.id
        total = 0
        for acct in sorted(self._balances):
            v = self._balances[acct]
            total += v
            if re.get(acct, 0) != v:
                return 'account %s differs from its postings' % acct
        if total != 0:
            return 'balances do not sum to zero'
        for acct in sorted(self._balances):
            if not acct.startswith('pos:'):
                continue
            inst = acct[4:]
            b, sign = 0, 0
            for l in self.lots(inst):
                b += l.qty * l.unit * self.multiplier(inst)
                s = 1 if l.qty > 0 else -1
                if l.qty == 0:
                    return 'empty lot in ' + inst
                if sign and s != sign:
                    return 'mixed long/short lots in ' + inst
                sign = s
            if b != self._balances[acct]:
                return 'basis of %s differs from its lots' % inst
        for inst in sorted(self._lots):
            if self._lots[inst] and ('pos:' + inst) not in self._balances and self.basis(inst) != 0:
                return 'lots without a position account: ' + inst
        return ''
