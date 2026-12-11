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
// Helpers for scenario tests: build quotes, underlying prints and orders by hand, run a Session over them.
// ----------------------------------------------------------- //
#ifndef OOA_TEST_SCENARIO_H
#define OOA_TEST_SCENARIO_H

#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "calendar.h"
#include "json_writer.h"
#include "market_data.h"
#include "session.h"

namespace scen {

using namespace ooa;

inline Timestamp et(const char *s) {
  Timestamp t = 0;
  parse_time(s, t);
  return t;
}

inline Price usd(const char *s) {
  Price p = 0;
  parse_money(s, p);
  return p;
}

inline MarketRecord opt(const char *time, const char *occ, const char *bid, const char *ask, std::int64_t bid_size = 10,
                        std::int64_t ask_size = 10, std::int64_t oi = 1000, std::int64_t vol = 500) {
  MarketRecord r;
  r.ts = et(time);
  r.kind = MarketRecord::Kind::Option;
  auto c = parse_occ(occ);
  if(!c) throw std::invalid_argument(std::string("bad OCC symbol in a test: ") + occ);
  r.contract = *c;
  r.underlying = default_contract(r.contract).underlying;
  r.bid = usd(bid);
  r.ask = usd(ask);
  r.bid_size = bid_size;
  r.ask_size = ask_size;
  r.open_interest = oi;
  r.volume = vol;
  return r;
}

inline MarketRecord und(const char *time, const char *ticker, const char *price) {
  MarketRecord r;
  r.ts = et(time);
  r.kind = MarketRecord::Kind::Underlying;
  r.underlying = ticker;
  r.last = usd(price);
  return r;
}

inline OrderSubmit order(const char *intent, const char *occ, std::int64_t qty, const char *limit = nullptr) {
  OrderSubmit o;
  o.intent = intent;
  auto c = parse_occ(occ);
  if(!c) throw std::invalid_argument(std::string("bad OCC symbol in a test: ") + occ);
  o.contract = *c;
  o.quantity = qty;
  if(limit) o.limit = usd(limit);
  o.decision = {{"test", "scenario"}};
  return o;
}

struct Run {
  std::ostringstream journal;
  Session session;
  Run(SessionConfig cfg, Timestamp start) : session(std::move(cfg), journal, start) {}
  std::vector<std::string> lines() const {
    std::vector<std::string> v;
    std::istringstream is(journal.str());
    std::string l;
    while(std::getline(is, l)) v.push_back(l);
    return v;
  }
  // Lines of one event
  std::vector<std::string> events(const std::string &name) const {
    std::vector<std::string> v;
    for(const auto &l : lines())
      if(l.find("\"event\": \"" + name + "\"") != std::string::npos) v.push_back(l);
    return v;
  }
};

inline SessionConfig base_config() {
  SessionConfig c;
  c.starting_cash = usd("100000");
  c.fees.per_contract = usd("0.65");
  return c;
}

}  // namespace scen

#endif  // OOA_TEST_SCENARIO_H
