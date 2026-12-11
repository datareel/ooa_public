// ----------------------------------------------------------- //
// C++ Source Code File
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
// The double-entry ledger: balanced postings, FIFO lots, realized P&L, flips through zero, invariants.
// ----------------------------------------------------------- //
#include <stdexcept>

#include "ledger.h"
#include "scenario.h"
#include "test_main.h"

using namespace scen;

TEST(fifo_lots_and_realized_pnl) {
  Ledger l;
  l.deposit(0, usd("10000"));
  const std::string I = "O:XYZ261218C00100000";
  l.trade(1, I, 100, 2, usd("1.00"), usd("1.30"), "buy 2 @1.00");
  l.trade(2, I, 100, 3, usd("2.00"), usd("1.95"), "buy 3 @2.00");
  CHECK_EQ(l.position(I), std::int64_t(5));
  CHECK_EQ(money_text(l.basis(I)), std::string("800"));
  // Sell 3 @2.50: closes the 2 @1.00 (+300) and 1 of the 2.00 lot (+50) -> +350
  TradeResult r = l.trade(3, I, 100, -3, usd("2.50"), usd("1.95"), "sell 3 @2.50");
  CHECK_EQ(money_text(r.realized), std::string("350"));
  CHECK_EQ(r.closed, std::int64_t(3));
  CHECK_EQ(l.position(I), std::int64_t(2));
  CHECK_EQ(money_text(l.basis(I)), std::string("400"));
  CHECK_EQ(l.lots(I).size(), std::size_t(1));
  CHECK_EQ(money_text(l.realized_pnl()), std::string("350"));
  CHECK_EQ(money_text(l.fees_paid()), std::string("5.2"));
  CHECK_EQ(money_text(l.cash()), std::string("9944.8"));   // 10000 - 200 - 600 + 750 - 5.20
  CHECK_EQ(l.check(), std::string(""));
}

TEST(short_lots_and_flip_through_zero) {
  Ledger l;
  l.deposit(0, usd("10000"));
  const std::string S = "S:XYZ";
  l.trade(1, S, 1, -100, usd("50"), 0, "short 100 @50");
  CHECK_EQ(l.position(S), std::int64_t(-100));
  CHECK_EQ(money_text(l.basis(S)), std::string("-5000"));
  // Buy 150 @45: covers the short (+500) and opens 50 long @45
  TradeResult r = l.trade(2, S, 1, 150, usd("45"), 0, "buy 150 @45");
  CHECK_EQ(money_text(r.realized), std::string("500"));
  CHECK_EQ(r.opened, std::int64_t(50));
  CHECK_EQ(l.position(S), std::int64_t(50));
  CHECK_EQ(money_text(l.basis(S)), std::string("2250"));
  CHECK_EQ(l.check(), std::string(""));
  l.trade(3, S, 1, -50, usd("45"), 0, "flat");
  CHECK(l.open_instruments().empty());
  CHECK_EQ(l.basis(S), Price(0));
  CHECK_EQ(l.check(), std::string(""));
  // cash + basis = capital + realized - fees, at every step
  CHECK_EQ(l.cash(), l.capital() + l.realized_pnl() - l.fees_paid());
}

TEST(transactions_balance) {
  Ledger l;
  l.deposit(5, usd("100"));
  l.fee(6, usd("1"), "fee");
  for(const Transaction &t : l.transactions()) {
    Price s = 0;
    for(const Posting &p : t.postings) s += p.amount;
    CHECK_EQ(s, Price(0));
  }
  CHECK_EQ(l.transactions().size(), std::size_t(2));
  CHECK_EQ(money_text(l.cash()), std::string("99"));
}

int main() { return ooa_test::run_all(); }
