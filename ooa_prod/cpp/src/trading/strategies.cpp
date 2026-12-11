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
// Multi-leg order builders (see strategies.h).
// ----------------------------------------------------------- //
#include "strategies.h"

#include <cstdlib>

#include "orders.h"

namespace ooa {

namespace {
OrderSubmit combo(std::vector<OrderLegSpec> legs, std::int64_t qty, Price limit, const char *tag) {
  OrderSubmit o;
  o.intent = "COMBO";
  o.legs = std::move(legs);
  o.contract = o.legs.front().contract;
  o.quantity = qty;
  o.limit = limit;
  o.type = limit != 0 ? "limit" : "market";
  o.tag = tag;
  return o;
}
}  // namespace

OrderSubmit vertical(const OccSymbol &buy, const OccSymbol &sell, std::int64_t qty, Price limit) {
  return combo({{buy, "BTO", 1}, {sell, "STO", 1}}, qty, limit, "vertical");
}

OrderSubmit straddle(const OccSymbol &call, const OccSymbol &put, std::int64_t qty, bool buy, Price limit) {
  const char *in = buy ? "BTO" : "STO";
  return combo({{call, in, 1}, {put, in, 1}}, qty, limit, buy ? "long_straddle" : "short_straddle");
}

OrderSubmit strangle(const OccSymbol &call, const OccSymbol &put, std::int64_t qty, bool buy, Price limit) {
  const char *in = buy ? "BTO" : "STO";
  return combo({{call, in, 1}, {put, in, 1}}, qty, limit, buy ? "long_strangle" : "short_strangle");
}

OrderSubmit iron_condor(const OccSymbol &long_put, const OccSymbol &short_put, const OccSymbol &short_call,
                        const OccSymbol &long_call, std::int64_t qty, Price limit) {
  return combo({{long_put, "BTO", 1}, {short_put, "STO", 1}, {short_call, "STO", 1}, {long_call, "BTO", 1}}, qty, limit,
               "iron_condor");
}

OrderSubmit calendar(const OccSymbol &near_short, const OccSymbol &far_long, std::int64_t qty, Price limit) {
  return combo({{far_long, "BTO", 1}, {near_short, "STO", 1}}, qty, limit, "calendar");
}

std::string legs_text(const std::vector<OrderLegSpec> &legs) {
  std::string s;
  for(const auto &l : legs) s += (s.empty() ? "" : "|") + l.intent + ":" + l.contract.to_compact() + "*" + std::to_string(l.ratio);
  return s;
}

bool parse_legs(const std::string &s, std::vector<OrderLegSpec> &out, std::string *error) {
  out.clear();
  std::size_t p = 0;
  while(p <= s.size()) {
    std::size_t q = s.find('|', p);
    std::string l = s.substr(p, q == std::string::npos ? std::string::npos : q - p);
    std::size_t colon = l.find(':'), star = l.find('*');
    auto bad = [&](const char *w) {
      if(error) *error = w;
      return false;
    };
    if(colon == std::string::npos) return bad("combo leg must be INTENT:SYMBOL[*RATIO]");
    OrderLegSpec leg;
    leg.intent = l.substr(0, colon);
    Intent tmp;
    if(!parse_intent(leg.intent, tmp)) return bad("bad leg intent");
    auto occ = parse_occ(l.substr(colon + 1, star == std::string::npos ? std::string::npos : star - colon - 1));
    if(!occ) return bad("bad leg OCC symbol");
    leg.contract = *occ;
    leg.ratio = star == std::string::npos ? 1 : std::atoi(l.c_str() + star + 1);
    if(leg.ratio <= 0) return bad("bad leg ratio");
    out.push_back(leg);
    if(q == std::string::npos) break;
    p = q + 1;
  }
  return !out.empty();
}

}  // namespace ooa
