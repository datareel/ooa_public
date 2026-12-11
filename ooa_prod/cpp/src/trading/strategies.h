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
// Multi-leg order builders (opening orders; reverse every intent to close). Each returns a COMBO OrderSubmit
// filled all or none at the net of its legs (trading/orders.h simulate_combo). limit: the net per combo per share
// (debit > 0, credit < 0); 0 = market.
//
//   vertical(long, short)                 a debit or credit spread of one type and expiry
//   straddle(call, put, long?)            same strike and expiry
//   strangle(call, put, long?)            different strikes, same expiry
//   iron_condor(lp, sp, sc, lc)           long put < short put < short call < long call, one expiry (a credit)
//   calendar(near_short, far_long)        same strike and type, sell the near expiry, buy the far one
//   legs_text / parse_legs                "BTO:SYM*1|STO:SYM*1" (the orders script's COMBO symbol field)
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_STRATEGIES_H
#define OOA_TRADING_STRATEGIES_H

#include <string>
#include <vector>

#include "event_queue.h"

namespace ooa {

OrderSubmit vertical(const OccSymbol &buy, const OccSymbol &sell, std::int64_t qty, Price limit = 0);
OrderSubmit straddle(const OccSymbol &call, const OccSymbol &put, std::int64_t qty, bool buy, Price limit = 0);
OrderSubmit strangle(const OccSymbol &call, const OccSymbol &put, std::int64_t qty, bool buy, Price limit = 0);
OrderSubmit iron_condor(const OccSymbol &long_put, const OccSymbol &short_put, const OccSymbol &short_call,
                        const OccSymbol &long_call, std::int64_t qty, Price limit = 0);
OrderSubmit calendar(const OccSymbol &near_short, const OccSymbol &far_long, std::int64_t qty, Price limit = 0);

std::string legs_text(const std::vector<OrderLegSpec> &legs);
bool parse_legs(const std::string &s, std::vector<OrderLegSpec> &out, std::string *error = nullptr);

}  // namespace ooa

#endif  // OOA_TRADING_STRATEGIES_H
