// ----------------------------------------------------------- //
// C++ Source Code File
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
// ooa: the Open Options Analysis command line (virtual trading only).
//
//   ooa synth   --out FILE.csv [--underlying SYN --spot 100 --vol 0.3 --days 5 --seed 1 --start YYYY-MM-DD
//                               --expiries YYYY-MM-DD,... --strikes 90,95,100]
//   ooa import  --csv FILE --db DIR                     CSV quotes into the DataReel chain store
//   ooa clock   [--db DIR]                              now (ET/UTC), or the store's first/last record time
//   ooa quote   --db DIR SYMBOL [--at TIME]             latest quote of a contract (OCC) or underlying (ticker)
//   ooa chain   --db DIR TICKER [--at TIME]             latest quote of every contract of an underlying
//   ooa order   --orders FILE TIME INTENT SYMBOL QTY [LIMIT] [--tag T] [--decision k=v;k=v]
//                                                       append a checked order to an orders script
//   ooa run     --data csv:FILE|db:DIR|synthetic[:SEED] [--orders FILE] --journal OUT [--cash N] [--fees FILE]
//               [--slippage N] [--min-oi N] [--min-volume N] [--until TIME]
//               [--account cash|margin] [--early-assignment P_DEEP,P_DIVIDEND,SEED] [--dividends T:DATE:AMT,...]
//   ooa account|positions|pnl --journal FILE            the journal's last snapshot
//   ooa report  --journal FILE                          the daily report (equity, P&L, fills, drawdown, orders)
//   ooa recover --journal FILE                          rebuild the books from a journal, check the last snapshot
//   ooa live    --underlyings SPY,QQQ --journal FILE [--resume] [--record FILE.csv] [--feed indicative|opra]
//               [--poll-seconds 15] [--polls N] [--minutes M] [--api-port P] [--web DIR] [--oi FILE.json]
//               [--smoke] [--account cash|margin] [--cash N] [--fees FILE] [--strike-pct 15] [--max-quote-age-sec 60]
//               --max-quote-age-sec: no fill, take profit or stop on an older option quote (0: off; also traders live, cores host)
//               --strike-pct: option snapshots for strikes within +/- this percent of the underlying (0: all)
//               live paper trading on Alpaca snapshots (keys from APCA_API_KEY_ID / APCA_API_SECRET_KEY, else
//               OOA's encrypted keys database; never printed). --smoke places one virtual BTO and one STC of a near-the-money call to check fills.
//               --api-port serves the HTTP JSON API (and the web folder) on 127.0.0.1.
//   ooa traders run --config FILE.json --data SRC --out DIR [--until TIME] [--prompt FILE]
//   ooa traders live --config FILE.json --out DIR [--polls N] [--minutes M] [--feed opra]   (live market data, virtual fills)
//   ooa traders scoreboard --dir DIR | kill NAME --dir DIR [--reason TEXT] | resume NAME --dir DIR
//                                                       the AI options traders (virtual; agents/ai_trader.h)
//   run / live  [--strategy flow[:T1,T2]]                attach the example options-flow strategy
//   run         [--api-port P --web DIR [--hold SECONDS]] serve the API / UI over the finished replay
//   ooa surface --db DIR TICKER [--at TIME]             the implied vol surface (IV by strike per expiry)
//   ooa whatif  --db DIR --journal FILE [--at TIME] [--spot -10,-5,0,5,10] [--vol -5,0,5] [--days N]
//                                                       the journal's positions repriced under shifts
//   ooa attribute --db DIR --journal FILE --from TIME --to TIME
//                                                       Greek P&L attribution of the positions between two times
//   ooa keys    init|list|set NAME|rm NAME|check|info|path|source|kms ...|smartcard add
//                                                       OOA's encrypted key store (EPDB; api/keys_cmd.h, docs/keys.md)
//   ooa order   ... COMBO "BTO:SYM*1|STO:SYM*1" QTY [NET] (a multi-leg order; NET: debit > 0, credit < 0)
//               [--type stop|stop_limit --stop PRICE] [--tif GTC]
//
// TIME: Eastern "2026-11-27T09:30:00", UTC "...Z", a date, or integer ns. Exit 0 on success, 1 on a usage or
// data error, 2 when a run saw an invariant violation.
// ----------------------------------------------------------- //
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <set>
#include <thread>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "calendar.h"
#include "chain_store.h"
#include "json_writer.h"
#include "market_data.h"
#include "nlohmann/json.hpp"
#include "ai_trader.h"
#include "core_manifest.h"
#include "cores.h"
#include "host_settings.h"
#include "alpaca.h"
#include "http_api.h"
#include "key_source.h"
#include "sysutil.h"
#include "keys_cmd.h"
#include "oi_import.h"
#include "options_activity.h"
#include "osa_signals.h"
#include "quote_recorder.h"
#include "recovery.h"
#include "report.h"
#include "scoreboard.h"
#include "site_export.h"
#include "trader_runner.h"
#include "session.h"
#include "analytics.h"
#include "inputs.h"
#include "iv.h"
#include "strategies.h"
#include "strategy.h"
#include "vol_surface.h"

using namespace ooa;

