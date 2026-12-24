// ----------------------------------------------------------- //
// C++ Source Code File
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
// Calendar helpers (see calendar.h). days_from_civil / civil_from_days: Howard Hinnant's public domain algorithms.
// ----------------------------------------------------------- //
#include "calendar.h"

#include <cstdio>

namespace ooa {

std::int64_t days_from_civil(const Date &dt) {
  std::int64_t y = dt.year;
  unsigned m = static_cast<unsigned>(dt.month), d = static_cast<unsigned>(dt.day);
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

Date civil_from_days(std::int64_t z) {
  z += 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp < 10 ? mp + 3 : mp - 9;
  return Date{static_cast<int>(y + (m <= 2)), static_cast<int>(m), static_cast<int>(d)};
}

int weekday(const Date &d) {
  std::int64_t z = days_from_civil(d);
  return static_cast<int>(((z % 7) + 11) % 7);   // 1970-01-01 was a Thursday
}

Date add_days(const Date &d, int n) { return civil_from_days(days_from_civil(d) + n); }

bool early_close_day(const Date &d) {
  static const Date kEarly[] = {{2026, 11, 27}, {2026, 12, 24}, {2027, 11, 26}, {2028, 11, 24}};
  for(const Date &e : kEarly)
    if(e == d) return true;
  return false;
}

int market_close_minute(const Date &d) { return early_close_day(d) ? 13 * 60 : 16 * 60; }

namespace {
// The n-th Sunday (1-based) of a month
Date nth_sunday(int year, int month, int n) {
  Date first{year, month, 1};
  int w = weekday(first);
  int day = 1 + (7 - w) % 7 + 7 * (n - 1);
  return Date{year, month, day};
}
}  // namespace

bool eastern_dst(const Date &d, int hour) {
  Date start = nth_sunday(d.year, 3, 2);
  Date end = nth_sunday(d.year, 11, 1);
  if(d < start || end < d) return false;
  if(d == start) return hour >= 2;
  if(d == end) return hour < 2;   // 1:00-2:00 AM on that day is ambiguous; ooa never schedules there
  return true;
}

Timestamp eastern_to_utc(const Date &d, int hour, int minute, int second) {
  int offset_h = eastern_dst(d, hour) ? 4 : 5;
  std::int64_t secs = days_from_civil(d) * 86400 + (hour + offset_h) * 3600 + minute * 60 + second;
  return secs * kNsPerSecond;
}

Date utc_to_eastern_date(Timestamp t, int *seconds_of_day) {
  std::int64_t secs = t / kNsPerSecond - (t % kNsPerSecond < 0 ? 1 : 0);
  // Try EDT (UTC-4) first: valid when that local time is in daylight saving
  for(int offset_h : {4, 5}) {
    std::int64_t local = secs - offset_h * 3600;
    std::int64_t days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
    Date d = civil_from_days(days);
    int sod = static_cast<int>(local - days * 86400);
    if(eastern_dst(d, sod / 3600) == (offset_h == 4)) {
      if(seconds_of_day) *seconds_of_day = sod;
      return d;
    }
  }
  // Unreachable except in the ambiguous hour; use EST
  std::int64_t local = secs - 5 * 3600;
  std::int64_t days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
  if(seconds_of_day) *seconds_of_day = static_cast<int>(local - days * 86400);
  return civil_from_days(days);
}

std::string date_text(const Date &d) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", d.year, d.month, d.day);
  return buf;
}

std::string eastern_iso(Timestamp t) {
  int sod = 0;
  Date d = utc_to_eastern_date(t, &sod);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d", d.year, d.month, d.day, sod / 3600, sod / 60 % 60,
                sod % 60);
  return buf;
}

namespace {
bool num(std::string_view s, std::size_t pos, std::size_t len, int &out) {
  if(pos + len > s.size()) return false;
  out = 0;
  for(std::size_t i = pos; i < pos + len; i++) {
    if(s[i] < '0' || s[i] > '9') return false;
    out = out * 10 + (s[i] - '0');
  }
  return true;
}
}  // namespace

bool parse_date(std::string_view s, Date &out) {
  if(s.size() < 10 || s[4] != '-' || s[7] != '-') return false;
  Date d;
  if(!num(s, 0, 4, d.year) || !num(s, 5, 2, d.month) || !num(s, 8, 2, d.day) || !valid_date(d)) return false;
  out = d;
  return true;
}

bool parse_time(std::string_view s, Timestamp &out) {
  if(s.empty()) return false;
  bool digits_only = true;
  for(std::size_t i = 0; i < s.size(); i++)
    if(!((s[i] >= '0' && s[i] <= '9') || (i == 0 && s[i] == '-'))) digits_only = false;
  if(digits_only && s.size() != 10) {
    out = 0;
    bool neg = s[0] == '-';
    for(std::size_t i = neg ? 1 : 0; i < s.size(); i++) out = out * 10 + (s[i] - '0');
    if(neg) out = -out;
    return true;
  }
  Date d;
  if(!parse_date(s, d)) return false;
  if(s.size() == 10) {
    out = eastern_to_utc(d, 0, 0);
    return true;
  }
  bool utc = s.back() == 'Z';
  std::string_view rest = s.substr(10, s.size() - 10 - (utc ? 1 : 0));
  int hh = 0, mm = 0, ss = 0;
  if(rest.size() < 6 || (rest[0] != 'T' && rest[0] != ' ') || rest[3] != ':') return false;
  if(!num(rest, 1, 2, hh) || !num(rest, 4, 2, mm)) return false;
  if(rest.size() > 6) {
    if(rest.size() != 9 || rest[6] != ':' || !num(rest, 7, 2, ss)) return false;
  }
  if(hh > 23 || mm > 59 || ss > 59) return false;
  if(utc) out = (days_from_civil(d) * 86400 + hh * 3600 + mm * 60 + ss) * kNsPerSecond;
  else out = eastern_to_utc(d, hh, mm, ss);
  return true;
}

}  // namespace ooa
