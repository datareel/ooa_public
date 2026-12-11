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
// OCC symbol parse and format (see occ.h).
// ----------------------------------------------------------- //
#include "occ.h"

#include <cstdio>
#include <tuple>

namespace ooa {

namespace {

constexpr std::size_t kRootMax = 6;
constexpr std::size_t kTail = 15;   // YYMMDD + T + 8 strike digits
constexpr std::int64_t kStrikeMax = 99999999;   // 8 digits

bool is_root_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool fail(std::string *error, const char *why) {
  if(error) *error = why;
  return false;
}

int digits(std::string_view s) {
  int v = 0;
  for(char c : s) v = v * 10 + (c - '0');
  return v;
}

}  // namespace

bool valid_date(const Date &d) {
  if(d.month < 1 || d.month > 12 || d.day < 1) return false;
  static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int max = days[d.month - 1];
  bool leap = (d.year % 4 == 0 && d.year % 100 != 0) || d.year % 400 == 0;
  if(d.month == 2 && leap) max = 29;
  return d.day <= max;
}

bool OccSymbol::valid() const {
  if(root.empty() || root.size() > kRootMax) return false;
  for(char c : root)
    if(!is_root_char(c)) return false;
  if(expiry.year < 2000 || expiry.year > 2099 || !valid_date(expiry)) return false;
  if(right != OptionRight::Call && right != OptionRight::Put) return false;
  return strike_milli >= 0 && strike_milli <= kStrikeMax;
}

// YYMMDD + C/P + 8 strike digits, appended to out (valid() bounds every field). Formatted by hand: this runs for
// every market record (the quote caches are keyed by the compact form), where snprintf was the hot spot.
static void append_tail(std::string &out, const OccSymbol &o) {
  char buf[kTail];
  auto two = [&](int at, int v) {
    buf[at] = static_cast<char>('0' + v / 10);
    buf[at + 1] = static_cast<char>('0' + v % 10);
  };
  two(0, o.expiry.year - 2000);
  two(2, o.expiry.month);
  two(4, o.expiry.day);
  buf[6] = static_cast<char>(o.right);
  std::int64_t k = o.strike_milli;
  for(int i = 14; i >= 7; i--) {
    buf[i] = static_cast<char>('0' + k % 10);
    k /= 10;
  }
  out.append(buf, kTail);
}

std::string OccSymbol::to_occ21() const {
  if(!valid()) return "";
  std::string r;
  r.reserve(kRootMax + kTail);
  r = root;
  r.resize(kRootMax, ' ');
  append_tail(r, *this);
  return r;
}

std::string OccSymbol::to_compact() const {
  if(!valid()) return "";
  std::string r;
  r.reserve(root.size() + kTail);
  r = root;
  append_tail(r, *this);
  return r;
}

bool OccSymbol::operator<(const OccSymbol &o) const {
  return std::tie(root, expiry, right, strike_milli) < std::tie(o.root, o.expiry, o.right, o.strike_milli);
}

std::optional<OccSymbol> parse_occ(std::string_view s, std::string *error) {
  if(s.size() < kTail + 1 || s.size() > kRootMax + kTail) {
    fail(error, "length must be 16-21 characters");
    return std::nullopt;
  }
  std::string_view head = s.substr(0, s.size() - kTail);
  std::string_view t = s.substr(s.size() - kTail);

  // Root: the 21-character form pads with spaces on the right; the compact form has none. A space inside the
  // root, or before it, is malformed.
  std::size_t end = head.size();
  while(end > 0 && head[end - 1] == ' ') end--;
  std::string_view root = head.substr(0, end);
  if(end != head.size() && s.size() != kRootMax + kTail) {
    fail(error, "padded root must make 21 characters");
    return std::nullopt;
  }
  if(root.empty()) {
    fail(error, "empty root");
    return std::nullopt;
  }
  for(char c : root)
    if(!is_root_char(c)) {
      fail(error, "root must be A-Z or 0-9");
      return std::nullopt;
    }

  for(int i = 0; i < 6; i++)
    if(!is_digit(t[i])) {
      fail(error, "expiry must be YYMMDD digits");
      return std::nullopt;
    }
  if(t[6] != 'C' && t[6] != 'P') {
    fail(error, "type must be C or P");
    return std::nullopt;
  }
  for(int i = 7; i < 15; i++)
    if(!is_digit(t[i])) {
      fail(error, "strike must be 8 digits");
      return std::nullopt;
    }

  OccSymbol o;
  o.root = std::string(root);
  o.expiry = Date{2000 + digits(t.substr(0, 2)), digits(t.substr(2, 2)), digits(t.substr(4, 2))};
  if(!valid_date(o.expiry)) {
    fail(error, "expiry is not a calendar date");
    return std::nullopt;
  }
  o.right = t[6] == 'C' ? OptionRight::Call : OptionRight::Put;
  o.strike_milli = 0;
  for(char c : t.substr(7)) o.strike_milli = o.strike_milli * 10 + (c - '0');
  return o;
}

}  // namespace ooa
