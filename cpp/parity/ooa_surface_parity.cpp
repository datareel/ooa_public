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
// ooa_surface_parity: the C++ side of the expiry cutoff and vol surface gate (automate/tests/run_ooa_parity_tests.sh).
// Cases from stdin (python/ooa/parity/surface_cases.py), tab separated: ID CMD ARGS...; writes "ID<TAB>answer".
//   cut OCC                       expiry_cutoff of default_contract(OCC)
//   yte NOW OCC                   years_to_expiry (%.17g)
//   div NOW UNTIL EX:AMT ...      DividendSchedule::times -> t:amount list (%.17g)
//   surf UNDER SPOT NOW R Q Q1;Q2;... | QK1,QT1;...   build_surface then each query's iv, the smiles, calendar_check
//        a quote: OCC,bid,ask (Price units)
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "contract.h"
#include "event_queue.h"
#include "inputs.h"
#include "occ.h"
#include "vol_surface.h"

using namespace ooa;
using namespace ooa::pricing;

static std::vector<std::string> split(const std::string &s, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for(char c : s) {
    if(c == sep) {
      out.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  out.push_back(cur);
  return out;
}

static std::string g(double x) {
  char b[40];
  std::snprintf(b, sizeof(b), "%.17g", x);
  return b;
}

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty()) continue;
    std::vector<std::string> f = split(line, '\t');
    std::ostringstream o;
    const std::string &cmd = f[1];
    if(cmd == "cut") {
      o << expiry_cutoff(default_contract(*parse_occ(f[2])));
    } else if(cmd == "yte") {
      o << g(years_to_expiry(std::stoll(f[2]), default_contract(*parse_occ(f[3]))));
    } else if(cmd == "div") {
      DividendSchedule ds;
      for(std::size_t i = 4; i < f.size(); i++) {
        auto p = split(f[i], ':');
        ds.entries.push_back({std::stoll(p[0]), std::stod(p[1])});
      }
      std::string sep;
      for(const CashDividend &d : ds.times(std::stoll(f[2]), std::stoll(f[3]))) {
        o << sep << g(d.t) << ":" << g(d.amount);
        sep = ",";
      }
    } else if(cmd == "surf") {
      std::vector<QuoteUpdate> qs;
      for(const std::string &q : split(f[7], ';')) {
        if(q.empty()) continue;
        auto p = split(q, ',');
        QuoteUpdate u;
        u.contract = *parse_occ(p[0]);
        u.bid = std::stoll(p[1]);
        u.ask = std::stoll(p[2]);
        qs.push_back(u);
      }
      VolSurface s = build_surface(f[2], qs, std::stod(f[3]), std::stoll(f[4]), std::stod(f[5]), std::stod(f[6]));
      for(const Smile &sm : s.smiles) {
        o << "S" << sm.expiry.year << "-" << sm.expiry.month << "-" << sm.expiry.day << "/" << g(sm.t) << "/" << g(sm.forward);
        for(const SmilePoint &p : sm.points) o << "|" << g(p.strike) << "/" << g(p.k) << "/" << g(p.iv) << "/" << p.right;
        o << ";";
      }
      for(const std::string &q : split(f[8], ';')) {
        if(q.empty()) continue;
        auto p = split(q, ',');
        o << "Q" << g(s.iv(std::stod(p[0]), std::stod(p[1]))) << ";";
      }
      o << "C" << s.calendar_check();
    } else {
      o << "unknown";
    }
    std::cout << f[0] << "\t" << o.str() << "\n";
  }
  return 0;
}
