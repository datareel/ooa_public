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
// Daily report from a journal: one row per end-of-day snapshot (equity, realized, unrealized, fees, the day's
// fills, a margin call flag), the run's totals, the order outcomes and the largest drawdown of daily equity.
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_REPORT_H
#define OOA_TRADING_REPORT_H

#include <map>
#include <string>
#include <vector>

#include "types.h"

namespace ooa {

struct DayRow {
  std::string date;
  Price equity = 0, cash = 0, realized = 0, unrealized = 0, fees = 0;
  int fills = 0;
  bool margin_call = false;
};

struct RunReport {
  Price starting_cash = 0;
  Price final_equity = 0;
  Price max_drawdown = 0;   // largest fall of end-of-day equity from its running peak
  std::vector<DayRow> days;
  std::map<std::string, int> orders_by_outcome;   // filled, rejected, cancelled, expired, ...
  std::map<std::string, int> events;              // every event's count
  int fills = 0;
};

// Read a journal file; false (and why) when it cannot be read
bool build_report(const std::string &journal_path, RunReport &out, std::string *error = nullptr);
std::string format_report(const RunReport &r);

}  // namespace ooa

#endif  // OOA_TRADING_REPORT_H