namespace {

struct Args {
  std::string cmd;
  std::vector<std::string> pos;
  std::map<std::string, std::string> opt;
  bool has(const std::string &k) const { return opt.count(k) > 0; }
  std::string get(const std::string &k, const std::string &d = "") const {
    auto it = opt.find(k);
    return it == opt.end() ? d : it->second;
  }
};

Args parse_args(int argc, char **argv) {
  Args a;
  if(argc > 1) a.cmd = argv[1];
  for(int i = 2; i < argc; i++) {
    std::string s = argv[i];
    if(s.rfind("--", 0) == 0 && s.size() > 2) {
      std::string k = s.substr(2);
      if(i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) a.opt[k] = argv[++i];
      else a.opt[k] = "1";
    } else {
      a.pos.push_back(s);
    }
  }
  return a;
}

int usage() {
  std::cerr << "usage: ooa synth|import|clock|quote|chain|order|run|account|positions|pnl|report|recover|live|surface|whatif|attribute|traders|cores|keys [options]\n"
               "       (every command and option: docs/cli.md)\n";
  return 1;
}

int fail(const std::string &why) {
  std::cerr << "ooa: " << why << "\n";
  return 1;
}

std::vector<std::string> split_list(const std::string &s) {
  std::vector<std::string> v;
  std::string cur;
  std::istringstream is(s);
  while(std::getline(is, cur, ','))
    if(!cur.empty()) v.push_back(cur);
  return v;
}

bool time_opt(const Args &a, const std::string &k, Timestamp def, Timestamp &out) {
  if(!a.has(k)) {
    out = def;
    return true;
  }
  return parse_time(a.get(k), out);
}

SyntheticConfig synth_config(const Args &a, std::uint64_t seed) {
  SyntheticConfig c;
  c.seed = seed;
  c.underlying = a.get("underlying", "SYN");
  c.spot = std::atof(a.get("spot", "100").c_str());
  c.vol = std::atof(a.get("vol", "0.3").c_str());
  c.days = std::atoi(a.get("days", "5").c_str());
  Date start{2026, 12, 7};
  parse_date(a.get("start", "2026-12-07"), start);
  c.start = start;
  for(const std::string &e : split_list(a.get("expiries", "2026-12-11,2026-12-18"))) {
    Date d;
    if(parse_date(e, d)) c.expiries.push_back(d);
  }
  if(a.has("strikes")) {
    c.strikes.clear();
    for(const std::string &k : split_list(a.get("strikes"))) c.strikes.push_back(std::atof(k.c_str()));
  }
  return c;
}

int cmd_synth(const Args &a) {
  if(!a.has("out")) return fail("synth needs --out FILE.csv");
  SyntheticSource src(synth_config(a, std::strtoull(a.get("seed", "1").c_str(), nullptr, 10)));
  std::ofstream out(a.get("out"));
  if(!out) return fail("cannot write " + a.get("out"));
  out << "# synthetic quotes (" << src.describe() << "): test data, not market data\n" << csv_header() << "\n";
  MarketRecord r;
  long n = 0;
  while(src.next(r)) {
    out << r.csv() << "\n";
    n++;
  }
  std::cout << "wrote " << n << " records to " << a.get("out") << "\n";
  return 0;
}

int cmd_import(const Args &a) {
  if(!a.has("csv") || !a.has("db")) return fail("import needs --csv FILE --db DIR");
  CsvReplaySource src(a.get("csv"));
  ChainStore store;
  std::string err;
  if(!store.open(a.get("db"), true, &err)) return fail(err);
  std::int64_t n = import_source(src, store, &err);
  if(n < 0) return fail(err);
  std::cout << "imported " << n << " records (store now " << store.count() << ")\n";
  return 0;
}

// db count --db DIR: the records in quotes.gxd and in the indexes; db rebuild --from A[,B] --db NEWDIR (chain_store.h)
int cmd_db(const Args &a) {
  const std::string what = a.pos.empty() ? "" : a.pos[0];
  std::string err;
  if(!a.has("db") || (what != "count" && what != "rebuild") || (what == "rebuild" && !a.has("from")))
    return fail("db count --db DIR | db rebuild --from QUOTES.GXD[,QUOTES.GXD] --db NEWDIR");
  if(what == "rebuild") {
    std::vector<std::string> from;
    std::stringstream ss(a.get("from"));
    for(std::string x; std::getline(ss, x, ',');)
      if(!x.empty()) from.push_back(x);
    const std::int64_t n = rebuild_store(from, a.get("db"), &err);
    if(n < 0) return fail(err);
    std::cout << n << " records\n";
    return 0;
  }
  const std::int64_t n = scan_quotes(a.get("db") + "/quotes.gxd", [](const MarketRecord &) { return true; }, &err);
  if(n < 0) return fail(err);
  ChainStore store;
  if(!store.open(a.get("db"), false, &err)) return fail(err);
  std::cout << n << " records, " << store.count() << " in the index\n";
  return n == store.count() ? 0 : 1;
}

void print_record(const MarketRecord &r) {
  if(r.kind == MarketRecord::Kind::Option)
    std::printf("%s  %s  bid %s x %lld  ask %s x %lld  last %s  vol %lld  oi %lld\n", eastern_iso(r.ts).c_str(),
                r.contract.to_occ21().c_str(), money_text(r.bid).c_str(), (long long)r.bid_size, money_text(r.ask).c_str(),
                (long long)r.ask_size, money_text(r.last).c_str(), (long long)r.volume, (long long)r.open_interest);
  else
    std::printf("%s  %s  %s\n", eastern_iso(r.ts).c_str(), r.underlying.c_str(), money_text(r.last).c_str());
}

int cmd_clock(const Args &a) {
  if(a.has("db")) {
    ChainStore store;
    std::string err;
    if(!store.open(a.get("db"), false, &err)) return fail(err);
    Timestamp f, l;
    if(!store.time_span(f, l)) return fail("store is empty");
    std::cout << "replay span: " << eastern_iso(f) << " ET .. " << eastern_iso(l) << " ET (" << store.count()
              << " records)\n";
    return 0;
  }
  Timestamp now = SimClock::system_wall();
  std::cout << "now: " << eastern_iso(now) << " ET (" << now << " ns UTC)\n";
  return 0;
}

int cmd_quote(const Args &a, bool chain) {
  if(!a.has("db") || a.pos.empty()) return fail(std::string(chain ? "chain" : "quote") + " needs --db DIR SYMBOL");
  ChainStore store;
  std::string err;
  if(!store.open(a.get("db"), false, &err)) return fail(err);
  Timestamp at;
  if(!time_opt(a, "at", INT64_MAX, at)) return fail("bad --at");
  if(chain) {
    auto rows = store.chain_at(a.pos[0], at);
    if(auto u = store.underlying_at(a.pos[0], at)) print_record(*u);
    for(const auto &r : rows) print_record(r);
    if(rows.empty()) return fail("no contracts for " + a.pos[0]);
    return 0;
  }
  auto occ = parse_occ(a.pos[0]);
  auto r = occ ? store.quote_at(*occ, at) : store.underlying_at(a.pos[0], at);
  if(!r) return fail("no quote for " + a.pos[0]);
  print_record(*r);
  return 0;
}

int cmd_order(const Args &a) {
  if(!a.has("orders") || a.pos.size() < 4) return fail("order needs --orders FILE TIME INTENT SYMBOL QTY [LIMIT]");
  Timestamp ts;
  if(!parse_time(a.pos[0], ts)) return fail("bad time " + a.pos[0]);
  OrderSubmit o;
  o.intent = a.pos[1];
  std::string err;
  if(o.intent == "COMBO") {
    if(!parse_legs(a.pos[2], o.legs, &err)) return fail(err);
    o.contract = o.legs.front().contract;
  } else {
    Intent in;
    if(!parse_intent(o.intent, in)) return fail("intent must be BTO, STO, BTC, STC or COMBO");
    auto occ = parse_occ(a.pos[2]);
    if(!occ) return fail("bad OCC symbol " + a.pos[2]);
    o.contract = *occ;
  }
  o.type = a.get("type");
  o.tif = a.get("tif", "DAY");
  if(a.has("stop") && !parse_money(a.get("stop"), o.stop)) return fail("bad --stop");
  o.quantity = std::atoll(a.pos[3].c_str());
  if(o.quantity <= 0) return fail("bad quantity");
  if(a.pos.size() > 4 && !parse_money(a.pos[4], o.limit)) return fail("bad limit");
  o.tag = a.get("tag");
  std::string dec = a.get("decision");
  std::istringstream is(dec);
  std::string kv;
  while(std::getline(is, kv, ';')) {
    auto eq = kv.find('=');
    if(!kv.empty()) o.decision.emplace_back(kv.substr(0, eq), eq == std::string::npos ? "" : kv.substr(eq + 1));
  }
  bool exists = std::ifstream(a.get("orders")).good();
  std::ofstream out(a.get("orders"), std::ios::app);
  if(!out) return fail("cannot write " + a.get("orders"));
  if(!exists) out << orders_csv_header() << "\n";
  out << orders_csv_row(ts, o) << "\n";
  std::cout << "queued " << o.intent << " " << o.quantity << " " << (o.legs.empty() ? o.contract.to_compact() : legs_text(o.legs))
            << " at " << eastern_iso(ts) << " ET\n";
  return 0;
}

extern std::atomic<bool> g_stop;
void on_signal(int);

std::unique_ptr<Strategy> make_strategy(const std::string &spec) {
  if(spec.rfind("flow", 0) != 0) return nullptr;
  std::vector<std::string> u = spec.size() > 5 ? split_list(spec.substr(5)) : std::vector<std::string>{};
  return std::unique_ptr<Strategy>(new FlowStrategy(u));
}

int cmd_run(const Args &a) {
  if(!a.has("data") || !a.has("journal")) return fail("run needs --data SOURCE --journal OUT");
  SessionConfig cfg;
  if(a.has("cash") && !parse_money(a.get("cash"), cfg.starting_cash)) return fail("bad --cash");
  std::string err;
  if(a.has("fees") && !cfg.fees.load(a.get("fees"), &err)) return fail(err);
  cfg.fill.slippage_ticks = std::atoi(a.get("slippage", "0").c_str());
  cfg.fill.min_open_interest = std::atoll(a.get("min-oi", "0").c_str());
  cfg.fill.min_volume = std::atoll(a.get("min-volume", "0").c_str());
  Timestamp until;
  if(!time_opt(a, "until", INT64_MAX, until)) return fail("bad --until");
  cfg.account_type = a.get("account", "cash");
  if(cfg.account_type != "cash" && cfg.account_type != "margin") return fail("--account must be cash or margin");
  if(a.has("early-assignment")) {
    auto v = split_list(a.get("early-assignment"));
    if(v.size() != 3) return fail("--early-assignment P_DEEP,P_DIVIDEND,SEED");
    cfg.early.enabled = true;
    cfg.early.p_deep_itm = std::atof(v[0].c_str());
    cfg.early.p_dividend = std::atof(v[1].c_str());
    cfg.early.seed = std::strtoull(v[2].c_str(), nullptr, 10);
  }
  for(const std::string &d : split_list(a.get("dividends"))) {
    auto c1 = d.find(':'), c2 = d.rfind(':');
    DividendEvent ev;
    if(c1 == std::string::npos || c2 == c1 || !parse_date(d.substr(c1 + 1, c2 - c1 - 1), ev.ex_date) ||
       !parse_money(d.substr(c2 + 1), ev.amount))
      return fail("--dividends TICKER:YYYY-MM-DD:AMOUNT,...");
    ev.ticker = d.substr(0, c1);
    cfg.dividends.push_back(ev);
  }

  std::vector<std::pair<Timestamp, OrderSubmit>> orders;
  if(a.has("orders") && !load_orders_csv(a.get("orders"), orders, &err)) return fail(err);

  std::unique_ptr<MarketDataSource> src;
  ChainStore store;
  std::string data = a.get("data");
  if(data.rfind("csv:", 0) == 0) {
    src.reset(new CsvReplaySource(data.substr(4)));
  } else if(data.rfind("db:", 0) == 0) {
    if(!store.open(data.substr(3), false, &err)) return fail(err);
    src.reset(new DbReplaySource(store));
  } else if(data.rfind("synthetic", 0) == 0) {
    std::uint64_t seed = data.size() > 10 ? std::strtoull(data.c_str() + 10, nullptr, 10) : 1;
    src.reset(new SyntheticSource(synth_config(a, seed)));
  } else {
    return fail("--data must be csv:FILE, db:DIR or synthetic[:SEED]");
  }
  if(!src->error().empty()) return fail(src->error());

  // The session starts at the first market record (or the first order)
  std::vector<MarketRecord> peek;
  MarketRecord first;
  Timestamp start = INT64_MAX;
  if(src->next(first)) {
    start = first.ts;
    peek.push_back(first);
  }
  for(const auto &o : orders) start = std::min(start, o.first);
  if(start == INT64_MAX) return fail("no data and no orders");
  // Re-open the source so the first record is replayed (sources are forward only)
  if(data.rfind("csv:", 0) == 0) src.reset(new CsvReplaySource(data.substr(4)));
  else if(data.rfind("db:", 0) == 0) src.reset(new DbReplaySource(store));
  else src.reset(new SyntheticSource(synth_config(a, data.size() > 10 ? std::strtoull(data.c_str() + 10, nullptr, 10) : 1)));

  std::ofstream journal(a.get("journal"), std::ios::trunc);
  if(!journal) return fail("cannot write " + a.get("journal"));
  Session s(cfg, journal, start);
  for(auto &o : orders) s.schedule_order(o.first, o.second);
  std::unique_ptr<Strategy> strat = make_strategy(a.get("strategy"));
  if(a.has("strategy") && !strat) return fail("unknown --strategy " + a.get("strategy"));
  if(strat) attach_strategy(s, *strat);
  std::unique_ptr<ApiServer> api;
  if(a.has("api-port")) {
    api.reset(new ApiServer(s, a.get("web")));
    if(api->start(std::atoi(a.get("api-port").c_str())) != 0) return fail(api->error());
    std::cout << "API on http://127.0.0.1:" << api->port() << "/\n" << std::flush;
  }
  if(api) journal << std::unitbuf;   // orders sent while the API serves reach the file at once
  s.run(*src, until);
  if(api) {
    // --hold N: keep serving the finished replay for N seconds (0 = until Ctrl-C)
    int hold = std::atoi(a.get("hold", "0").c_str());
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(hold > 0 ? hold : 100000000);
    while(!g_stop && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    api->stop();
    s.snapshot_now();   // the books after the orders taken while held (restart recovery checks against it)
  }
  journal.close();
  AccountSummary acc = s.account();
  std::cout << "events " << s.events_run() << ", orders " << s.orders().size() << ", cash " << money_text(acc.cash)
            << ", equity " << money_text(acc.equity) << ", realized " << money_text(acc.realized) << ", unrealized "
            << money_text(acc.unrealized) << ", fees " << money_text(acc.fees) << "\n";
  if(!s.violations().empty()) {
    for(const auto &v : s.violations()) std::cerr << "invariant violation: " << v << "\n";
    return 2;
  }
  return 0;
}

bool last_snapshot(const std::string &path, nlohmann::ordered_json &out, std::string &err) {
  std::ifstream in(path);
  if(!in) {
    err = "cannot open " + path;
    return false;
  }
  std::string line;
  bool found = false;
  while(std::getline(in, line)) {
    if(line.find("\"event\": \"snapshot\"") == std::string::npos && line.find("\"event\": \"end_of_day\"") == std::string::npos)
      continue;
    auto j = nlohmann::ordered_json::parse(line, nullptr, false);
    if(j.is_discarded()) continue;
    out = j;
    found = true;
  }
  if(!found) err = path + ": no snapshot";
  return found;
}

std::string num(const nlohmann::ordered_json &j, const char *k) {
  if(!j.contains(k) || j[k].is_null()) return "-";
  return j[k].dump();
}

int cmd_view(const Args &a) {
  if(!a.has("journal")) return fail(a.cmd + " needs --journal FILE");
  nlohmann::ordered_json s;
  std::string err;
  if(!last_snapshot(a.get("journal"), s, err)) return fail(err);
  std::cout << "as of " << s.value("time", std::string()) << " ET (" << s.value("event", std::string()) << ")\n";
  if(a.cmd == "account") {
    for(const char *k : {"cash", "collateral", "reserved", "buying_power", "market_value", "equity", "initial_requirement",
                         "maintenance_requirement", "excess", "margin_call"})
      if(s.contains(k))
      std::printf("  %-14s %s\n", k, num(s, k).c_str());
  } else if(a.cmd == "pnl") {
    for(const char *k : {"realized", "unrealized", "fees"}) std::printf("  %-14s %s\n", k, num(s, k).c_str());
    std::printf("  %-14s %s\n", "model_marks", s.value("model_marks", false) ? "yes (some marks are model prices)" : "no");
  } else {
    if(!s.contains("positions") || s["positions"].empty()) std::cout << "  no open positions\n";
    for(const auto &p : s["positions"])
      std::printf("  %-24s qty %6s  basis %12s  mark %9s (%s)  value %12s  unrealized %10s\n",
                  p.value("instrument", std::string()).c_str(), num(p, "qty").c_str(), num(p, "basis").c_str(),
                  num(p, "mark").c_str(), p.value("mark_source", std::string()).c_str(), num(p, "market_value").c_str(),
                  num(p, "unrealized").c_str());
  }
  return 0;
}

// The positions of a journal's last snapshot, with each one's market state from the store at `at`
bool book_at(ChainStore &store, const Recovered &rec, Timestamp at, double rate, std::vector<ModelPosition> &book,
             std::vector<MarketState> &states, std::vector<std::string> &skipped) {
  for(const std::string &inst : rec.ledger.open_instruments()) {
    ModelPosition mp;
    MarketState ms;
    ms.r = rate;
    mp.name = inst;
    mp.qty = static_cast<double>(rec.ledger.position(inst));
    if(inst.rfind("S:", 0) == 0) {
      auto u = store.underlying_at(inst.substr(2), at);
      if(!u) {
        skipped.push_back(inst + " (no price)");
        continue;
      }
      mp.stock = true;
      ms.spot = u->last / 10000.0;
    } else {
      auto occ = parse_occ(inst.substr(2));
      if(!occ) continue;
      Contract c = default_contract(*occ);
      auto u = store.underlying_at(c.underlying, at);
      auto q = store.quote_at(*occ, at);
      if(!u || !q || q->bid <= 0 || q->ask <= 0) {
        skipped.push_back(inst + " (no two-sided quote or spot)");
        continue;
      }
      mp.right = occ->right;
      mp.strike = occ->strike_milli / 1000.0;
      mp.multiplier = c.multiplier;
      ms.spot = u->last / 10000.0;
      ms.t = pricing::years_to_expiry(at, c);
      pricing::BsmInputs in{ms.spot, mp.strike, ms.t, rate, 0, 0, occ->right};
      pricing::IvResult iv = pricing::bsm_implied_vol((q->bid + q->ask) / 20000.0, in);
      if(iv.status != pricing::IvStatus::Ok) {
        skipped.push_back(inst + " (IV " + pricing::to_string(iv.status) + ")");
        continue;
      }
      ms.vol = iv.sigma;
    }
    book.push_back(mp);
    states.push_back(ms);
  }
  return true;
}

std::vector<double> num_list(const std::string &s) {
  std::vector<double> v;
  for(const std::string &x : split_list(s)) v.push_back(std::atof(x.c_str()));
  return v;
}

int cmd_surface(const Args &a) {
  if(!a.has("db") || a.pos.empty()) return fail("surface needs --db DIR TICKER");
  ChainStore store;
  std::string err;
  if(!store.open(a.get("db"), false, &err)) return fail(err);
  Timestamp at;
  if(!time_opt(a, "at", INT64_MAX, at)) return fail("bad --at");
  auto u = store.underlying_at(a.pos[0], at);
  if(!u) return fail("no price for " + a.pos[0]);
  std::vector<QuoteUpdate> qs;
  for(const MarketRecord &r : store.chain_at(a.pos[0], at)) qs.push_back(r.quote());
  Timestamp when = at == INT64_MAX ? u->ts : at;
  pricing::VolSurface vs = pricing::build_surface(a.pos[0], qs, u->last / 10000.0, when, std::atof(a.get("rate", "0.04").c_str()));
  std::printf("%s spot %s at %s ET\n", a.pos[0].c_str(), money_text(u->last).c_str(), eastern_iso(when).c_str());
  for(const auto &sm : vs.smiles) {
    std::printf("%s  t %.4f  forward %.2f\n", date_text(sm.expiry).c_str(), sm.t, sm.forward);
    for(const auto &p : sm.points) std::printf("    %c %9.2f  k %+.4f  iv %.4f\n", p.right, p.strike, p.k, p.iv);
  }
  std::string check = vs.calendar_check();
  std::printf("calendar check: %s\n", check.empty() ? "ok" : check.c_str());
  return 0;
}

int cmd_whatif(const Args &a, bool attribution) {
  if(!a.has("db") || !a.has("journal")) return fail(a.cmd + " needs --db DIR --journal FILE");
  ChainStore store;
  std::string err;
  if(!store.open(a.get("db"), false, &err)) return fail(err);
  Recovered rec;
  if(!recover_journal(a.get("journal"), rec, &err)) return fail(err);
  double rate = std::atof(a.get("rate", "0.04").c_str());
  std::vector<ModelPosition> book;
  std::vector<MarketState> st;
  std::vector<std::string> skipped;
  if(!attribution) {
    Timestamp at;
    if(!time_opt(a, "at", rec.last_ts, at)) return fail("bad --at");
    book_at(store, rec, at, rate, book, st, skipped);
    for(const auto &k : skipped) std::printf("skipped %s\n", k.c_str());
    auto spots = num_list(a.get("spot", "-10,-5,0,5,10")), vols = num_list(a.get("vol", "-5,0,5"));
    auto grid = what_if(book, st, spots, vols, std::atof(a.get("days", "0").c_str()));
    std::printf("%d positions, %s days forward; P&L by spot shift (rows) and vol shift (columns, points)\n%8s", (int)book.size(),
                a.get("days", "0").c_str(), "");
    for(double v : vols) std::printf(" %12.1f", v);
    std::printf("\n");
    for(std::size_t i = 0; i < spots.size(); i++) {
      std::printf("%+7.1f%%", spots[i]);
      for(std::size_t j = 0; j < vols.size(); j++) std::printf(" %12.2f", grid[i * vols.size() + j].pnl);
      std::printf("\n");
    }
    return 0;
  }
  Timestamp t0, t1;
  if(!parse_time(a.get("from"), t0) || !parse_time(a.get("to"), t1)) return fail("attribute needs --from TIME --to TIME");
  std::vector<ModelPosition> b1;
  std::vector<MarketState> s1;
  book_at(store, rec, t0, rate, book, st, skipped);
  book_at(store, rec, t1, rate, b1, s1, skipped);
  for(const auto &k : skipped) std::printf("skipped %s\n", k.c_str());
  Attribution total;
  std::printf("%-24s %10s %10s %10s %10s %10s %10s %10s\n", "position", "total", "delta", "gamma", "vega", "theta", "other", "residual");
  for(std::size_t i = 0; i < book.size(); i++) {
    std::size_t j = 0;
    while(j < b1.size() && b1[j].name != book[i].name) j++;
    if(j == b1.size()) continue;
    Attribution at = attribute(book[i], st[i], s1[j]);
    total += at;
    std::printf("%-24s %10.2f %10.2f %10.2f %10.2f %10.2f %10.2f %10.2f\n", book[i].name.c_str(), at.total, at.delta, at.gamma,
                at.vega, at.theta, at.rho + at.vanna + at.volga, at.residual);
  }
  std::printf("%-24s %10.2f %10.2f %10.2f %10.2f %10.2f %10.2f %10.2f\n", "total", total.total, total.delta, total.gamma,
              total.vega, total.theta, total.rho + total.vanna + total.volga, total.residual);
  return 0;
}

std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }

std::string load_prompt(const Args &a) {
  std::string path = a.get("prompt");
  if(path.empty()) {
    const char *repo = std::getenv("OOA_REPO");
    std::string base = repo && *repo ? repo : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/git/ooa_prod";
    path = base + "/cpp/prompts/options_plan.md";
  }
  std::ifstream in(path);
  if(!in) return default_options_prompt();
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// --max-quote-age-sec N (default 60, 0: off): the live commands' oldest quote to fill, mark or judge a stop on, and
// when the poller says a name's option quotes went stale; stock prices (OSA's minute bars) get 3 times as long
void live_quote_age(const Args &a, SessionConfig &cfg, AlpacaConfig &ac) {
  cfg.max_quote_age_sec = std::max(0, std::atoi(a.get("max-quote-age-sec", "60").c_str()));
  cfg.max_stock_age_sec = 3 * cfg.max_quote_age_sec;
  ac.stale_after_sec = cfg.max_quote_age_sec;
}

std::string read_file(const std::string &path) {
  std::ifstream in(path);
  std::stringstream ss;
  if(in) ss << in.rdbuf();
  return ss.str();
}

// The poller's part of the host's settings
void poll_settings(const HostSettings &h, AlpacaConfig &ac) {
  ac.feed = h.feed;
  ac.poll_seconds = h.poll_seconds;
  ac.strike_pct = h.strike_pct;
  ac.stale_after_sec = h.max_quote_age_sec;
  ac.request_poll_seconds = h.request_poll_seconds;
  ac.request_strike_pct = h.request_strike_pct;
}

int cmd_traders(const Args &a) {
  std::string sub = a.pos.empty() ? "" : a.pos[0];
  if(sub == "scoreboard") {
    if(!a.has("dir")) return fail("traders scoreboard needs --dir DIR");
    std::cout << format_scoreboard(scoreboard(a.get("dir")));
    return 0;
  }
  if(sub == "kill" || sub == "resume") {
    if(a.pos.size() < 2 || !a.has("dir")) return fail("traders " + sub + " NAME --dir DIR");
    std::string f = a.get("dir") + "/" + a.pos[1] + "/KILL";
    if(sub == "kill") {
      std::ofstream(f) << a.get("reason", "stopped by hand") << "\n";
      std::cout << a.pos[1] << ": killed (no runs, no new entries; open positions are still managed)\n";
    } else {
      std::remove(f.c_str());
      std::cout << a.pos[1] << ": resumed\n";
    }
    return 0;
  }
  if(sub != "run" && sub != "live") return fail("traders run|live|scoreboard|kill|resume");
  if(!a.has("config") || !a.has("out")) return fail("traders " + sub + " needs --config FILE --out DIR");
  std::vector<AiTraderConfig> traders;
  std::string err;
  if(!load_trader_configs(a.get("config"), traders, &err)) return fail(err);
  SessionConfig base;
  if(a.has("fees") && !base.fees.load(a.get("fees"), &err)) return fail(err);
  std::string prompt = load_prompt(a);
  if(sub == "run") {
    if(!a.has("data")) return fail("traders run needs --data csv:FILE|db:DIR|synthetic[:SEED]");
    std::string data = a.get("data");
    ChainStore store;
    if(data.rfind("db:", 0) == 0 && !store.open(data.substr(3), false, &err)) return fail(err);
    Timestamp until;
    if(!time_opt(a, "until", INT64_MAX, until)) return fail("bad --until");
    auto make = [&]() -> std::unique_ptr<MarketDataSource> {
      if(data.rfind("csv:", 0) == 0) return std::unique_ptr<MarketDataSource>(new CsvReplaySource(data.substr(4)));
      if(data.rfind("db:", 0) == 0) return std::unique_ptr<MarketDataSource>(new DbReplaySource(store));
      std::uint64_t seed = data.size() > 10 ? std::strtoull(data.c_str() + 10, nullptr, 10) : 1;
      return std::unique_ptr<MarketDataSource>(new SyntheticSource(synth_config(a, seed)));
    };
    auto res = run_traders_replay(traders, make, base, a.get("out"), prompt, until);
    int bad = 0;
    for(const auto &r : res) {
      std::cout << r.name << ": " << (r.ran ? "ran, " + std::to_string(r.events) + " events" : std::string("not run (disabled or no data)")) << "\n";
      for(const auto &v : r.violations) {
        std::cerr << "  invariant violation: " << v << "\n";
        bad++;
      }
    }
    std::cout << format_scoreboard(scoreboard(a.get("out")));
    return bad ? 2 : 0;
  }
  // live: one Alpaca poller fanned out to every enabled trader's session (each on its own thread)
  AlpacaConfig ac;
  std::set<std::string> unders;
  for(const auto &t : traders)
    if(t.enabled)
      for(const auto &u : t.underlyings) unders.insert(u);
  ac.underlyings.assign(unders.begin(), unders.end());
  ac.feed = a.get("feed", "opra");
  ac.poll_seconds = std::max(1, std::atoi(a.get("poll-seconds", "15").c_str()));
  ac.strike_pct = std::max(0.0, std::atof(a.get("strike-pct", "15").c_str()));   // 0: every strike
  ac.max_polls = std::atoi(a.get("polls", "0").c_str());
  if(!alpaca_keys_present(ac)) return fail("Alpaca keys are not set (APCA_API_KEY_ID / APCA_API_SECRET_KEY, or the alpaca record of OOA's keys database: ooa keys source)");
  live_quote_age(a, base, ac);
  AlpacaLiveSource src(ac, datareel_https_get(10), [] { return SimClock::system_wall(); });
  std::vector<const AiTraderConfig *> on;
  for(const auto &t : traders)
    if(t.enabled) on.push_back(&t);
  FanOut fan(src, on.size());
  std::vector<std::unique_ptr<std::ofstream>> journals;
  std::vector<std::unique_ptr<Session>> sessions;
  std::vector<std::unique_ptr<AiTrader>> bots;
  for(const AiTraderConfig *t : on) {
    std::string folder = a.get("out") + "/" + t->name;
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    journals.emplace_back(new std::ofstream(folder + "/journal.jsonl", std::ios::app));
    *journals.back() << std::unitbuf;
    SessionConfig cfg = base;
    cfg.live = true;
    cfg.starting_cash = t->starting_cash;
    cfg.account_type = t->account_type;
    sessions.emplace_back(new Session(cfg, *journals.back(), SimClock::system_wall()));
    bots.emplace_back(new AiTrader(*t, folder, prompt));
    bots.back()->attach(*sessions.back());
  }
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  int minutes = std::atoi(a.get("minutes", "0").c_str());
  std::thread watchdog([&] {
    auto end = std::chrono::steady_clock::now() + std::chrono::minutes(minutes > 0 ? minutes : 1000000);
    while(!g_stop && std::chrono::steady_clock::now() < end && !(ac.max_polls > 0 && src.polls() >= ac.max_polls))
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    src.stop();
  });
  src.start();
  fan.start();
  std::vector<std::thread> runs;
  for(std::size_t i = 0; i < sessions.size(); i++) runs.emplace_back([&, i] { sessions[i]->run(fan.queue(i)); });
  for(auto &t : runs) t.join();
  g_stop = true;
  watchdog.join();
  std::cout << "polls " << src.polls() << ", poll errors " << src.errors() << "\n" << format_scoreboard(scoreboard(a.get("out")));
  return 0;
}

// ---- model cores (cores.h): several AI trader cores in one host, added / removed / edited while it runs ----

std::atomic<bool> g_rescan{false};
void on_hup(int) { g_rescan = true; }

std::string cores_root(const Args &a) {
  if(a.has("root")) return a.get("root");
  const char *d = std::getenv("OOA_DATA");
  return std::string(d && *d ? d : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/ooa_data") + "/cores";
}

std::string presets_file(const Args &a) {
  if(a.has("presets")) return a.get("presets");
  const char *repo = std::getenv("OOA_REPO");
  std::string base = repo && *repo ? repo : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/git/ooa_prod";
  return base + "/automate/ooa_traders.example.json";
}

// The host's state (host.json) when its process is alive
nlohmann::json live_host(const std::string &root) {
  std::ifstream in(root + "/host.json");
  nlohmann::json h = nlohmann::json::parse(in, nullptr, false);
  if(!h.is_object() || h.value("state", "") != "running") return nlohmann::json();
  long pid = h.value("pid", 0L);
  if(pid <= 0 || !std::filesystem::exists("/proc/" + std::to_string(pid))) return nlohmann::json();
  return h;
}

int cores_host(const Args &a, const std::string &root) {
  std::filesystem::create_directories(root);
  // One host per root
  int lock_fd = ::open((root + "/host.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);   // never inherited
  if(lock_fd < 0 || ::flock(lock_fd, LOCK_EX | LOCK_NB) != 0) return fail("another cores host runs on " + root);
  SessionConfig base;
  std::string err;
  // The settings a person may change while it runs: the command line's, then <root>/host_settings.json over them
  HostSettings start;
  start.feed = a.get("feed", "opra");
  start.poll_seconds = std::max(1, std::atoi(a.get("poll-seconds", "15").c_str()));
  start.strike_pct = std::max(0.0, std::atof(a.get("strike-pct", "15").c_str()));   // 0: every strike
  start.max_quote_age_sec = std::max(0, std::atoi(a.get("max-quote-age-sec", "60").c_str()));
  start.fees = a.get("fees");
  start.prompt = a.get("prompt");
  start.rescan_sec = std::max(1, std::atoi(a.get("rescan-sec", "5").c_str()));
  start.snapshot_sec = std::max(0, std::atoi(a.get("snapshot-sec", "300").c_str()));
  start.request_poll_seconds = std::max(1, std::atoi(a.get("request-poll-seconds", "240").c_str()));
  start.request_strike_pct = std::max(0.0, std::atof(a.get("request-strike-pct", "0").c_str()));   // 0: every strike
  start.request_ttl_min = std::max(1, std::atoi(a.get("request-ttl-min", "45").c_str()));
  start.db_keep_days = std::max(1, std::atoi(a.get("db-keep-days", "90").c_str()));
  start.db_min_free_gb = std::max(0.0, std::atof(a.get("db-min-free-gb", "50").c_str()));
  HostSettings hs = start;
  const std::string hs_path = host_settings_path(root);
  std::string hs_text = read_file(hs_path), hs_note;   // the file as read last
  if(!hs_text.empty()) {
    hs_note = read_host_settings(nlohmann::json::parse(hs_text, nullptr, false), start, hs);
    if(!hs_note.empty()) hs_note = "host_settings.json refused, the start values are used: " + hs_note;
  }
  if(!hs.fees.empty() && !base.fees.load(hs.fees, &err)) return fail(err);
  auto prompt_of = [&](const HostSettings &h) { return h.prompt.empty() ? load_prompt(a) : read_file(h.prompt); };
  std::string prompt = prompt_of(hs);
  int minutes = std::atoi(a.get("minutes", "0").c_str());
  int pace_ms = std::max(0, std::atoi(a.get("pace-ms", "0").c_str()));
  std::atomic<Timestamp> last_ts{0};
  bool replay = a.has("data");
  ChainStore replay_store;
  std::unique_ptr<MarketDataSource> rsrc;
  std::unique_ptr<AlpacaLiveSource> live;
  AlpacaConfig ac;
  MarketRecord first;
  bool have_first = false;
  if(replay) {
    // A recorded or synthetic stream, for tests and demos (paced with --pace-ms)
    std::string data = a.get("data");
    if(data.rfind("csv:", 0) == 0) rsrc.reset(new CsvReplaySource(data.substr(4)));
    else if(data.rfind("synthetic", 0) == 0)
      rsrc.reset(new SyntheticSource(synth_config(a, data.size() > 10 ? std::strtoull(data.c_str() + 10, nullptr, 10) : 1)));
    else if(data.rfind("db:", 0) == 0) {   // a recorded day (the quote recorder's <data>/db/<YYYY-MM-DD>)
      if(!replay_store.open(data.substr(3), false, &err)) return fail(err);
      rsrc.reset(new DbReplaySource(replay_store));
    } else return fail("cores host --data csv:FILE|db:DIR|synthetic[:SEED]");
    have_first = rsrc->next(first);
    if(have_first) last_ts = first.ts;
  } else {
    base.live = true;
    base.max_quote_age_sec = hs.max_quote_age_sec;
    base.max_stock_age_sec = 3 * hs.max_quote_age_sec;   // as live_quote_age()
    poll_settings(hs, ac);
    ac.max_polls = std::atoi(a.get("polls", "0").c_str());
    if(!alpaca_keys_present(ac)) return fail("Alpaca keys are not set (APCA_API_KEY_ID / APCA_API_SECRET_KEY, or the alpaca record of OOA's keys database: ooa keys source)");
  }
  CoreHost host(root, base, prompt, [&]() -> Timestamp {
    if(replay) return last_ts.load() ? last_ts.load() : SimClock::system_wall();
    return SimClock::system_wall();
  });
  auto report = [](const std::vector<CoreHost::Change> &cs) {
    for(const auto &c : cs) std::cout << c.core << " " << c.action << (c.detail.empty() ? "" : ": " + c.detail) << "\n" << std::flush;
  };
  // A change of the host itself, said as a core's is
  auto host_change = [&](const std::string &action, const std::string &detail, const nlohmann::json &settings = nlohmann::json()) {
    CoreHost::Change c{"(host)", action, detail, settings};
    host.log(c);
    report({c});
  };
  if(!hs_note.empty()) host_change("refused", hs_note);
  report(host.rescan());
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  std::signal(SIGHUP, on_hup);
  std::atomic<bool> feed_done{false};
  std::thread feeder;
  // Open interest (Alpaca's snapshots have none) from OSA's daily option chain files, for the polled underlyings: at
  // the start, when the list changes and every 30 minutes. --osa-data DIR (default $OSA_DATA, else ~/osa_data).
  std::string osa_data = a.get("osa-data", std::getenv("OSA_DATA") ? std::getenv("OSA_DATA") : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/osa_data");
  // OOA on a node of its own (OOA_STANDALONE=1 or --standalone): open interest from its own option contract files
  // (automate/ooa_standalone_feeds.py oi, <data>/standalone/all_stocks/...), no OSA bar feed
  const char *sa_env = std::getenv("OOA_STANDALONE");
  bool standalone = a.has("standalone") || (sa_env && std::string(sa_env) == "1");
  if(standalone) osa_data = (std::filesystem::path(root).parent_path() / "standalone").string();
  auto next_oi = std::chrono::steady_clock::now();
  ActivityTracker activity;   // unusual options activity, written beside the shared feed (options_activity.h)
  // The live quote recorder (quote_recorder.h): --db DIR (default <data>/db; off: none), --db-keep-days 90,
  // --db-min-free-gb 50
  RecorderConfig rc;
  rc.dir = a.get("db", (std::filesystem::path(root).parent_path() / "db").string());
  rc.keep_days = hs.db_keep_days;
  rc.min_free_gb = hs.db_min_free_gb;
  std::unique_ptr<QuoteRecorder> recorder;
  if(!replay && rc.dir != "off") recorder.reset(new QuoteRecorder(rc));
  std::string recorder_note;
  std::string shared_dir = a.get("shared-feed", (std::filesystem::path(root).parent_path() / "feed" / "options").string());
  if(shared_dir == "off") shared_dir.clear();
  // What the poller follows: the running cores' underlyings first, then the names other programs ask the shared feed
  // for (<shared_dir>/requests/*.txt: one ticker a line, # comments; OSA's level map, market reader and news check),
  // at most kMaxPolled in all
  // (12/03/2026: a requested name that is not a core's own is polled on the slower request cycle,
  // --request-poll-seconds 240, with every strike, --request-strike-pct 0; a request file not rewritten for
  // --request-ttl-min 45 minutes is dropped, so a caller that stopped asking costs nothing)
  const std::size_t kMaxPolled = 80;
  std::set<std::string> requested;   // the last polled() call's requested names (not a core's own)
  std::vector<std::string> osa_watch_last;   // the names last written to OSA's extra_symbols.txt
  auto polled = [&]() {
    std::vector<std::string> u = host.underlyings();
    requested.clear();
    if(shared_dir.empty()) return u;
    std::error_code ec;
    std::vector<std::string> files;
    auto now_ft = std::filesystem::file_time_type::clock::now();
    for(const auto &e : std::filesystem::directory_iterator(std::filesystem::path(shared_dir) / "requests", ec)) {
      if(e.path().extension() != ".txt") continue;
      std::error_code tec;
      auto mt = std::filesystem::last_write_time(e.path(), tec);
      if(tec || now_ft - mt > std::chrono::minutes(hs.request_ttl_min)) continue;   // stale: the caller stopped asking
      files.push_back(e.path().string());
    }
    std::sort(files.begin(), files.end());
    for(const std::string &f : files) {
      std::ifstream in(f);
      std::string line;
      while(std::getline(in, line) && u.size() < kMaxPolled) {
        std::string t;
        for(char ch : line) {
          if(ch == '#') break;
          if(!std::isspace(static_cast<unsigned char>(ch))) t += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        bool ok = !t.empty() && t.size() <= 6 && std::isalpha(static_cast<unsigned char>(t[0]));
        for(char ch : t) ok = ok && (std::isalnum(static_cast<unsigned char>(ch)) || ch == '.');
        if(ok && std::find(u.begin(), u.end(), t) == u.end()) {
          u.push_back(t);
          requested.insert(t);
        }
      }
    }
    return u;
  };
  auto load_oi = [&](const std::vector<std::string> &u) {
    next_oi = std::chrono::steady_clock::now() + std::chrono::minutes(30);
    if(!live) return;
    std::map<std::string, std::int64_t> oi;
    int n = load_osa_chain_open_interest(osa_data, u, oi);
    live->set_open_interest(oi);
    std::cout << (standalone ? "open interest from its own option contract files: " : "open interest from OSA chains: ") << n << " of " << u.size() << " underlyings, " << oi.size() << " contracts\n" << std::flush;
  };
  if(replay) {
    feeder = std::thread([&] {
      MarketRecord r = first;
      bool ok = have_first;
      while(ok && !g_stop) {
        last_ts = r.ts;
        host.feed(r);
        if(pace_ms) std::this_thread::sleep_for(std::chrono::milliseconds(pace_ms));
        ok = rsrc->next(r);
      }
      feed_done = true;
    });
  } else {
    ac.underlyings = polled();
    // Underlying prices from OSA's live bar feed when it streams them (--osa-bars DIR, default <osa_data>/market/feed;
    // --osa-bars off polls Alpaca for every price)
    ac.osa_bars_dir = a.get("osa-bars", osa_data + "/market/feed");
    if(ac.osa_bars_dir == "off" || standalone) ac.osa_bars_dir.clear();
    // The shared options feed for OSA (--shared-feed DIR, default <data>/feed/options; off: none)
    ac.shared_dir = shared_dir;
    live.reset(new AlpacaLiveSource(ac, datareel_https_get(10), [] { return SimClock::system_wall(); }));
    live->set_requested(requested);
    load_oi(ac.underlyings);
    live->start();
    feeder = std::thread([&] {
      MarketRecord r;
      while(live->next(r)) {
        if(!shared_dir.empty() && !r.far) activity.observe(r);   // unusual options activity for OSA
        if(recorder) recorder->observe(r);
        host.feed(r);
      }
      feed_done = true;
    });
  }
  std::cout << "cores host on " << root << " (pid " << ::getpid() << "): rescans every " << hs.rescan_sec
            << "s, SIGHUP rescans now, SIGINT / SIGTERM stops\n" << std::flush;
  auto end = std::chrono::steady_clock::now() + std::chrono::minutes(minutes > 0 ? minutes : 100000000);
  auto next_scan = std::chrono::steady_clock::now() + std::chrono::seconds(hs.rescan_sec);
  // Live: a snapshot of every core's books every --snapshot-sec (default 300, the website's publish interval; 0: off),
  // so the site's account, positions and equity follow the day, not only the last close (12/04/2026)
  auto next_snapshot = std::chrono::steady_clock::now() + std::chrono::seconds(hs.snapshot_sec);
  // host_settings.json when it changed: checked whole, then applied between two polls and between the cores' decisions
  auto change_settings = [&] {
    std::string now_text = read_file(hs_path), now_prompt;
    if(now_text == hs_text) {
      now_prompt = prompt_of(hs);   // the instructions' own file may have been edited
      if(!now_prompt.empty() && now_prompt != prompt) {
        prompt = now_prompt;
        host.set_shared(base, prompt);
        host_change("updated", "the AI instructions file changed: used from each core's next run");
      }
      return;
    }
    hs_text = now_text;
    HostSettings next;
    const nlohmann::json j = now_text.empty() ? nlohmann::json::object() : nlohmann::json::parse(now_text, nullptr, false);
    std::string bad = read_host_settings(j, start, next);
    if(bad.empty()) bad = host_settings_refusal(hs, next, j);
    SessionConfig b = base;
    if(bad.empty()) {
      b.fees = FeeSchedule();
      if(!next.fees.empty()) b.fees.load(next.fees, &bad);
      now_prompt = prompt_of(next);
      if(bad.empty() && now_prompt.empty()) bad = "the AI instructions file is empty";
    }
    if(!bad.empty()) {
      host_change("refused", "host_settings.json: " + bad + "; the host runs on with its settings");
      return;
    }
    const nlohmann::json diff = manifest_diff(host_settings_json(hs), host_settings_json(next));
    if(diff.empty()) return;
    const bool looser = hs.max_quote_age_sec > 0 && (next.max_quote_age_sec == 0 || next.max_quote_age_sec > hs.max_quote_age_sec);
    if(live) {
      b.max_quote_age_sec = next.max_quote_age_sec;
      b.max_stock_age_sec = 3 * next.max_quote_age_sec;
      AlpacaConfig p;
      poll_settings(next, p);
      live->set_poll_settings(p);
    }
    if(recorder) recorder->set_keep(next.db_keep_days, next.db_min_free_gb);
    hs = next;
    base = b;
    prompt = now_prompt;
    host.set_shared(base, prompt);
    std::string t;
    for(const auto &c : diff) t += (t.empty() ? "" : "; ") + c["key"].get<std::string>() + " " + c["before"].dump() + " -> " + c["after"].dump();
    host_change("updated", (looser ? "LOOSER quote age limit; " : "") + t, diff);
  };
  // ooa cores reload-keys: every key the host uses is read again and tested; the one in use stays when the test fails
  auto reload_keys = [&] {
    const HttpGet get = datareel_https_get(10);
    if(live) {
      std::string w1, w2, bad;
      std::string k = keys::read_again(ac.key_env, &w1), v = keys::read_again(ac.secret_env, &w2);
      if(k.empty() || v.empty()) bad = k.empty() ? w1 : w2;
      else bad = alpaca_key_error(k, v, get);
      if(bad.empty()) {
        const bool same = k == keys::secret(ac.key_env) && v == keys::secret(ac.secret_env);
        keys::set_key(ac.key_env, k);
        keys::set_key(ac.secret_env, v);
        live->set_keys(k, v);
        host_change("keys", same ? "the Alpaca key was read again: the same one, it works" : "a new Alpaca key works and is used from the next poll");
      } else {
        host_change("refused", "the new Alpaca key is not used, the old one stays: " + bad);
      }
      sys::wipe(k);
      sys::wipe(v);
    }
    std::set<std::string> names;
    for(const CoreInfo &c : list_cores(root)) {
      if(!c.enabled || c.removed || !c.error.empty()) continue;
      const ModelConfig &m = c.cfg.model;
      if(m.backend == "api" || (m.backend == "claude_code" && m.auth == "api_key")) names.insert(m.key_env.empty() || m.backend == "claude_code" ? "ANTHROPIC_API_KEY" : m.key_env);
      else if(m.backend == "command" && !m.key_env.empty()) names.insert(m.key_env);
    }
    for(const std::string &n : names) {
      std::string bad, k = keys::read_again(n, &bad), body, why;
      bool tested = false;
      if(!k.empty() && n == "ANTHROPIC_API_KEY") {   // the model list: read only and free
        tested = true;
        const int code = get("https://api.anthropic.com/v1/models?limit=1", {{"x-api-key", k}, {"anthropic-version", "2023-06-01"}}, body, why);
        if(code != 200) bad = code ? "the AI service answered HTTP " + std::to_string(code) : "no answer from the AI service";
      }
      if(!k.empty() && bad.empty()) {
        keys::set_key(n, k);
        host_change("keys", n + " was read again" + (tested ? ", works" : " (it has no test)") + " and is used from the next run");
      } else {
        host_change("refused", "the new " + n + " is not used, the old one stays: " + bad);
      }
      sys::wipe(k);
    }
  };
  std::error_code rk_ec;
  std::filesystem::remove(root + "/RELOAD_KEYS", rk_ec);   // asked of an earlier host: this one just read them
  std::size_t snapshots_due = 0;   // cores busy in a model run at the last snapshot: written when the run ends
  while(!g_stop && !feed_done && std::chrono::steady_clock::now() < end) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if(live)
      for(const std::string &t : live->take_notices()) std::cout << t << "\n" << std::flush;
    if(live && hs.snapshot_sec > 0 && std::chrono::steady_clock::now() >= next_snapshot) {
      next_snapshot = std::chrono::steady_clock::now() + std::chrono::seconds(hs.snapshot_sec);
      snapshots_due = host.snapshot_all();
    } else if(snapshots_due) {
      snapshots_due = host.snapshot_due();
    }
    if(g_rescan || std::chrono::steady_clock::now() >= next_scan) {
      g_rescan = false;
      change_settings();
      if(std::filesystem::remove(root + "/RELOAD_KEYS", rk_ec)) reload_keys();
      next_scan = std::chrono::steady_clock::now() + std::chrono::seconds(hs.rescan_sec);
      report(host.rescan());
      if(live && !shared_dir.empty()) activity.write(shared_dir, SimClock::system_wall());
      if(live) live->set_keep_strikes(host.held_strikes(ac.max_days));   // open legs keep their quotes outside the strike window
      if(recorder) {
        recorder->flush(SimClock::system_wall(), host.held_contracts());
        if(recorder->last_note() != recorder_note) {
          recorder_note = recorder->last_note();
          if(!recorder_note.empty()) std::cout << "quote recorder: " << recorder_note << "\n" << std::flush;
        }
      }
      if(live) {
        live->set_far(host.far_ranges(ac.max_days));
        std::vector<std::string> own = host.underlyings();   // OSA's feed follows the cores' names (12/06/2026)
        if(own != osa_watch_last) {
          if(publish_osa_watch(own)) std::cout << "OSA watch list: " << nlohmann::json(own).dump() << "\n" << std::flush;
          osa_watch_last = own;
        }
        std::vector<std::string> u = polled();
        live->set_requested(requested);
        if(u != live->underlyings() || std::chrono::steady_clock::now() >= next_oi) {
          if(u != live->underlyings()) {
            live->set_underlyings(u);
            std::cout << "polling " << (u.empty() ? std::string("nothing") : nlohmann::json(u).dump()) << "\n" << std::flush;
          }
          load_oi(u);
        }
      }
    }
  }
  g_stop = true;
  if(live) live->stop();
  feeder.join();
  host.stop_all();
  host.write_status("stopped");
  if(live) std::cout << "polls " << live->polls() << ", poll errors " << live->errors() << ", underlying prices from OSA's feed "
                    << live->prices_from_osa() << ", calls: stock " << live->stock_calls() << ", option pages "
                    << live->option_calls() << (live->far_calls() ? ", far chain pages " + std::to_string(live->far_calls()) : std::string()) << ", requested names skipped (slow cycle) " << live->skipped_requested() << "\n";
  if(recorder) std::cout << "quote recorder: " << recorder->rows_written() << " rows in " << rc.dir << "\n";
  std::cout << format_scoreboard(scoreboard(root));
  ::close(lock_fd);
  return 0;
}

int cmd_cores(const Args &a) {
  std::string sub = a.pos.empty() ? "list" : a.pos[0];
  std::string root = cores_root(a);
  std::string name = a.pos.size() > 1 ? a.pos[1] : "";
  std::string err;
  if(sub == "list" || sub == "status") {
    nlohmann::json h = live_host(root);
    std::set<std::string> run, draining;
    if(h.is_object())
      for(const auto &c : h["cores"]) {
        run.insert(c.value("name", ""));
        if(c.value("draining", false)) draining.insert(c.value("name", ""));
      }
    std::vector<CoreInfo> cs = list_cores(root);
    std::printf("%-22s %-10s %-8s %-8s %-12s %-24s %s\n", "core", "role", "enabled", "running", "backend", "model", "underlyings");
    for(const CoreInfo &c : cs) {
      std::string u;
      for(const auto &s : c.cfg.underlyings) u += (u.empty() ? "" : ",") + s;
      std::printf("%-22s %-10s %-8s %-8s %-12s %-24s %s%s\n", c.name.c_str(), c.role.c_str(),
                  c.removed ? "removing" : c.enabled ? "yes" : "no",
                  draining.count(c.name) ? "draining" : run.count(c.name) ? "yes" : "no", c.cfg.model.backend.c_str(),
                  (c.cfg.model.model.empty() ? c.cfg.model.style : c.cfg.model.model).c_str(), u.c_str(),
                  c.error.empty() ? "" : ("  ERROR: " + c.error).c_str());
    }
    if(cs.empty()) std::cout << "(no cores in " << root << ": ooa cores add NAME --preset P)\n";
    std::cout << "host: " << (h.is_object() ? "running, pid " + std::to_string(h.value("pid", 0L)) : std::string("not running")) << "\n";
    return 0;
  }
  if(sub == "presets") {
    for(const auto &p : preset_names(presets_file(a))) std::cout << p << "\n";
    return 0;
  }
  if(sub == "show") {
    CoreInfo c;
    if(!read_core(root, name, c, &err)) return fail(err);
    std::cout << "# " << c.folder << "/core.json (" << c.role << ")\n" << c.manifest_text;
    return 0;
  }
  if(sub == "add") {
    nlohmann::json m;
    if(a.has("file")) {
      std::ifstream in(a.get("file"));
      m = nlohmann::json::parse(in, nullptr, false);
      if(!m.is_object()) return fail(a.get("file") + ": not a JSON object");
      if(m.contains("traders")) return fail(a.get("file") + ": one trader entry, not a traders file (use --preset)");
    } else if(!load_preset(presets_file(a), a.get("preset", name), m, &err)) {
      return fail(err + " (ooa cores presets lists them; or --file core.json)");
    }
    if(a.has("underlyings")) m["underlyings"] = split_list(a.get("underlyings"));
    if(a.has("description")) m["description"] = a.get("description");
    if(a.has("cash")) m["starting_cash"] = a.get("cash");
    m["enabled"] = !a.has("disabled");
    if(!core_add(root, name, m, &err)) return fail(err);
    std::cout << name << ": added (" << (production_core(root) == name ? "production" : "candidate")
              << (a.has("disabled") ? ", disabled" : "") << "); a running host starts it at its next rescan\n";
    return 0;
  }
  if(sub == "enable" || sub == "disable") {
    if(!core_set_enabled(root, name, sub == "enable", &err)) return fail(err);
    std::cout << name << ": " << sub << "d; a running host " << (sub == "enable" ? "starts" : "stops") << " it at its next rescan"
              << (sub == "disable" ? " (one that holds a position first manages it to its exit, with no new entries)" : "") << "\n";
    return 0;
  }
  if(sub == "set") {   // ooa cores set NAME key=value ... : checked, then written; a running host applies it
    std::vector<std::pair<std::string, std::string>> kv;
    for(std::size_t i = 2; i < a.pos.size(); i++) {
      const auto eq = a.pos[i].find('=');
      if(eq == std::string::npos || eq == 0) return fail("cores set NAME key=value ... (limits.max_open_contracts=20, flat_by=15:45, underlyings='[\"SPY\"]', key=null deletes)");
      kv.push_back({a.pos[i].substr(0, eq), a.pos[i].substr(eq + 1)});
    }
    if(kv.empty()) return fail("cores set NAME key=value ...");
    nlohmann::json done;
    if(!core_set(root, name, kv, a.has("allow-looser"), &done, &err)) return fail(err);
    for(const auto &c : done) std::cout << name << " " << c["key"].get<std::string>() << ": " << c["before"].dump() << " -> " << c["after"].dump() << "\n";
    std::cout << (done.empty() ? "nothing to change\n" : "written; a running host applies it between two decisions (root/changes.jsonl)\n");
    return 0;
  }
  if(sub == "host-set" || sub == "host-show") {   // the host's own settings (host_settings.h)
    if(sub == "host-set") {
      std::vector<std::pair<std::string, std::string>> kv;
      for(std::size_t i = 1; i < a.pos.size(); i++) {
        const auto eq = a.pos[i].find('=');
        if(eq == std::string::npos || eq == 0) return fail("cores host-set key=value ... (ooa cores host-show lists them; key=null takes one out)");
        kv.push_back({a.pos[i].substr(0, eq), a.pos[i].substr(eq + 1)});
      }
      if(kv.empty()) return fail("cores host-set key=value ...");
      if(!host_settings_set(root, kv, a.has("allow-looser"), nullptr, &err)) return fail(err);
      std::cout << "written; a running host applies it at its next rescan (host.log, changes.jsonl)\n";
    }
    HostSettings h;
    const std::string t = read_file(host_settings_path(root));
    const std::string bad = t.empty() ? "" : read_host_settings(nlohmann::json::parse(t, nullptr, false), HostSettings(), h);
    if(!bad.empty()) return fail(host_settings_path(root) + ": " + bad);
    std::cout << host_settings_json(h).dump(2) << "\n" << (t.empty() ? "(no host_settings.json: the defaults)\n" : "");
    return 0;
  }
  if(sub == "reload-keys") {
    if(!live_host(root).is_object()) return fail("no cores host runs on " + root + " (it reads its keys when it starts)");
    std::ofstream(root + "/RELOAD_KEYS") << "1\n";
    std::cout << "asked: the host reads its keys again and tests them at its next rescan; the result is in " << root << "/host.log\n";
    return 0;
  }
  if(sub == "check") {   // ooa cores check [NAME] [--file core.json]: read only
    int bad = 0;
    auto one = [&](const std::string &n, const nlohmann::json &m) {
      const std::string e = check_core_manifest(m);
      std::cout << n << ": " << (e.empty() ? "ok" : e);
      if(e.empty())
        for(const std::string &u : unknown_core_settings(m)) std::cout << "; not a setting: " << u;
      std::cout << "\n";
      bad += !e.empty();
    };
    if(a.has("file")) {
      std::ifstream in(a.get("file"));
      one(a.get("file"), nlohmann::json::parse(in, nullptr, false));
    } else {
      for(const CoreInfo &c : list_cores(root))
        if(name.empty() || c.name == name) one(c.name, nlohmann::json::parse(c.manifest_text, nullptr, false));
    }
    return bad ? 1 : 0;
  }
  if(sub == "remove") {
    if(!core_remove(root, name, &err)) return fail(err);
    if(live_host(root).is_object()) {
      std::cout << name << ": removed; the running host manages what it still holds to its exit (no new entries), then stops it and moves it to "
                << root << "/_removed\n";
      return 0;
    }
    std::string to;
    if(!core_move_removed(root, name, &to, &err)) return fail(err);
    std::cout << name << ": removed (moved to " << to << ")\n";
    return 0;
  }
  if(sub == "promote") {
    if(!core_promote(root, name, &err)) return fail(err);
    std::cout << name << ": production\n";
    return 0;
  }
  if(sub == "scoreboard") {
    std::map<std::string, std::string> roles;
    for(const CoreInfo &c : list_cores(root)) roles[c.name] = c.role;
    std::cout << "production: " << (production_core(root).empty() ? std::string("none") : production_core(root)) << "\n"
              << format_scoreboard(scoreboard(root));
    return 0;
  }
  if(sub == "site") {
    // The website export of the production core (docs/website.md): --out DIR (default ROOT/../website)
    std::string out = a.get("out", (std::filesystem::path(root).parent_path() / "website").string());
    SiteExportOptions opt;
    if(a.has("max-trades")) opt.max_trades = std::max(1, std::atoi(a.get("max-trades").c_str()));
    if(a.has("max-runs")) opt.max_runs = std::max(1, std::atoi(a.get("max-runs").c_str()));
    if(!write_site_export(root, out, opt, &err)) return fail(err);
    std::cout << "wrote " << out << "/ooa_site.json (production: "
              << (production_core(root).empty() ? std::string("none") : production_core(root)) << ") and " << out
              << "/ooa_site_ai.json (AI trader: " << (public_ai_core(root).empty() ? std::string("none") : public_ai_core(root)) << ")\n";
    return 0;
  }
  if(sub == "admin") {
    // The private admin export (docs/website.md): --out DIR (default ROOT/../website/admin), --data DIR (default ROOT/..)
    std::string data = a.get("data", std::filesystem::path(root).parent_path().string());
    std::string out = a.get("out", (std::filesystem::path(root).parent_path() / "website" / "admin").string());
    if(!write_admin_export(root, data, out, &err)) return fail(err);
    std::cout << "wrote " << out << "/ooa_admin.json\n";
    return 0;
  }
  if(sub == "host") return cores_host(a, root);
  return fail("cores list|show|presets|add|set|check|enable|disable|remove|promote|host-show|host-set|reload-keys|scoreboard|site|admin|host [--root DIR]");
}

int cmd_recover(const Args &a) {
  if(!a.has("journal")) return fail("recover needs --journal FILE");
  Recovered r;
  std::string err;
  if(!recover_journal(a.get("journal"), r, &err)) return fail(err);
  std::cout << r.check_json().dump() << "\n";
  std::cout << "cash " << money_text(r.ledger.cash()) << ", positions " << r.ledger.open_instruments().size()
            << ", working orders " << r.working.size() << ", realized " << money_text(r.ledger.realized_pnl()) << "\n";
  return r.ok() ? 0 : 3;
}

int cmd_live(const Args &a) {
  if(!a.has("underlyings") || !a.has("journal")) return fail("live needs --underlyings T1,T2 --journal FILE");
  AlpacaConfig ac;
  ac.underlyings = split_list(a.get("underlyings"));
  ac.feed = a.get("feed", "indicative");
  ac.poll_seconds = std::max(1, std::atoi(a.get("poll-seconds", "15").c_str()));
  ac.strike_pct = std::max(0.0, std::atof(a.get("strike-pct", "15").c_str()));   // 0: every strike
  ac.max_polls = std::atoi(a.get("polls", "0").c_str());
  if(!alpaca_keys_present(ac)) return fail("Alpaca keys are not set (APCA_API_KEY_ID / APCA_API_SECRET_KEY, or the alpaca record of OOA's keys database: ooa keys source)");
  SessionConfig cfg;
  cfg.live = true;
  live_quote_age(a, cfg, ac);
  std::string err;
  if(a.has("cash") && !parse_money(a.get("cash"), cfg.starting_cash)) return fail("bad --cash");
  if(a.has("fees") && !cfg.fees.load(a.get("fees"), &err)) return fail(err);
  cfg.account_type = a.get("account", "cash");
  Recovered rec;
  bool resume = a.has("resume") && std::ifstream(a.get("journal")).good();
  if(resume && !recover_journal(a.get("journal"), rec, &err)) return fail(err);
  if(resume && !rec.ok()) {
    std::cerr << "ooa: recovery check failed: " << rec.check_json().dump() << "\n";
    return 3;
  }
  std::ofstream journal(a.get("journal"), resume ? std::ios::app : std::ios::trunc);
  if(!journal) return fail("cannot write " + a.get("journal"));
  journal << std::unitbuf;   // every line reaches the file at once (restart recovery reads it)
  Session s(cfg, journal, SimClock::system_wall());
  if(resume) s.restore(rec.ledger, rec.working, rec.next_order_id, rec.check_json());

  AlpacaLiveSource src(ac, datareel_https_get(10), [] { return SimClock::system_wall(); });
  if(a.has("oi")) {
    std::map<std::string, std::int64_t> oi;
    if(!load_open_interest(a.get("oi"), oi, &err)) return fail(err);
    src.set_open_interest(oi);
  }
  std::ofstream record;
  if(a.has("record")) {
    record.open(a.get("record"), std::ios::app);
    if(!record) return fail("cannot write " + a.get("record"));
    record << "# live Alpaca snapshots (" << ac.feed << "), recorded for replay\n" << csv_header() << "\n";
    src.set_recorder([&record](const MarketRecord &r) { record << r.csv() << "\n"; });
  }
  std::unique_ptr<ApiServer> api;
  if(a.has("api-port")) {
    api.reset(new ApiServer(s, a.get("web")));
    if(api->start(std::atoi(a.get("api-port").c_str())) != 0) return fail(api->error());
    std::cout << "API on http://127.0.0.1:" << api->port() << "/\n" << std::flush;
  }
  // --smoke: one virtual round trip on a near-the-money call of the first underlying
  int smoke_stage = a.has("smoke") ? 0 : -1;
  std::uint64_t smoke_buy = 0;
  OccSymbol smoke_contract;
  s.set_hook([&](Session &ss, const Event &e, Timestamp) {
    if(smoke_stage < 0 || e.type() != EventType::Quote) return;
    if(smoke_stage == 0) {
      Price spot = 0;
      if(!ss.spot(ac.underlyings[0], spot)) return;
      const QuoteUpdate *best = nullptr;
      std::vector<QuoteUpdate> qs = ss.quotes_of(ac.underlyings[0]);
      if(src.polls() < 2 || qs.size() < 20) return;   // the first poll's whole chain is in
      Date today = utc_to_eastern_date(ss.now());
      for(const QuoteUpdate &q : qs) {
        // A call with a two-sided quote, not expiring today (early closes are not modeled)
        if(q.contract.right != OptionRight::Call || q.bid <= 0 || q.ask <= 0 || !(today < q.contract.expiry)) continue;
        if(!best || q.contract.expiry < best->contract.expiry ||
           (q.contract.expiry == best->contract.expiry &&
            std::llabs(q.contract.strike_milli * 10 - spot) < std::llabs(best->contract.strike_milli * 10 - spot)))
          best = &q;
      }
      if(!best) return;
      smoke_contract = best->contract;
      OrderSubmit o;
      o.intent = "BTO";
      o.contract = smoke_contract;
      o.quantity = 1;
      o.tag = "smoke";
      o.decision = {{"smoke", "live check"}};
      smoke_buy = ss.submit(o);
      smoke_stage = 1;
    } else if(smoke_stage == 1 && e.ts > 0) {
      const Order *b = ss.order(smoke_buy);
      if(!b || b->state == OrderState::Rejected) {
        smoke_stage = 3;
        return;
      }
      if(b->state != OrderState::Filled || std::get<QuoteUpdate>(e.payload).contract != smoke_contract) return;
      if(src.polls() < 3) return;   // sell on a later poll
      OrderSubmit o;
      o.intent = "STC";
      o.contract = smoke_contract;
      o.quantity = 1;
      o.tag = "smoke";
      o.decision = {{"smoke", "live check"}};
      ss.submit(o);
      smoke_stage = 2;
    }
  });
  std::unique_ptr<Strategy> strat = make_strategy(a.get("strategy"));
  if(a.has("strategy") && !strat) return fail("unknown --strategy " + a.get("strategy"));
  if(strat && a.has("smoke")) return fail("--strategy and --smoke cannot be combined");
  if(strat) attach_strategy(s, *strat);
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  int minutes = std::atoi(a.get("minutes", "0").c_str());
  std::thread watchdog([&] {
    auto end = std::chrono::steady_clock::now() + std::chrono::minutes(minutes > 0 ? minutes : 1000000);
    while(!g_stop && std::chrono::steady_clock::now() < end && !(ac.max_polls > 0 && src.polls() >= ac.max_polls))
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    src.stop();
  });
  src.start();
  if(!src.error().empty()) {
    g_stop = true;
    watchdog.join();
    return fail(src.error());
  }
  s.run(src);
  g_stop = true;
  watchdog.join();
  if(api) api->stop();
  AccountSummary acc;
  {
    std::lock_guard<std::mutex> g(s.mutex());
    acc = s.account();
  }
  std::cout << "polls " << src.polls() << ", poll errors " << src.errors() << ", events " << s.events_run() << ", orders "
            << s.orders().size() << ", cash " << money_text(acc.cash) << ", equity " << money_text(acc.equity)
            << ", realized " << money_text(acc.realized) << "\n";
  if(src.errors()) std::cout << "last poll error: " << src.last_error() << "\n";
  return s.violations().empty() ? 0 : 2;
}

}  // namespace

int main(int argc, char **argv) {
  Args a = parse_args(argc, argv);
  keys::allow_password_prompt(true);   // a person at a terminal may unlock OOA's keys database (key_source.h)
  if(a.cmd == "keys") return keys_command(argc, argv);
  if(a.cmd == "synth") return cmd_synth(a);
  if(a.cmd == "import") return cmd_import(a);
  if(a.cmd == "db") return cmd_db(a);
  if(a.cmd == "clock") return cmd_clock(a);
  if(a.cmd == "quote") return cmd_quote(a, false);
  if(a.cmd == "chain") return cmd_quote(a, true);
  if(a.cmd == "order") return cmd_order(a);
  if(a.cmd == "run") return cmd_run(a);
  if(a.cmd == "account" || a.cmd == "positions" || a.cmd == "pnl") return cmd_view(a);
  if(a.cmd == "recover") return cmd_recover(a);
  if(a.cmd == "traders") return cmd_traders(a);
  if(a.cmd == "cores") return cmd_cores(a);
  if(a.cmd == "surface") return cmd_surface(a);
  if(a.cmd == "whatif") return cmd_whatif(a, false);
  if(a.cmd == "attribute") return cmd_whatif(a, true);
  if(a.cmd == "live") return cmd_live(a);
  if(a.cmd == "report") {
    if(!a.has("journal")) return fail("report needs --journal FILE");
    RunReport r;
    std::string err;
    if(!build_report(a.get("journal"), r, &err)) return fail(err);
    std::cout << format_report(r);
    return 0;
  }
  return usage();
}
