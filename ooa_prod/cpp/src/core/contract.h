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
// Contract: the terms of one listed option, keyed by its OCC symbol.
//
// US equity and ETF options are American style and settle physically (100 shares); index options (SPX, NDX, RUT,
// XSP, VIX) are European style and cash settled. default_contract() fills these in from the root; anything it does
// not know is left as an equity option, and a caller with better data (an adjusted contract after a split, a
// non-standard multiplier) sets the fields itself.
// ----------------------------------------------------------- //
#ifndef OOA_CORE_CONTRACT_H
#define OOA_CORE_CONTRACT_H

#include <string>

#include "occ.h"

namespace ooa {

enum class ExerciseStyle { American, European };
enum class Settlement { Physical, Cash };
// When an expiring contract's value is fixed: PM = the 4:00 PM ET close of the expiration date (equities, ETFs,
// SPXW/NDXP/RUTW/XSP); AM = the opening print of the expiration date (SPX/NDX/RUT/DJX standard monthlies, VIX).
enum class SettlementTime { PM, AM };

struct Contract {
  OccSymbol id;
  std::string underlying;   // the underlying's ticker (an adjusted root such as "AAPL1" still has "AAPL")
  int multiplier = 100;     // shares (physical) or dollars per index point (cash) per contract
  ExerciseStyle exercise = ExerciseStyle::American;
  Settlement settlement = Settlement::Physical;
  SettlementTime settle_time = SettlementTime::PM;
  std::string currency = "USD";
};

// The usual terms for a root: cash-settled European for the known index roots, physical American otherwise.
Contract default_contract(const OccSymbol &id);

const char *to_string(ExerciseStyle e);
const char *to_string(Settlement s);
const char *to_string(SettlementTime s);

}  // namespace ooa

#endif  // OOA_CORE_CONTRACT_H
