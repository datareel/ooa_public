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
// The session helpers parity driver (port step 5b): ooa_prod's Session (cpp/src/trading/session) on a synthetic
// market with probes the windows make: preview, replace, model book, Greeks, account, submit / cancel now, snapshot
// now; and a restart (restore from a recovered journal). Python side: python/ooa/parity/session_extra_cases.py.
//
//   ooa_session_parity CASE JOURNAL_OUT      answers on stdout, the journal in JOURNAL_OUT
//
// CASE lines (tab separated): cfg KEY VALUE (seed spot vol days expiries strikes account cash slippage resume) |
// orders CSV_PATH | probe TIME KIND [ARGS] | pause TIME KIND [ARGS].
//   probe: runs in the hook (the session lock held, as a strategy) after the first event at or after TIME; KIND
//          preview CSV_PATH | submit CSV_PATH | cancel ID | greeks | book | account; those never reached run after
//          the replay
//   pause: the replay runs to TIME (run(src, until)), then KIND runs outside run() as the HTTP API's thread would:
//          replace ID QTY LIMIT STOP | submit_now CSV_PATH | cancel_now ID | snapshot | greeks | account; then the
//          replay goes on
// Doubles print %.17g, money as money_text.
// ----------------------------------------------------------- //
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "calendar.h"
#include "json_writer.h"
#include "market_data.h"
#include "recovery.h"
#include "session.h"

using namespace ooa;

namespace {

std::vector<std::string> split(const std::string &s, char c) {
  std::vector<std::string> v;
  std::string cur;
  std::istringstream is(s);
  while(std::getline(is, cur, c)) v.push_back(cur);
  return v;
}

struct Probe {
  Timestamp ts = 0;
  std::vector<std::string> w;   // kind, args
};

void d(double x) { std::printf(" %.17g", x); }
void m(Price p) { std::printf(" %s", money_text(p).c_str()); }

void print_greeks(const char *label, const BookGreeks &g) {
  std::printf("%s", label);
  d(g.delta);
  d(g.gamma);
  d(g.theta);
  d(g.vega);
  std::printf("\n");
}

OrderSubmit one_order(const std::string &path) {
  std::vector<std::pair<Timestamp, OrderSubmit>> v;
  std::string err;
  if(!load_orders_csv(path, v, &err) || v.empty()) {
    std::printf("  bad order file: %s\n", err.c_str());
    return OrderSubmit();
  }
  return v.front().second;
}

void run_probe(Session &s, const Probe &p) {
  const std::string &k = p.w[0];
  std::printf("probe %s at %s\n", k.c_str(), eastern_iso(s.now()).c_str());
  if(k == "preview") {
    OrderPreview pv = s.preview(one_order(p.w[1]));
    std::printf("  ok %d reason %s\n  money", pv.ok ? 1 : 0, pv.reason.c_str());
    for(Price x : {pv.net, pv.fees, pv.cash_change, pv.bp_before, pv.bp_after, pv.requirement_before, pv.requirement_after}) m(x);
    std::printf("\n");
    for(const PreviewLeg &l : pv.legs) {
      std::printf("  leg %s %s %lld", l.contract.to_compact().c_str(), l.intent.c_str(), static_cast<long long>(l.qty));
      m(l.price);
      m(l.bid);
      m(l.ask);
      std::printf("\n");
    }
    print_greeks("  before", pv.greeks_before);
    print_greeks("  after", pv.greeks_after);
    std::printf("  payoff");
    d(pv.payoff.max_profit);
    d(pv.payoff.max_loss);
    std::printf(" %d %d %zu", pv.payoff.unbounded_profit ? 1 : 0, pv.payoff.unbounded_loss ? 1 : 0, pv.payoff.curve.size());
    for(double b : pv.payoff.breakevens) d(b);
    std::printf("\n  curve");
    for(std::size_t i = 0; i < pv.payoff.curve.size(); i += 17) {
      d(pv.payoff.curve[i].first);
      d(pv.payoff.curve[i].second);
    }
    std::printf("\n");
  } else if(k == "submit") {
    std::printf("  id %llu\n", static_cast<unsigned long long>(s.submit(one_order(p.w[1]))));
  } else if(k == "replace") {
    std::string why;
    Price lim = 0, stop = 0;
    parse_money(p.w[3], lim);
    parse_money(p.w[4], stop);
    std::uint64_t id = s.replace_now(std::strtoull(p.w[1].c_str(), nullptr, 10), std::atoll(p.w[2].c_str()), lim, stop, why);
    std::printf("  id %llu why %s\n", static_cast<unsigned long long>(id), why.c_str());
  } else if(k == "submit_now") {
    std::printf("  id %llu\n", static_cast<unsigned long long>(s.submit_now(one_order(p.w[1]))));
  } else if(k == "cancel") {
    std::printf("  %d\n", s.cancel(std::strtoull(p.w[1].c_str(), nullptr, 10)) ? 1 : 0);
  } else if(k == "cancel_now") {
    std::printf("  %d\n", s.cancel_now(std::strtoull(p.w[1].c_str(), nullptr, 10)) ? 1 : 0);
  } else if(k == "greeks") {
    print_greeks("  greeks", s.greeks());
  } else if(k == "book") {
    for(const auto &pm : s.model_book()) {
      std::printf("  %s %d %c", pm.first.name.c_str(), pm.first.stock ? 1 : 0, static_cast<char>(pm.first.right));
      for(double x : {pm.first.strike, pm.first.qty, pm.first.multiplier, pm.second.spot, pm.second.vol, pm.second.t, pm.second.r,
                      pm.second.q})
        d(x);
      std::printf("\n");
    }
  } else if(k == "account") {
    AccountSummary a = s.account();
    std::printf("  %s", a.type.c_str());
    for(Price x : {a.cash, a.collateral, a.reserved, a.buying_power, a.long_option_value, a.initial_requirement,
                   a.maintenance_requirement, a.excess, a.market_value, a.equity, a.realized, a.unrealized, a.fees})
      m(x);
    std::printf(" %d %d\n", a.margin_call ? 1 : 0, a.model_marks ? 1 : 0);
  } else if(k == "snapshot") {
    s.snapshot_now();
  }
}

}  // namespace

