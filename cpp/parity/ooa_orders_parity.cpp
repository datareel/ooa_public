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
// ooa_orders_parity: the C++ side of the orders and fills gate. Cases (stdin, tab separated): ID CMD ARGS...
//   fill ORDER QUOTE CFG | combo ORDER LEGQUOTES CFG | stop ORDER QUOTE | floor QUOTE CFG | fee FEES N FIRST | avg FV F
//   ORDER: intent,type,limit,stop,triggered,qty,filled[,LEG,...] with LEG = OCC:intent:ratio
//   QUOTE: bid,ask,bid_size,ask_size,volume,oi (or "-" = none); LEGQUOTES: QUOTE;QUOTE;...
//   CFG: slippage_ticks,tick,cap,min_oi,min_volume,unknown_passes
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "orders.h"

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

static OrderType type_of(const std::string &s) {
  if(s == "limit") return OrderType::Limit;
  if(s == "stop") return OrderType::Stop;
  if(s == "stop_limit") return OrderType::StopLimit;
  return OrderType::Market;
}

static Order order_of(const std::string &s) {
  auto a = split(s, ',');
  Order o;
  parse_intent(a[0], o.intent);
  o.type = type_of(a[1]);
  o.limit = std::stoll(a[2]);
  o.stop = std::stoll(a[3]);
  o.triggered = a[4] == "1";
  o.quantity = std::stoll(a[5]);
  o.filled = std::stoll(a[6]);
  for(std::size_t i = 7; i < a.size(); i++) {
    auto l = split(a[i], ':');
    OrderLeg leg;
    leg.contract = *parse_occ(l[0]);
    parse_intent(l[1], leg.intent);
    leg.ratio = std::stoi(l[2]);
    o.legs.push_back(leg);
  }
  return o;
}

static QuoteUpdate quote_of(const std::string &s) {
  auto a = split(s, ',');
  QuoteUpdate q;
  q.bid = std::stoll(a[0]);
  q.ask = std::stoll(a[1]);
  q.bid_size = std::stoll(a[2]);
  q.ask_size = std::stoll(a[3]);
  q.volume = std::stoll(a[4]);
  q.open_interest = std::stoll(a[5]);
  return q;
}

static FillConfig cfg_of(const std::string &s) {
  auto a = split(s, ',');
  FillConfig c;
  c.slippage_ticks = std::stoi(a[0]);
  c.tick = std::stoll(a[1]);
  c.cap_by_displayed_size = a[2] == "1";
  c.min_open_interest = std::stoll(a[3]);
  c.min_volume = std::stoll(a[4]);
  c.unknown_passes = a[5] == "1";
  c.combo_payoff_cap = a.size() > 6 && a[6] == "1";
  return c;
}

int main() {
  std::string line;
  while(std::getline(std::cin, line)) {
    if(line.empty()) continue;
    auto f = split(line, '\t');
    std::ostringstream o;
    if(f[1] == "fill") {
      FillDecision d = simulate_fill(order_of(f[2]), quote_of(f[3]), cfg_of(f[4]));
      o << d.qty << "," << d.price << "," << d.why_not;
    } else if(f[1] == "combo") {
      std::vector<QuoteUpdate> qs;
      std::vector<const QuoteUpdate *> ptr;
      std::vector<std::string> parts;
      if(!f[3].empty()) parts = split(f[3], ';');
      qs.reserve(parts.size());
      for(const auto &p : parts) qs.push_back(p == "-" ? QuoteUpdate{} : quote_of(p));
      for(std::size_t i = 0; i < parts.size(); i++) ptr.push_back(parts[i] == "-" ? nullptr : &qs[i]);
      ComboFill c = simulate_combo(order_of(f[2]), ptr, cfg_of(f[4]));
      o << c.fills << "," << c.net << "," << c.why_not << "[";
      for(Price p : c.leg_prices) o << p << ",";
      o << "]";
    } else if(f[1] == "range") {
      Price lo = 0, hi = 0;
      if(combo_payoff_range(order_of(f[2]), lo, hi)) o << lo << "," << hi;
      else o << "none";
    } else if(f[1] == "stop") {
      o << stop_triggered(order_of(f[2]), quote_of(f[3]));
    } else if(f[1] == "floor") {
      o << liquidity_floor(quote_of(f[2]), cfg_of(f[3]));
    } else if(f[1] == "fee") {
      auto a = split(f[2], ',');
      FeeSchedule s;
      s.per_contract = std::stoll(a[0]);
      s.min_per_order = std::stoll(a[1]);
      s.regulatory_per_contract = std::stoll(a[2]);
      o << s.fill_fee(std::stoll(f[3]), f[4] == "1");
    } else if(f[1] == "avg") {
      Order x;
      x.filled_value = std::stoll(f[2]);
      x.filled = std::stoll(f[3]);
      o << x.average_price() << "," << to_string(x.working_type());
    }
    std::cout << f[0] << "\t" << o.str() << "\n";
  }
  return 0;
}
