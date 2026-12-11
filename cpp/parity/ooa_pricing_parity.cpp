// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/02/2026
// Date Last Modified: 12/02/2026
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
// ooa_pricing_parity: the C++ side of the pricing parity gate. Built against ooa_prod's own pricing sources
// (automate/tests/run_ooa_parity_tests.sh), it reads cases on stdin and prints ooa_prod's answers with %.17g, which
// the Python side (python/ooa/parity/pricing_cases.py) compares with its own. One case a line:
//
//   bsm  ID C|P S K T r q sigma
//   tree ID C|P S K T r q sigma american(0|1) steps crr|lr NDIV [t amount]...
//   ivb  ID C|P S K T r q guess price
//   iva  ID C|P S K T r q american steps crr|lr price NDIV [t amount]...
//
// Output: "bsm|tree ID price delta gamma theta_per_year theta_per_day vega_per_point rho_per_point" and
// "ivb|iva ID status sigma iterations used_brent".
// ----------------------------------------------------------- //
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

#include "binomial.h"
#include "bsm.h"
#include "iv.h"

using namespace ooa::pricing;
using ooa::OptionRight;

// A number token with strtod, so "nan" and "inf" read as Python writes them (istream >> double refuses them)
static std::istringstream &operator>>(std::istringstream &in, double &x) {
  std::string tok;
  if(static_cast<std::istream &>(in) >> tok) x = std::strtod(tok.c_str(), nullptr);
  return in;
}

static void put_greeks(const std::string &kind, const std::string &id, const Greeks &g) {
  std::printf("%s %s %.17g %.17g %.17g %.17g %.17g %.17g %.17g\n", kind.c_str(), id.c_str(), g.price, g.delta, g.gamma,
              g.theta_per_year, g.theta_per_day, g.vega_per_point, g.rho_per_point);
}

static void put_iv(const std::string &kind, const std::string &id, const IvResult &r) {
  std::printf("%s %s %s %.17g %d %d\n", kind.c_str(), id.c_str(), to_string(r.status), r.sigma, r.iterations,
              r.used_brent ? 1 : 0);
}

static void read_divs(std::istringstream &in, TreeInputs &t) {
  int n = 0;
  in >> n;
  for(int k = 0; k < n; k++) {
    CashDividend d;
    in >> d.t >> d.amount;
    t.dividends.push_back(d);
  }
}

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty() || line[0] == '#') continue;
    std::istringstream in(line);
    std::string kind, id, right, method;
    in >> kind >> id >> right;
    OptionRight rt = right == "P" ? OptionRight::Put : OptionRight::Call;
    if(kind == "bsm") {
      BsmInputs b;
      b.right = rt;
      in >> b.spot >> b.strike >> b.t >> b.r >> b.q >> b.sigma;
      put_greeks(kind, id, bsm_greeks(b));
    } else if(kind == "tree") {
      TreeInputs t;
      int am = 1;
      t.right = rt;
      in >> t.spot >> t.strike >> t.t >> t.r >> t.q >> t.sigma >> am >> t.steps >> method;
      t.american = am != 0;
      t.method = method == "crr" ? TreeMethod::CRR : TreeMethod::LeisenReimer;
      read_divs(in, t);
      put_greeks(kind, id, binomial_greeks(t));
    } else if(kind == "ivb") {
      BsmInputs b;
      double price = 0;
      b.right = rt;
      in >> b.spot >> b.strike >> b.t >> b.r >> b.q >> b.sigma >> price;
      put_iv(kind, id, bsm_implied_vol(price, b));
    } else if(kind == "iva") {
      TreeInputs t;
      int am = 1;
      double price = 0;
      t.right = rt;
      in >> t.spot >> t.strike >> t.t >> t.r >> t.q >> am >> t.steps >> method >> price;
      t.american = am != 0;
      t.method = method == "crr" ? TreeMethod::CRR : TreeMethod::LeisenReimer;
      read_divs(in, t);
      put_iv(kind, id, american_implied_vol(price, t));
    } else {
      std::fprintf(stderr, "unknown case kind %s\n", kind.c_str());
      return 64;
    }
  }
  return 0;
}
