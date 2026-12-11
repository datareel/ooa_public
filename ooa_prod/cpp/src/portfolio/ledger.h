// ----------------------------------------------------------- //
// C++ Header File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 11/27/2026
// Date Last Modified: 11/27/2026
// Copyright (c) 2001-2026 DataReel Software Development
// ----------------------------------------------------------- //
/*
This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version, with the additional terms in the
NOTICE file.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <https://www.gnu.org/licenses/>.

NOT FINANCIAL ADVICE: for data analysis only; see NOTICE.
*/
// SPDX-License-Identifier: GPL-3.0-or-later
// ----------------------------------------------------------- //
// Ledger: double-entry bookkeeping in integer Price units, with FIFO lots per instrument.
//
// Accounts (debit positive; every transaction's postings sum to exactly zero):
//   cash               the cash balance
//   pos:<instrument>   cost basis of the open lots (long > 0; a short's basis is minus the proceeds)
//   capital            deposits (credit, so negative)
//   realized           realized P&L (credit, so a gain is negative: realized_pnl() returns it with a gain > 0)
//   fees               fees paid (debit)
//
// An instrument is an option ("O:" + compact OCC id) or a stock ("S:" + ticker); its multiplier is the shares
// (or dollars per point) per unit. trade() applies a signed quantity at a per-share price: it closes lots
// first-in first-out and opens the rest, posting cash, basis and realized P&L in one transaction.
//
// check() verifies the invariants: each account's balance equals the sum of its postings, the balances sum to
// zero, each pos: account equals its lots' basis, cash = capital - fees + realized + ... (implied by the zero sum).
// ----------------------------------------------------------- //
#ifndef OOA_PORTFOLIO_LEDGER_H
#define OOA_PORTFOLIO_LEDGER_H

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "types.h"

namespace ooa {

struct Posting {
  std::string account;
  Price amount = 0;
};

struct Transaction {
  std::uint64_t id = 0;
  Timestamp ts = 0;
  std::string memo;
  std::vector<Posting> postings;
};

struct Lot {
  std::int64_t qty = 0;   // signed units (contracts or shares)
  Price unit = 0;         // price per share (option premium per share, or stock price)
  Timestamp opened = 0;
};

struct TradeResult {
  Price cash = 0;          // the transaction's cash posting
  Price realized = 0;      // P&L realized by the lots closed (gain > 0)
  std::int64_t closed = 0; // units closed (unsigned)
  std::int64_t opened = 0; // units opened (unsigned)
};

class Ledger {
public:
  void deposit(Timestamp ts, Price amount, const std::string &memo = "deposit");

  // Trade `qty` (signed: + buy, - sell) of an instrument at `unit` per share, paying `fee`. Expiry uses the same
  // call: an exercised or assigned option closes at its intrinsic value, then the stock trades at the settlement
  // price, so the net cash is the strike (see trading/session.cpp).
  TradeResult trade(Timestamp ts, const std::string &instrument, int multiplier, std::int64_t qty, Price unit, Price fee,
                    const std::string &memo);
  // A fee alone (e.g. an assignment fee)
  void fee(Timestamp ts, Price amount, const std::string &memo);

  Price balance(const std::string &account) const;
  Price cash() const { return balance("cash"); }
  Price realized_pnl() const { return -balance("realized"); }
  Price fees_paid() const { return balance("fees"); }
  Price capital() const { return -balance("capital"); }

  std::int64_t position(const std::string &instrument) const;   // signed units
  Price basis(const std::string &instrument) const { return balance("pos:" + instrument); }
  const std::deque<Lot> &lots(const std::string &instrument) const;
  int multiplier(const std::string &instrument) const;
  std::vector<std::string> open_instruments() const;   // sorted

  const std::vector<Transaction> &transactions() const { return txns_; }
  // Empty when every invariant holds; otherwise what is wrong
  std::string check() const;

private:
  void post(Timestamp ts, const std::string &memo, std::vector<Posting> postings);
  std::vector<Transaction> txns_;
  std::map<std::string, Price> balances_;
  std::map<std::string, std::deque<Lot>> lots_;
  std::map<std::string, int> multipliers_;
};

}  // namespace ooa

#endif  // OOA_PORTFOLIO_LEDGER_H
