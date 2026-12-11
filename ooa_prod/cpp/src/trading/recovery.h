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
// Restart recovery: rebuild the books from a journal and check them against its last snapshot.
//
// The ledger is rebuilt by replaying the journal's money events through the same Ledger calls the session made:
// start (the deposit), fill (single leg and each combo leg: quantity, price, fee), exercise / assignment /
// early_assignment (the option closed at its intrinsic value, the shares at the settlement price, the fee),
// cash_settlement, expired_worthless. Orders still working at the end (accepted, not filled, cancelled or
// expired) are rebuilt with their fills. The last snapshot / end_of_day record's cash and positions (quantity
// and basis) must match the rebuilt books exactly; differences are listed.
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_RECOVERY_H
#define OOA_TRADING_RECOVERY_H

#include <string>
#include <vector>

#include "json_writer.h"
#include "ledger.h"
#include "orders.h"

namespace ooa {

struct Recovered {
  Ledger ledger;
  std::vector<Order> working;
  std::uint64_t next_order_id = 1;
  Timestamp last_ts = 0;
  bool snapshot_found = false;
  std::string snapshot_time;
  std::vector<std::string> mismatches;   // empty when the books match the last snapshot
  std::size_t events = 0;

  bool ok() const { return snapshot_found && mismatches.empty(); }
  JsonObj check_json() const;
};

bool recover_journal(const std::string &path, Recovered &out, std::string *error = nullptr);
bool recover_journal_text(const std::string &text, Recovered &out, std::string *error = nullptr);

}  // namespace ooa

#endif  // OOA_TRADING_RECOVERY_H
