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
// JsonObj / JsonArr: a small ordered JSON writer for the journal. Output matches OSA's ledger lines (Python
// json.dumps defaults: ", " between items, ": " after keys, ASCII only), and is byte-for-byte the same for the
// same inputs: keys keep insertion order, money is written exactly from integer Price units (money(): 4.76, not
// 4.7599999), doubles use the shortest round-trip form (std::to_chars).
// ----------------------------------------------------------- //
#ifndef OOA_CORE_JSON_WRITER_H
#define OOA_CORE_JSON_WRITER_H

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "types.h"

namespace ooa {

std::string json_quote(std::string_view s);
std::string json_double(double v);   // shortest round trip; non-finite values become null
std::string money_text(Price p);     // exact decimal dollars from Price units: 47600 -> "4.76", -5 -> "-0.0005"
// Parse decimal dollars ("4.76", "-0.05", "12") exactly into Price units; false when malformed or finer than $0.0001
bool parse_money(std::string_view s, Price &out);

class JsonArr;

class JsonObj {
public:
  JsonObj &add(std::string_view key, std::string_view v) { return raw(key, json_quote(v)); }
  JsonObj &add(std::string_view key, const char *v) { return raw(key, json_quote(v)); }
  JsonObj &add(std::string_view key, const std::string &v) { return raw(key, json_quote(v)); }
  JsonObj &add(std::string_view key, std::int64_t v) { return raw(key, std::to_string(v)); }
  JsonObj &add(std::string_view key, int v) { return raw(key, std::to_string(v)); }
  JsonObj &add(std::string_view key, std::uint64_t v) { return raw(key, std::to_string(v)); }
  JsonObj &add(std::string_view key, double v) { return raw(key, json_double(v)); }
  JsonObj &add(std::string_view key, bool v) { return raw(key, v ? "true" : "false"); }
  JsonObj &add(std::string_view key, const JsonObj &v) { return raw(key, v.dump()); }
  JsonObj &add(std::string_view key, const JsonArr &v);
  JsonObj &money(std::string_view key, Price p) { return raw(key, money_text(p)); }
  JsonObj &null(std::string_view key) { return raw(key, "null"); }
  JsonObj &raw(std::string_view key, std::string json) {
    items_.emplace_back(std::string(key), std::move(json));
    return *this;
  }
  bool empty() const { return items_.empty(); }
  std::string dump() const;

private:
  std::vector<std::pair<std::string, std::string>> items_;
};

class JsonArr {
public:
  JsonArr &push(const JsonObj &v) { return raw(v.dump()); }
  JsonArr &push(std::string_view v) { return raw(json_quote(v)); }
  JsonArr &push(std::int64_t v) { return raw(std::to_string(v)); }
  JsonArr &raw(std::string json) {
    items_.push_back(std::move(json));
    return *this;
  }
  bool empty() const { return items_.empty(); }
  std::string dump() const;

private:
  std::vector<std::string> items_;
};

inline JsonObj &JsonObj::add(std::string_view key, const JsonArr &v) { return raw(key, v.dump()); }

}  // namespace ooa

#endif  // OOA_CORE_JSON_WRITER_H