int main(int argc, char **argv) {
  if(argc != 3) {
    std::fprintf(stderr, "usage: ooa_session_parity CASE JOURNAL_OUT\n");
    return 64;
  }
  std::ifstream in(argv[1]);
  std::map<std::string, std::string> cfgv;
  std::vector<std::pair<Timestamp, OrderSubmit>> orders;
  std::vector<Probe> probes, pauses;
  std::string line, err;
  while(std::getline(in, line)) {
    auto w = split(line, '\t');
    if(w.empty()) continue;
    if(w[0] == "cfg" && w.size() >= 3) cfgv[w[1]] = w[2];
    else if(w[0] == "orders" && w.size() >= 2) {
      if(!load_orders_csv(w[1], orders, &err)) std::printf("orders: %s\n", err.c_str());
    } else if((w[0] == "probe" || w[0] == "pause") && w.size() >= 3) {
      Probe p;
      parse_time(w[1], p.ts);
      p.w.assign(w.begin() + 2, w.end());
      (w[0] == "probe" ? probes : pauses).push_back(p);
    }
  }
  auto get = [&](const char *k, const char *def) { return cfgv.count(k) ? cfgv[k] : std::string(def); };
  SyntheticConfig sc;
  sc.seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
  sc.spot = std::atof(get("spot", "100").c_str());
  sc.vol = std::atof(get("vol", "0.3").c_str());
  sc.days = std::atoi(get("days", "5").c_str());
  sc.start = Date{2026, 12, 7};
  for(const std::string &e : split(get("expiries", "2026-12-11,2026-12-18"), ',')) {
    Date dt;
    if(parse_date(e, dt)) sc.expiries.push_back(dt);
  }
  if(cfgv.count("strikes")) {
    sc.strikes.clear();
    for(const std::string &k : split(cfgv["strikes"], ',')) sc.strikes.push_back(std::atof(k.c_str()));
  }
  SessionConfig cfg;
  cfg.account_type = get("account", "cash");
  if(cfgv.count("cash")) parse_money(cfgv["cash"], cfg.starting_cash);
  cfg.fill.slippage_ticks = std::atoi(get("slippage", "0").c_str());

  Recovered rec;
  bool resume = cfgv.count("resume") > 0;
  if(resume && !recover_journal(cfgv["resume"], rec, &err)) {
    std::printf("recover: %s\n", err.c_str());
    return 1;
  }
  SyntheticSource peek(sc);
  MarketRecord first;
  Timestamp start = peek.next(first) ? first.ts : INT64_MAX;
  for(const auto &o : orders) start = std::min(start, o.first);
  if(resume) start = rec.last_ts;
  std::ofstream journal(argv[2], std::ios::trunc);
  Session s(cfg, journal, start);
  if(resume) s.restore(rec.ledger, rec.working, rec.next_order_id, rec.check_json());
  for(auto &o : orders)
    if(!resume || o.first > start) s.schedule_order(o.first, o.second);
  std::size_t next = 0;
  s.set_hook([&](Session &ss, const Event &, Timestamp now) {
    while(next < probes.size() && now >= probes[next].ts) run_probe(ss, probes[next++]);
  });
  SyntheticSource src(sc);
  for(const Probe &p : pauses) {
    s.run(src, p.ts);
    std::printf("pause at %s\n", eastern_iso(s.now()).c_str());
    run_probe(s, p);
  }
  s.run(src);
  while(next < probes.size()) run_probe(s, probes[next++]);
  print_greeks("end greeks", s.greeks());
  std::printf("end events %zu recent %zu last %s\n", s.events_run(), s.recent_journal().size(),
              s.recent_journal().empty() ? "" : s.recent_journal().back().substr(0, 60).c_str());
  return 0;
}
