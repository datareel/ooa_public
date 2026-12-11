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
// ooa_store_parity: the C++ side of the chain store gate (automate/tests/run_ooa_parity_tests.sh). Each case (stdin,
// tab separated): ID DIR ROW;ROW;... QUERY;QUERY;... -- the rows (market data CSV) go into a new store at DIR, then
// each query: q OCC AT | u TICKER AT | c TICKER AT | r FROM TO | s | n | reopen | p ROW (one more row); writes
// "ID<TAB>answer".
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "chain_store.h"
#include "market_data.h"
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

static std::string rec(const MarketRecord &r) { return r.csv() + "/" + r.underlying; }

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty()) continue;
    std::vector<std::string> f = split(line, '\t');
    std::ostringstream o;
    ChainStore st;
    std::string err;
    if(!st.open(f[1], true, &err)) {
      std::cout << f[0] << "\terr " << err << "\n";
      continue;
    }
    for(const auto &row : split(f[2], ';')) {
      MarketRecord r;
      if(!row.empty() && parse_csv_record(row, r)) st.put(r);
    }
    for(const auto &q : split(f[3], ';')) {
      auto a = split(q, ' ');
      if(a[0] == "q") {
        auto r = st.quote_at(*parse_occ(a[1]), std::stoll(a[2]));
        o << (r ? rec(*r) : "none") << "|";
      } else if(a[0] == "u") {
        auto r = st.underlying_at(a[1], std::stoll(a[2]));
        o << (r ? rec(*r) : "none") << "|";
      } else if(a[0] == "c") {
        for(const auto &r : st.chain_at(a[1], std::stoll(a[2]))) o << rec(r) << ",";
        o << "|";
      } else if(a[0] == "r") {
        for(const auto &r : st.range(std::stoll(a[1]), std::stoll(a[2]))) o << rec(r) << ",";
        o << "|";
      } else if(a[0] == "s") {
        Timestamp x = 0, y = 0;
        if(st.time_span(x, y)) o << x << ":" << y << "|";
        else o << "empty|";
      } else if(a[0] == "n") {
        o << st.count() << "|";
      } else if(a[0] == "reopen") {
        st.close();
        st.open(f[1], false);
        o << "reopened|";
      } else if(a[0] == "p") {
        MarketRecord r;
        std::string row = q.substr(2);
        if(parse_csv_record(row, r)) st.put(r);
        o << "put|";
      }
    }
    st.close();
    std::cout << f[0] << "\t" << o.str() << "\n";
  }
  return 0;
}
