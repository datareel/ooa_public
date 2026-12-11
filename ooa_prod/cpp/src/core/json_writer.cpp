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
// The journal's JSON writer (see json_writer.h).
// ----------------------------------------------------------- //
#include "json_writer.h"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace ooa {

std::string json_quote(std::string_view s) {
  std::string out = "\"";
  for(unsigned char c : s) {
    switch(c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    case '\b': out += "\\b"; break;
    case '\f': out += "\\f"; break;
    default:
      if(c < 0x20 || c >= 0x7f) {   // ASCII only, as json.dumps(ensure_ascii=True); bytes >= 0x80 as \u00XX
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        out += buf;
      } else {
        out += static_cast<char>(c);
      }
    }
  }
  out += '"';
  return out;
}

std::string json_double(double v) {
  if(!std::isfinite(v)) return "null";
  char buf[64];
  auto r = std::to_chars(buf, buf + sizeof(buf), v);
  return std::string(buf, r.ptr);
}

std::string money_text(Price p) {
  bool neg = p < 0;
  // magnitude without overflow on INT64_MIN
  std::uint64_t m = neg ? static_cast<std::uint64_t>(-(p + 1)) + 1 : static_cast<std::uint64_t>(p);
  std::uint64_t whole = m / kPriceScale, frac = m % kPriceScale;
  std::string out = (neg ? "-" : "") + std::to_string(whole);
  if(frac) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%04llu", static_cast<unsigned long long>(frac));
    std::string f(buf);
    while(!f.empty() && f.back() == '0') f.pop_back();
    out += "." + f;
  }
  return out;
}

bool parse_money(std::string_view s, Price &out) {
  if(s.empty()) return false;
  bool neg = false;
  std::size_t i = 0;
  if(s[0] == '-' || s[0] == '+') {
    neg = s[0] == '-';
    i = 1;
  }
  std::int64_t whole = 0, frac = 0;
  int frac_digits = 0;
  bool any = false, dot = false;
  for(; i < s.size(); i++) {
    char c = s[i];
    if(c == '.' && !dot) {
      dot = true;
      continue;
    }
    if(c < '0' || c > '9') return false;
    any = true;
    if(dot) {
      if(++frac_digits > 4) {
        if(c != '0') return false;   // finer than the Price unit
        continue;
      }
      frac = frac * 10 + (c - '0');
    } else {
      whole = whole * 10 + (c - '0');
      if(whole > 900000000000000LL) return false;
    }
  }
  if(!any) return false;
  for(int k = frac_digits; k < 4; k++) frac *= 10;
  out = whole * kPriceScale + frac;
  if(neg) out = -out;
  return true;
}

std::string JsonObj::dump() const {
  std::string out = "{";
  for(std::size_t i = 0; i < items_.size(); i++) {
    if(i) out += ", ";
    out += json_quote(items_[i].first);
    out += ": ";
    out += items_[i].second;
  }
  return out + "}";
}

std::string JsonArr::dump() const {
  std::string out = "[";
  for(std::size_t i = 0; i < items_.size(); i++) {
    if(i) out += ", ";
    out += items_[i];
  }
  return out + "]";
}

}  // namespace ooa
