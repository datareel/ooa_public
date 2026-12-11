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
// The journal report (see report.h).
// ----------------------------------------------------------- //
#include "report.h"

#include <algorithm>
#include <cstdio>
#include <fstream>

#include "json_writer.h"
#include "nlohmann/json.hpp"

namespace ooa {

namespace {
Price money_of(const nlohmann::json &j, const char *k) {
  if(!j.contains(k) || !j[k].is_number()) return 0;
  // Journal money is exact decimal text; re-read it through the decimal parser
  Price p = 0;
  parse_money(j[k].dump(), p);
  return p;
}
}  // namespace

bool build_report(const std::string &path, RunReport &r, std::string *error) {
  std::ifstream in(path);
  if(!in) {
    if(error) *error = "cannot open " + path;
    return false;
  }
  std::string line;
  std::map<std::string, int> fills_by_day;
  std::map<std::uint64_t, std::string> outcome;
  Price peak = INT64_MIN;
  while(std::getline(in, line)) {
    auto j = nlohmann::json::parse(line, nullptr, false);
    if(j.is_discarded() || !j.is_object()) continue;
    std::string ev = j.value("event", std::string());
    std::string day = j.value("time", std::string()).substr(0, 10);
    r.events[ev]++;
    if(ev == "start") r.starting_cash = money_of(j, "cash");
    if(ev == "fill") {
      r.fills++;
      fills_by_day[day]++;
      if(j.value("remaining", 1) == 0) outcome[j.value("order_id", 0ULL)] = "filled";
      else outcome[j.value("order_id", 0ULL)] = "partially_filled";
    }
    if(ev == "accepted") outcome[j.value("order_id", 0ULL)] = "working";
    if(ev == "rejected" || ev == "cancelled" || ev == "expired") {
      std::uint64_t id = j.value("order_id", 0ULL);
      std::string prev = outcome.count(id) ? outcome[id] : "";
      outcome[id] = prev == "partially_filled" ? "partially_filled_then_" + ev : ev;
    }
    if(ev == "end_of_day" || ev == "snapshot") {
      DayRow d;
      d.date = day;
      d.equity = money_of(j, "equity");
      d.cash = money_of(j, "cash");
      d.realized = money_of(j, "realized");
      d.unrealized = money_of(j, "unrealized");
      d.fees = money_of(j, "fees");
      d.margin_call = j.value("margin_call", false);
      r.final_equity = d.equity;
      if(ev == "end_of_day") {
        d.fills = fills_by_day[day];
        if(!r.days.empty() && r.days.back().date == day) r.days.back() = d;
        else r.days.push_back(d);
        peak = std::max(peak, d.equity);
        r.max_drawdown = std::max(r.max_drawdown, peak - d.equity);
      }
    }
  }
  for(const auto &kv : outcome) r.orders_by_outcome[kv.second]++;
  return true;
}

std::string format_report(const RunReport &r) {
  std::string out;
  char buf[256];
  std::snprintf(buf, sizeof(buf), "%-10s %14s %12s %12s %10s %6s %s\n", "date", "equity", "realized", "unrealized", "fees",
                "fills", "margin");
  out += buf;
  for(const DayRow &d : r.days) {
    std::snprintf(buf, sizeof(buf), "%-10s %14s %12s %12s %10s %6d %s\n", d.date.c_str(), money_text(d.equity).c_str(),
                  money_text(d.realized).c_str(), money_text(d.unrealized).c_str(), money_text(d.fees).c_str(), d.fills,
                  d.margin_call ? "CALL" : "");
    out += buf;
  }
  std::snprintf(buf, sizeof(buf), "start %s  final equity %s  change %s  max drawdown %s  fills %d\n",
                money_text(r.starting_cash).c_str(), money_text(r.final_equity).c_str(),
                money_text(r.final_equity - r.starting_cash).c_str(), money_text(r.max_drawdown).c_str(), r.fills);
  out += buf;
  out += "orders:";
  for(const auto &kv : r.orders_by_outcome) out += " " + kv.first + " " + std::to_string(kv.second);
  out += "\n";
  return out;
}

}  // namespace ooa
