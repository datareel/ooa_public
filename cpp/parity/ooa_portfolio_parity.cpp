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
// ooa_portfolio_parity: the C++ side of the ledger and margin gate (automate/tests/run_ooa_parity_tests.sh). Cases from
// stdin (python/ooa/parity/portfolio_cases.py), tab separated: ID CMD ARGS...
//   led OP;OP;...      ops: d AMOUNT | f AMOUNT | t INSTRUMENT MULT QTY UNIT FEE; answer: each trade's result, then
//                      the balances, the lots, the open instruments and check()
//   mar POS;POS;... SHARES SPOTS   POS = OCC,QTY,MULT,MARK; SHARES = T=Q,...; SPOTS = T=P,...
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ledger.h"
#include "margin.h"
#include "occ.h"

using namespace ooa;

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

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty()) continue;
    std::vector<std::string> f = split(line, '\t');
    std::ostringstream o;
    if(f[1] == "led") {
      Ledger l;
      std::int64_t ts = 0;
      for(const auto &op : split(f[2], ';')) {
        auto a = split(op, ' ');
        ts++;
        if(a[0] == "d") l.deposit(ts, std::stoll(a[1]));
        else if(a[0] == "f") l.fee(ts, std::stoll(a[1]), "fee");
        else if(a[0] == "t") {
          TradeResult r = l.trade(ts, a[1], std::stoi(a[2]), std::stoll(a[3]), std::stoll(a[4]), std::stoll(a[5]), "trade");
          o << r.cash << "," << r.realized << "," << r.closed << "," << r.opened << ";";
        }
      }
      o << "|";
      for(const char *acct : {"cash", "capital", "realized", "fees"}) o << acct << "=" << l.balance(acct) << ";";
      for(const auto &inst : l.open_instruments()) {
        o << inst << ":" << l.position(inst) << ":" << l.basis(inst) << ":" << l.multiplier(inst) << "[";
        for(const Lot &lot : l.lots(inst)) o << lot.qty << "@" << lot.unit << "@" << lot.opened << ",";
        o << "];";
      }
      o << "|" << l.transactions().size() << "|" << l.check();
    } else if(f[1] == "mar") {
      MarginInputs in;
      for(const auto &p : split(f[2], ';')) {
        if(p.empty()) continue;
        auto a = split(p, ',');
        in.options.push_back(MarginPosition{*parse_occ(a[0]), std::stoll(a[1]), std::stoi(a[2]), std::stoll(a[3])});
      }
      for(const auto &s : split(f[3], ',')) {
        if(s.empty()) continue;
        auto a = split(s, '=');
        in.shares[a[0]] = std::stoll(a[1]);
      }
      for(const auto &s : split(f[4], ',')) {
        if(s.empty()) continue;
        auto a = split(s, '=');
        in.spots[a[0]] = std::stoll(a[1]);
      }
      MarginResult r = compute_margin(in);
      o << r.option_requirement << "," << r.stock_initial << "," << r.stock_maintenance << "," << r.initial() << ","
        << r.maintenance() << "|";
      for(const auto &m : r.lines) o << m.underlying << "/" << m.kind << "/" << m.detail << "/" << m.initial << "/" << m.maintenance << ";";
    }
    std::cout << f[0] << "\t" << o.str() << "\n";
  }
  return 0;
}
