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
// The AI traders' scoreboard (see scoreboard.h).
// ----------------------------------------------------------- //
#include "scoreboard.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "json_writer.h"
#include "nlohmann/json.hpp"

namespace fs = std::filesystem;

namespace ooa {

using J = nlohmann::json;

namespace {
Price money(const J &j, const char *k) {
  if(!j.is_object() || !j.contains(k) || !j[k].is_number()) return 0;
  Price p = 0;
  parse_money(j[k].dump(), p);
  return p;
}
std::int64_t num(const J &j, const char *k) { return j.is_object() && j.contains(k) && j[k].is_number_integer() ? j[k].get<std::int64_t>() : 0; }
Price spread_paid(const J &f) {
  Price bid = money(f, "bid"), ask = money(f, "ask"), px = money(f, "price");
  if(bid <= 0 || ask <= 0) return 0;
  Price mid = (bid + ask) / 2;
  std::int64_t mult = f.is_object() && f.contains("multiplier") && f["multiplier"].is_number_integer() ? f["multiplier"].get<std::int64_t>() : 100;
  return std::llabs(px - mid) * num(f, "qty") * mult;   // shares (12/06/2026) carry multiplier 1
}
}  // namespace

bool score_trader(const std::string &folder, TraderScore &s, std::string *error) {
  s.name = fs::path(folder).filename().string();
  std::ifstream in((fs::path(folder) / "journal.jsonl").string());
  if(!in) {
    if(error) *error = folder + ": no journal.jsonl";
    return false;
  }
  std::string line;
  Price peak = INT64_MIN;
  auto equity_point = [&](Price e) {
    peak = std::max(peak, e);
    s.max_drawdown = std::max(s.max_drawdown, peak - e);
  };
  while(std::getline(in, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object()) continue;
    std::string ev = j.value("event", "");
    if(ev == "start") {
      s.starting_cash = money(j, "cash");
      equity_point(s.starting_cash);
    } else if(ev == "fill") {
      std::string intent = j.value("intent", "");
      bool closing = false, opening = false;
      if(intent == "COMBO") {
        for(const J &l : j["legs"]) {
          std::string li = l.value("intent", "");
          (li == "BTC" || li == "STC" ? closing : opening) = true;
          s.spread_cost += spread_paid(l);
        }
      } else {
        (intent == "BTC" || intent == "STC" ? closing : opening) = true;
        s.spread_cost += spread_paid(j);
      }
      if(opening && !closing) s.entries++;
      if(closing) {
        s.closes++;
        Price r = money(j, "realized");
        if(r > 0) s.wins++;
        if(r < 0) s.losses++;
      }
    } else if(ev == "exercise" || ev == "assignment" || ev == "cash_settlement" || ev == "expired_worthless" || ev == "early_assignment") {
      s.closes++;
      Price r = money(j, "realized");
      if(r > 0) s.wins++;
      if(r < 0) s.losses++;
    } else if(ev == "end_of_day" || ev == "snapshot") {
      s.equity = money(j, "equity");
      s.realized = money(j, "realized");
      s.unrealized = money(j, "unrealized");
      s.fees = money(j, "fees");
      equity_point(s.equity);
    }
  }
  s.pnl = s.equity - s.starting_cash;
  s.win_rate = s.wins + s.losses ? 100.0 * s.wins / (s.wins + s.losses) : 0;
  std::ifstream c((fs::path(folder) / "costs.jsonl").string());
  while(std::getline(c, line)) {
    J j = J::parse(line, nullptr, false);
    if(j.is_object()) s.ai_cost += j.value("cost_usd", 0.0);
  }
  std::ifstream d((fs::path(folder) / "decisions.jsonl").string());
  while(std::getline(d, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object() || !j.contains("run")) continue;
    s.runs++;
    if(j.contains("entries"))
      for(const J &e : j["entries"])
        if(e.value("status", "") == "refused") s.refused++;
  }
  s.net_after_ai = s.pnl / 1e4 - s.ai_cost;
  std::ifstream k((fs::path(folder) / "KILL").string());
  if(k) {
    std::string why;
    std::getline(k, why);
    s.status = "killed: " + (why.empty() ? std::string("KILL file") : why);
  }
  return true;
}

std::vector<TraderScore> scoreboard(const std::string &dir) {
  std::vector<TraderScore> out;
  std::error_code ec;
  for(const auto &e : fs::directory_iterator(dir, ec)) {
    if(!e.is_directory() || !fs::exists(e.path() / "journal.jsonl")) continue;
    TraderScore s;
    if(score_trader(e.path().string(), s)) out.push_back(s);
  }
  std::sort(out.begin(), out.end(), [](const TraderScore &a, const TraderScore &b) { return a.name < b.name; });
  return out;
}

std::string format_scoreboard(const std::vector<TraderScore> &rows) {
  std::string out;
  char buf[512];
  std::snprintf(buf, sizeof(buf), "%-18s %12s %10s %8s %6s %10s %10s %9s %10s %5s %7s  %s\n", "trader", "equity", "pnl", "win%", "w/l",
                "drawdown", "fill cost", "ai cost", "net", "runs", "refused", "status");
  out += buf;
  for(const TraderScore &s : rows) {
    std::snprintf(buf, sizeof(buf), "%-18s %12s %10s %7.1f%% %3d/%-2d %10s %10s %9.2f %10.2f %5d %7d  %s\n", s.name.c_str(),
                  money_text(s.equity).c_str(), money_text(s.pnl).c_str(), s.win_rate, s.wins, s.losses, money_text(s.max_drawdown).c_str(),
                  money_text(s.spread_cost + s.fees).c_str(), s.ai_cost, s.net_after_ai, s.runs, s.refused, s.status.c_str());
    out += buf;
  }
  return out;
}

}  // namespace ooa
