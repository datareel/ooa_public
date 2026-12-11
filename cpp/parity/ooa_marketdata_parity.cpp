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
// ooa_marketdata_parity: the C++ side of the market data gate (automate/tests/run_ooa_parity_tests.sh). Cases from
// stdin (python/ooa/parity/marketdata_cases.py), tab separated: ID CMD ARGS...; writes "ID<TAB>answer".
#include <cstdio>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "alpaca.h"
#include "calendar.h"
#include "json_writer.h"
#include "market_data.h"
#include "oi_import.h"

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

static std::string g(double x) {
  char b[40];
  std::snprintf(b, sizeof(b), "%.17g", x);
  return b;
}

static std::string rec(const MarketRecord &r) {
  return r.csv() + "/" + r.underlying + "/" + std::to_string(r.last_size) + "/" + (r.aggressor ? std::string(1, r.aggressor) : "-");
}

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty()) continue;
    std::vector<std::string> f = split(line, '\t');
    std::ostringstream o;
    const std::string &cmd = f[1];
    if(cmd == "mt") {
      o << money_text(std::stoll(f[2]));
    } else if(cmd == "pm") {
      Price p = 0;
      if(parse_money(f.size() > 2 ? f[2] : "", p)) o << p;
      else o << "none";
    } else if(cmd == "csv") {
      MarketRecord r;
      std::string why;
      if(parse_csv_record(f.size() > 2 ? f[2] : "", r, &why)) o << rec(r);
      else o << "err " << why;
    } else if(cmd == "rng") {
      SplitMix64 a(std::stoull(f[2])), b(std::stoull(f[2]));
      int n = std::stoi(f[3]);
      for(int i = 0; i < n; i++) o << a.next() << ",";
      for(int i = 0; i < n; i++) o << g(b.uniform()) << "," << g(b.normal()) << ",";
    } else if(cmd == "syn") {
      SyntheticConfig c;
      c.seed = std::stoull(f[2]);
      c.spot = std::stod(f[3]);
      c.vol = std::stod(f[4]);
      c.days = std::stoi(f[5]);
      c.steps_per_day = std::stoi(f[6]);
      c.strikes.clear();
      for(const auto &k : split(f[7], ',')) c.strikes.push_back(std::stod(k));
      for(const auto &e : split(f[8], ',')) {
        Date d;
        parse_date(e, d);
        c.expiries.push_back(d);
      }
      parse_date(f[9], c.start);
      c.skew_flow = f[10] == "1";
      c.drift = std::stod(f[11]);
      SyntheticSource s(c);
      MarketRecord r;
      while(s.next(r)) o << rec(r) << ";";
    } else if(cmd == "opt") {
      std::vector<MarketRecord> rows;
      std::string token, err;
      if(!parse_option_snapshots(f[3], std::stoll(f[2]), rows, &token, &err)) o << "err " << err;
      else {
        o << "tok " << token << ";";
        for(const auto &r : rows) o << rec(r) << ";";
      }
    } else if(cmd == "stk") {
      MarketRecord r;
      std::string err;
      if(parse_stock_snapshot(f[4], f[3], std::stoll(f[2]), r, &err)) o << rec(r);
      else o << "err " << err;
    } else if(cmd == "agg") {
      char c = aggressor_side(std::stoll(f[2]), std::stoll(f[3]), std::stoll(f[4]));
      o << (c ? std::string(1, c) : "-");
    } else if(cmd == "sw") {
      auto w = strike_window(std::stod(f[2]), std::stod(f[3]));
      o << g(w.first) << "," << g(w.second);
    } else if(cmd == "oi") {
      std::map<std::string, std::int64_t> m;
      std::string err;
      if(!parse_open_interest(f[2], m, &err)) o << "err " << err;
      for(const auto &kv : m) o << kv.first << "=" << kv.second << ";";
    } else {
      o << "unknown";
    }
    std::cout << f[0] << "\t" << o.str() << "\n";
  }
  return 0;
}
