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
// ooa core types: time and price as integers, so a replay gives the same answer on every run and every node.
//
//   Timestamp  nanoseconds since 1970-01-01 00:00:00 UTC
//   Price      ten-thousandths of a dollar (1 = $0.0001); OPRA quotes are in cents or nickels, so no rounding
// ----------------------------------------------------------- //
#ifndef OOA_CORE_TYPES_H
#define OOA_CORE_TYPES_H

#include <cstdint>

namespace ooa {

using Timestamp = std::int64_t;   // ns since the Unix epoch, UTC
using Price = std::int64_t;       // 1/10,000 of a dollar

constexpr Timestamp kNsPerSecond = 1000000000LL;
constexpr Price kPriceScale = 10000;   // Price units per dollar

}  // namespace ooa

#endif  // OOA_CORE_TYPES_H
