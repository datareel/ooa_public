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
// Calendar helpers: civil dates <-> days since 1970-01-01, and US Eastern time (the options market's clock).
//
// Eastern time uses the US daylight saving rule in force since 2007 (EDT from the second Sunday of March 2:00 AM
// to the first Sunday of November 2:00 AM; UTC-4 then, UTC-5 otherwise). ooa only handles dates from 2007 on.
// ----------------------------------------------------------- //
#ifndef OOA_CORE_CALENDAR_H
#define OOA_CORE_CALENDAR_H

#include <cstdint>
#include <string>
#include <string_view>

#include "occ.h"
#include "types.h"

namespace ooa {

std::int64_t days_from_civil(const Date &d);   // 1970-01-01 = 0
Date civil_from_days(std::int64_t days);
int weekday(const Date &d);                    // 0 = Sunday ... 6 = Saturday
Date add_days(const Date &d, int n);
// NYSE early closes (1:00 PM ET: the day after Thanksgiving, Christmas Eve; from the NYSE 2026-2028 calendar). On
// those days equity trading, and so the 4:00 PM settlement of PM settled options, ends at 1:00 PM.
bool early_close_day(const Date &d);
int market_close_minute(const Date &d);   // ET minutes after midnight of the stock close: 780 on an early close, else 960

// True when Eastern time is on daylight saving at local wall time (d, hour)
bool eastern_dst(const Date &d, int hour);
// UTC timestamp of an Eastern wall time
Timestamp eastern_to_utc(const Date &d, int hour, int minute, int second = 0);
// The Eastern calendar date and seconds after local midnight of a UTC timestamp
Date utc_to_eastern_date(Timestamp t, int *seconds_of_day = nullptr);

// "YYYY-MM-DDTHH:MM:SS" in naive Eastern time (OSA's ledger "time" field)
std::string eastern_iso(Timestamp t);
// Parse a time: "YYYY-MM-DDTHH:MM[:SS]" (Eastern, naive), the same ending in "Z" (UTC), "YYYY-MM-DD" (Eastern
// midnight), or an integer count of ns since the epoch. False when malformed.
bool parse_time(std::string_view s, Timestamp &out);
std::string date_text(const Date &d);   // YYYY-MM-DD
bool parse_date(std::string_view s, Date &out);

}  // namespace ooa

#endif  // OOA_CORE_CALENDAR_H
