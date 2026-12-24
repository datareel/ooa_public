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
// ooa_core_parity: the C++ side of the ooa.core parity gate (automate/tests/run_ooa_parity_tests.sh). Reads cases
// from stdin (python/ooa/parity/core_cases.py), one per line, fields separated by tabs: ID CMD ARGS...; writes
// "ID<TAB>answer" per case with ooa_prod's own cpp/src/core code.
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "calendar.h"
#include "clock.h"
#include "contract.h"
#include "event_queue.h"
#include "occ.h"

using namespace ooa;

static std::vector<std::string> split(const std::string &s) {
  std::vector<std::string> out;
  std::string cur;
  for(char c : s) {
    if(c == '\t') {
      out.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  out.push_back(cur);
  return out;
}

static std::string d2s(const Date &d) { return date_text(d); }

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty()) continue;
    std::vector<std::string> f = split(line);
    const std::string &id = f[0], &cmd = f[1];
    std::ostringstream o;
    auto I = [&](std::size_t i) { return std::stoll(f[i]); };
    if(cmd == "occ") {
      std::string err;
      auto r = parse_occ(f.size() > 2 ? f[2] : "", &err);
      if(!r) o << "err " << err;
      else o << "ok " << r->to_compact() << "|" << r->to_occ21() << "|" << r->root << "|" << d2s(r->expiry) << "|"
             << static_cast<char>(r->right) << "|" << r->strike_milli;
    } else if(cmd == "dfc") {
      o << days_from_civil(Date{static_cast<int>(I(2)), static_cast<int>(I(3)), static_cast<int>(I(4))});
    } else if(cmd == "cfd") {
      o << d2s(civil_from_days(I(2)));
    } else if(cmd == "wd") {
      o << weekday(Date{static_cast<int>(I(2)), static_cast<int>(I(3)), static_cast<int>(I(4))});
    } else if(cmd == "add") {
      o << d2s(add_days(Date{static_cast<int>(I(2)), static_cast<int>(I(3)), static_cast<int>(I(4))}, static_cast<int>(I(5))));
    } else if(cmd == "ec") {
      Date d{static_cast<int>(I(2)), static_cast<int>(I(3)), static_cast<int>(I(4))};
      o << (early_close_day(d) ? 1 : 0) << " " << market_close_minute(d);
    } else if(cmd == "dst") {
      o << (eastern_dst(Date{static_cast<int>(I(2)), static_cast<int>(I(3)), static_cast<int>(I(4))}, static_cast<int>(I(5))) ? 1 : 0);
    } else if(cmd == "e2u") {
      o << eastern_to_utc(Date{static_cast<int>(I(2)), static_cast<int>(I(3)), static_cast<int>(I(4))}, static_cast<int>(I(5)),
                          static_cast<int>(I(6)), static_cast<int>(I(7)));
    } else if(cmd == "u2e") {
      int sod = 0;
      Date d = utc_to_eastern_date(I(2), &sod);
      o << d2s(d) << " " << sod << " " << eastern_iso(I(2));
    } else if(cmd == "pt") {
      Timestamp t = 0;
      if(parse_time(f.size() > 2 ? f[2] : "", t)) o << t;
      else o << "none";
    } else if(cmd == "pd") {
      Date d;
      if(parse_date(f.size() > 2 ? f[2] : "", d)) o << d2s(d);
      else o << "none";
    } else if(cmd == "dc") {
      auto r = parse_occ(f[2]);
      if(!r) o << "bad";
      else {
        Contract c = default_contract(*r);
        o << c.underlying << " " << c.multiplier << " " << to_string(c.exercise) << " " << to_string(c.settlement) << " "
          << to_string(c.settle_time);
      }
    } else if(cmd == "lt") {
      auto a = parse_occ(f[2]), b = parse_occ(f[3]);
      o << ((*a < *b) ? 1 : 0) << ((*b < *a) ? 1 : 0);
    } else if(cmd == "eq") {
      // ops: "p TS" push a timer, "f FLOOR" set the floor, "o" pop; answer: the popped ts:seq list
      EventQueue q;
      std::string sep;
      for(std::size_t i = 2; i < f.size(); i++) {
        const std::string &op = f[i];
        if(op[0] == 'p') o << "";   // pushes print nothing
        if(op[0] == 'p') q.push(std::stoll(op.substr(2)), Timer{0, ""});
        else if(op[0] == 'f') q.set_floor(std::stoll(op.substr(2)));
        else if(op[0] == 'o' && !q.empty()) {
          Event e = q.pop();
          o << sep << e.ts << ":" << e.seq;
          sep = ",";
        }
      }
    } else if(cmd == "clk") {
      // a replay clock advanced to each time in turn
      SimClock c = SimClock::replay(I(2));
      std::string sep;
      for(std::size_t i = 3; i < f.size(); i++) {
        o << sep << c.advance_to(std::stoll(f[i]));
        sep = ",";
      }
    } else {
      o << "unknown";
    }
    std::cout << id << "\t" << o.str() << "\n";
  }
  return 0;
}
