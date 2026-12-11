// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/04/2026
// Date Last Modified: 12/04/2026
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
// The analytics parity driver (port step 5a): ooa_prod's model_value, attribute and what_if
// (cpp/src/portfolio/analytics) on the cases python/ooa/parity/analytics_cases.py writes, one answer line per case,
// every number %.17g. Case lines (P = stock right strike qty multiplier, M = spot vol t r q):
//   mv ID P M                         -> ID value
//   at ID P M0 M1                     -> ID total delta gamma vega theta rho vanna volga residual
//   wi ID N (P M)xN NS s.. NV v.. D   -> ID then per scenario: pnl by_position...
// ----------------------------------------------------------- //
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "analytics.h"

using namespace ooa;

static double num(std::istringstream &in) {
  std::string tok;
  in >> tok;
  return std::strtod(tok.c_str(), nullptr);
}
static ModelPosition pos(std::istringstream &in) {
  ModelPosition p;
  std::string stock, right;
  in >> stock >> right;
  p.stock = stock == "1";
  p.right = right == "P" ? OptionRight::Put : OptionRight::Call;
  p.strike = num(in);
  p.qty = num(in);
  p.multiplier = num(in);
  return p;
}
static MarketState mkt(std::istringstream &in) {
  MarketState m;
  m.spot = num(in);
  m.vol = num(in);
  m.t = num(in);
  m.r = num(in);
  m.q = num(in);
  return m;
}
static void put(double x) { std::printf(" %.17g", x); }

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty() || line[0] == '#') continue;
    std::istringstream in(line);
    std::string kind, id;
    in >> kind >> id;
    std::printf("%s", id.c_str());
    if(kind == "mv") {
      ModelPosition p = pos(in);
      put(model_value(p, mkt(in)));
    } else if(kind == "at") {
      ModelPosition p = pos(in);
      MarketState m0 = mkt(in), m1 = mkt(in);
      Attribution a = attribute(p, m0, m1);
      for(double x : {a.total, a.delta, a.gamma, a.vega, a.theta, a.rho, a.vanna, a.volga, a.residual}) put(x);
    } else if(kind == "wi") {
      int n = static_cast<int>(num(in));
      std::vector<ModelPosition> book;
      std::vector<MarketState> now;
      for(int i = 0; i < n; i++) {
        book.push_back(pos(in));
        now.push_back(mkt(in));
      }
      std::vector<double> sp, vp;
      int ns = static_cast<int>(num(in));
      for(int i = 0; i < ns; i++) sp.push_back(num(in));
      int nv = static_cast<int>(num(in));
      for(int i = 0; i < nv; i++) vp.push_back(num(in));
      double days = num(in);
      for(const ScenarioResult &r : what_if(book, now, sp, vp, days)) {
        put(r.pnl);
        for(double x : r.by_position) put(x);
      }
    }
    std::printf("\n");
  }
  return 0;
}
