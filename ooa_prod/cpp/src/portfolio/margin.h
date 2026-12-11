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
// Reg T / CBOE strategy-based margin for a margin account (per underlying), in integer Price units.
//
//   long options                 paid in full; no loan value (excluded from buying power)
//   naked short call             premium + max(A x S - OTM amount, 10% x S)          x multiplier x contracts
//   naked short put              premium + max(A x S - OTM amount, 10% x K)          x multiplier x contracts
//                                A = 20% (equity), 15% (broad-based index roots)
//   covered call                 short call against 100 long shares each: 0 (the stock carries its own margin)
//   vertical / calendar spread   short paired with a long of the same type expiring the same day or later:
//                                the strike width when the spread can lose (credit spread), else 0 (debit spread)
//   iron condor / butterfly      a call spread and a put spread of one expiry: the larger of the two risks
//   short straddle / strangle    a naked call and a naked put: the larger requirement + the other's premium
//   stock                        long: 50% initial, 25% maintenance; short: 50% initial on top of the proceeds
//                                (Reg T 150% with the proceeds already in cash), 30% maintenance
//
// Pairing is greedy and deterministic: each short is paired with the long that gives it the smallest requirement
// (ties: lower strike, then earlier expiry); leftover short calls are covered by shares; leftover naked calls and
// puts are paired into straddles/strangles (largest first).
// ----------------------------------------------------------- //
#ifndef OOA_PORTFOLIO_MARGIN_H
#define OOA_PORTFOLIO_MARGIN_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "occ.h"
#include "types.h"

namespace ooa {

struct MarginPosition {
  OccSymbol contract;
  std::int64_t qty = 0;   // signed contracts
  int multiplier = 100;
  Price mark = 0;         // per share
};

struct MarginInputs {
  std::vector<MarginPosition> options;            // all underlyings
  std::map<std::string, std::int64_t> shares;     // signed shares by ticker
  std::map<std::string, Price> spots;             // by ticker (and by index root's underlying)
};

struct MarginLine {
  std::string underlying;
  std::string kind;        // naked_call, naked_put, covered_call, spread, condor, straddle, stock_long, stock_short
  std::string detail;      // the contracts involved
  Price initial = 0;
  Price maintenance = 0;
};

struct MarginResult {
  Price option_requirement = 0;   // options (initial = maintenance for options)
  Price stock_initial = 0;
  Price stock_maintenance = 0;
  Price initial() const { return option_requirement + stock_initial; }
  Price maintenance() const { return option_requirement + stock_maintenance; }
  std::vector<MarginLine> lines;
};

// The underlying a contract's margin uses (SPXW -> SPX, adjusted roots -> their ticker)
std::string margin_underlying(const OccSymbol &c);
bool broad_index_root(const std::string &root);

// One naked short option's requirement per share (premium + the greater of the two tests)
Price naked_requirement_per_share(const OccSymbol &c, Price spot, Price premium);

MarginResult compute_margin(const MarginInputs &in);

}  // namespace ooa

#endif  // OOA_PORTFOLIO_MARGIN_H
