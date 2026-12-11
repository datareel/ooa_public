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
// OccSymbol: an option contract id in the OCC (Options Clearing Corporation) symbology.
//
// The 21-character form:  RRRRRRYYMMDDTSSSSSDDD
//   RRRRRR    root symbol, 1-6 characters (A-Z, 0-9), left aligned and padded with spaces
//   YYMMDD    expiration date (20YY)
//   T         C = call, P = put
//   SSSSSDDD  strike x 1000, 8 digits with leading zeros (dollars 5 digits, thousandths 3 digits)
//
//   "AAPL  250117C00190000"  AAPL call, 2025-01-17, strike $190.000
//
// The compact form drops the padding ("AAPL250117C00190000"); Alpaca's OPRA snapshots use it. parse() reads either.
// ----------------------------------------------------------- //
#ifndef OOA_CORE_OCC_H
#define OOA_CORE_OCC_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ooa {

enum class OptionRight : char { Call = 'C', Put = 'P' };

struct Date {
  int year = 0;    // four digits (2000-2099 in OCC symbols)
  int month = 0;   // 1-12
  int day = 0;     // 1-31
  bool operator==(const Date &o) const { return year == o.year && month == o.month && day == o.day; }
  bool operator<(const Date &o) const {
    if(year != o.year) return year < o.year;
    if(month != o.month) return month < o.month;
    return day < o.day;
  }
};

bool valid_date(const Date &d);   // a real calendar day (leap years included)

struct OccSymbol {
  std::string root;              // 1-6 characters, no padding
  Date expiry;
  OptionRight right = OptionRight::Call;
  std::int64_t strike_milli = 0;   // strike in thousandths of a dollar (190.5 -> 190500)

  // The 21-character padded form. Requires valid(); returns "" otherwise.
  std::string to_occ21() const;
  // The unpadded form (root + 15 characters).
  std::string to_compact() const;
  bool valid() const;

  bool operator==(const OccSymbol &o) const {
    return root == o.root && expiry == o.expiry && right == o.right && strike_milli == o.strike_milli;
  }
  bool operator!=(const OccSymbol &o) const { return !(*this == o); }
  bool operator<(const OccSymbol &o) const;   // root, expiry, right (C before P), strike
};

// Parse the 21-character or compact form. Returns nullopt for anything malformed (bad length, characters, date,
// type or strike); error (when given) says why.
std::optional<OccSymbol> parse_occ(std::string_view s, std::string *error = nullptr);

}  // namespace ooa

#endif  // OOA_CORE_OCC_H
