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
// Open interest from a JSON file (Alpaca's snapshots have none; Yahoo's option chains do, but Yahoo needs a
// browser-like session that is not practical in C++). python/ooa_oi/yahoo_oi_dump.py writes the file with
// yfinance; any of these shapes is read:
//   {"AAPL250117C00190000": 1234, ...}                                     OCC -> open interest
//   {"calls": [{"contractSymbol": ..., "openInterest": ...}], "puts": [...]}   a yfinance option_chain dump
//   [ <either of the above>, ... ]                                          several underlyings / expiries
// Keys are normalized to the compact OCC form.
// ----------------------------------------------------------- //
#ifndef OOA_MARKETDATA_OI_IMPORT_H
#define OOA_MARKETDATA_OI_IMPORT_H

#include <cstdint>
#include <vector>
#include <map>
#include <string>

namespace ooa {

bool load_open_interest(const std::string &path, std::map<std::string, std::int64_t> &out, std::string *error = nullptr);
bool parse_open_interest(const std::string &json, std::map<std::string, std::int64_t> &out, std::string *error = nullptr);

}  // namespace ooa

namespace ooa {
// Open interest from OSA's option chain files (osa_data/all_stocks/<SYM>/<SYM>_options_<YYYYMMDD_HHMMSS>.csv, written
// once a day by OSA's data feed: contractSymbol, openInterest, ...): the newest file of each underlying, merged into
// out (compact OCC -> open interest). Returns how many underlyings had a file.
int load_osa_chain_open_interest(const std::string &osa_data, const std::vector<std::string> &underlyings,
                                 std::map<std::string, std::int64_t> &out);
}  // namespace ooa

#endif  // OOA_MARKETDATA_OI_IMPORT_H
