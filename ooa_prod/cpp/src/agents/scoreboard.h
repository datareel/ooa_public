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
// The AI traders' scoreboard (as osa_prod's osa_core_scoreboard compares its cores, with the AI cost and the net
// after it), from each trader's folder: journal.jsonl, costs.jsonl, decisions.jsonl, KILL.
//
//   pnl            final equity - starting cash (realized + unrealized - fees)
//   win rate       closing fills with a realized gain / those with a realized gain or loss
//   max drawdown   the largest fall of equity (each end-of-day and the final snapshot) from its running peak
//   fill cost      what the fills paid away from the mid: |fill price - (bid + ask) / 2| x contracts x multiplier,
//                  plus the fees (the cost of crossing the spread that buy-at-ask / sell-at-bid fills charge)
//   ai cost        the model runs' dollars (costs.jsonl); net = pnl - ai cost
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_SCOREBOARD_H
#define OOA_AGENTS_SCOREBOARD_H

#include <string>
#include <vector>

#include "types.h"

namespace ooa {

struct TraderScore {
  std::string name;
  std::string status = "active";   // active | killed: <reason>
  Price starting_cash = 0, equity = 0, pnl = 0, realized = 0, unrealized = 0, fees = 0;
  int entries = 0, closes = 0, wins = 0, losses = 0;
  double win_rate = 0;             // percent
  Price max_drawdown = 0;
  Price spread_cost = 0;           // away from the mid
  double ai_cost = 0;              // dollars
  double net_after_ai = 0;         // dollars
  int runs = 0, refused = 0;
};

bool score_trader(const std::string &folder, TraderScore &out, std::string *error = nullptr);
// Every trader folder under dir (one with a journal.jsonl), by name
std::vector<TraderScore> scoreboard(const std::string &dir);
std::string format_scoreboard(const std::vector<TraderScore> &rows);

}  // namespace ooa

#endif  // OOA_AGENTS_SCOREBOARD_H
