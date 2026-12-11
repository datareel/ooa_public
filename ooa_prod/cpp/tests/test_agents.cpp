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
// Phase 7: the AI options traders, offline. The risk gate (every limit), the stub model's plans, a whole trader run
// with its decision records (decisions.jsonl and each order's decision in the journal), the kill switch, the daily
// AI cost cap and the command backend (a fake agent script: its key in its environment only), the scoreboard.
// ----------------------------------------------------------- //
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "ai_trader.h"
#include "cores.h"
#include "recovery.h"
#include "site_export.h"
#include "oi_import.h"
#include "osa_signals.h"
#include "rules_model.h"
#include "scenario.h"
#include "scoreboard.h"
#include "test_main.h"
#include "trader_runner.h"

using namespace scen;
namespace fs = std::filesystem;
using J = nlohmann::json;

namespace {

struct TempDir {
  fs::path dir;
  explicit TempDir(const char *name) {
    const char *t = std::getenv("TMPDIR");
    dir = fs::path(t && *t ? t : "/tmp") / (std::string(name) + "_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

std::string slurp(const fs::path &p) {
  std::ifstream in(p);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

const char *C100 = "XYZ261218C00100000";
const char *C105 = "XYZ261218C00105000";
const char *P95 = "XYZ261218P00095000";
const char *P90 = "XYZ261218P00090000";

// A margin session with quotes for the four contracts (OI 1000, volume 500)
std::vector<MarketRecord> base_quotes(const char *t = "2026-12-14T10:00:00", std::int64_t oi = 1000, std::int64_t vol = 500) {
  return {und(t, "XYZ", "100"), opt(t, C100, "2.00", "2.10", 50, 50, oi, vol), opt(t, C105, "0.80", "0.90", 50, 50, oi, vol),
          opt(t, P95, "1.00", "1.10", 50, 50, oi, vol), opt(t, P90, "0.40", "0.45", 50, 50, oi, vol)};
}

OrderSubmit combo(std::vector<OrderLegSpec> legs, std::int64_t qty) {
  OrderSubmit o;
  o.intent = "COMBO";
  o.legs = std::move(legs);
  o.contract = o.legs.front().contract;
  o.quantity = qty;
  return o;
}
OccSymbol occ(const char *s) { return *parse_occ(s); }

}  // namespace

TEST(risk_gate_limits) {
  std::ostringstream j;
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  Session s(cfg, j, et("2026-12-14T09:30:00"));
  VectorSource src(base_quotes());
  s.run(src, et("2026-12-14T11:00:00"));
  RiskLimits lim;
  lim.max_contracts_per_order = 4;
  lim.max_open_contracts = 6;
  TraderDay day{"2026-12-14", s.account().equity};
  OrderSubmit spread = combo({{occ(C100), "BTO", 1}, {occ(C105), "STO", 1}}, 2);   // 4 contracts
  CHECK_EQ(risk_check(lim, spread, s, day), std::string(""));
  spread.quantity = 3;   // 6 contracts > 4 per order
  CHECK(risk_check(lim, spread, s, day).find("max_contracts_per_order: 6 > 4") == 0);
  // Naked short refused; covered by a long of the same type passes; allowed when configured
  OrderSubmit naked = order("STO", P95, 1);
  CHECK(risk_check(lim, naked, s, day).find("naked short XYZ261218P00095000") == 0);
  OrderSubmit put_spread = combo({{occ(P95), "STO", 1}, {occ(P90), "BTO", 1}}, 1);
  CHECK_EQ(risk_check(lim, put_spread, s, day), std::string(""));
  RiskLimits loose = lim;
  loose.allow_naked_shorts = true;
  CHECK_EQ(risk_check(loose, naked, s, day), std::string(""));
  // A short call "covered" by a long call expiring earlier is still naked
  OrderSubmit bad_cal = combo({{occ(C100), "STO", 1}, {occ("XYZ261211C00105000"), "BTO", 1}}, 1);
  CHECK(risk_check(lim, bad_cal, s, day).find("naked short") == 0);
  // Daily loss: the day started 3000 higher
  TraderDay worse{"2026-12-14", s.account().equity + usd("3000")};
  CHECK(risk_check(lim, order("BTO", C100, 1), s, worse).find("max_daily_loss") == 0);
  // Margin use: a tight cap refuses the put spread (500 requirement on 100,000 equity = 0.5%)
  RiskLimits tight = lim;
  tight.max_margin_pct = 0.1;
  CHECK(risk_check(tight, put_spread, s, day).find("max_margin_pct") == 0);
  // Max open contracts after positions
  s.submit_now(order("BTO", C100, 5));
  CHECK(risk_check(lim, order("BTO", C100, 2), s, day).find("max_open_contracts: 7 > 6") == 0);
  CHECK(s.violations().empty());
}

// Shares cover short calls only once (12/09/2026 release review): with 100 shares and one short call already held,
// a second short call is naked; a long call held covers a short call of the same expiry or earlier
TEST(risk_gate_shares_cover_once) {
  std::ostringstream j;
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  Session s(cfg, j, et("2026-12-14T09:30:00"));
  VectorSource src(base_quotes());
  s.run(src, et("2026-12-14T11:00:00"));
  RiskLimits lim;
  lim.max_open_contracts = 50;
  TraderDay day{"2026-12-14", s.account().equity};
  OrderSubmit shares;
  shares.stock = "XYZ";
  shares.intent = "BTO";
  shares.quantity = 100;
  CHECK(s.order(s.submit_now(shares))->state == OrderState::Filled);
  CHECK_EQ(risk_check(lim, order("STO", C105, 1), s, day), std::string(""));   // covered by the shares
  CHECK(risk_check(lim, order("STO", C105, 2), s, day).find("naked short") == 0);   // 100 shares cover one
  CHECK(s.order(s.submit_now(order("STO", C105, 1)))->state == OrderState::Filled);
  CHECK(risk_check(lim, order("STO", C100, 1), s, day).find("naked short XYZ261218C00100000") == 0);
  // A long call bought later covers one more
  CHECK(s.order(s.submit_now(order("BTO", C100, 1)))->state == OrderState::Filled);
  CHECK_EQ(risk_check(lim, order("STO", C105, 1), s, day), std::string(""));
  CHECK(s.violations().empty());
}

TEST(risk_gate_liquidity) {
  std::ostringstream j;
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  Session s(cfg, j, et("2026-12-14T09:30:00"));
  VectorSource src(base_quotes("2026-12-14T10:00:00", 50, 3));   // thin: OI 50, volume 3
  s.run(src, et("2026-12-14T11:00:00"));
  RiskLimits lim;
  TraderDay day{"2026-12-14", s.account().equity};
  CHECK(risk_check(lim, order("BTO", C100, 1), s, day).find("liquidity: open interest 50 < 100") == 0);
  lim.min_open_interest = 10;
  CHECK(risk_check(lim, order("BTO", C100, 1), s, day).find("liquidity: volume 3 < 10") == 0);
  // Closing orders are not held back by the floor
  CHECK(risk_check(lim, order("STC", C100, 1), s, day).find("liquidity") == std::string::npos);
}

// Shares (12/06/2026): stock orders fill at the ask (buy) and the bid (sell), short stock needs a margin account,
// the books recover from the journal
TEST(stock_orders_fill_at_bid_ask_and_margin) {
  auto stock = [](const char *t, const char *bid, const char *ask) {
    MarketRecord r = und(t, "XYZ", bid);
    r.bid = usd(bid);
    r.ask = usd(ask);
    r.last = (usd(bid) + usd(ask)) / 2;
    return r;
  };
  auto shares = [](const char *intent, std::int64_t n, const char *limit = nullptr) {
    OrderSubmit o;
    o.stock = "XYZ";
    o.intent = intent;
    o.quantity = n;
    if(limit) {
      o.type = "limit";
      o.limit = usd(limit);
    }
    return o;
  };
  std::ostringstream j;
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  Session s(cfg, j, et("2026-12-14T09:30:00"));
  VectorSource src({stock("2026-12-14T10:00:00", "99.98", "100.02"), stock("2026-12-14T11:00:00", "104.98", "105.02")});
  s.run(src, et("2026-12-14T10:30:00"));
  std::uint64_t b = s.submit(shares("BTO", 100));
  CHECK(s.order(b)->state == OrderState::Filled);
  CHECK_EQ(s.order(b)->average_price(), usd("100.02"));   // at the ask
  CHECK_EQ(s.ledger().position("S:XYZ"), std::int64_t(100));
  CHECK(s.order(s.submit(shares("STO", 10)))->reason.find("position is long") == 0);
  CHECK(s.order(s.submit(shares("STC", 200)))->reason.find("not enough shares") == 0);
  std::uint64_t lim = s.submit(shares("STC", 100, "104.50"));   // a limit above the bid works until the price gets there
  CHECK(s.order(lim)->state == OrderState::Accepted);
  s.run(src);
  CHECK(s.order(lim)->state == OrderState::Filled);
  CHECK_EQ(s.order(lim)->average_price(), usd("104.98"));   // at the bid
  CHECK_EQ(s.ledger().realized_pnl(), usd("496"));           // (104.98 - 100.02) x 100
  std::uint64_t sh = s.submit(shares("STO", 50));            // short: at the bid
  CHECK(s.order(sh)->state == OrderState::Filled);
  CHECK_EQ(s.ledger().position("S:XYZ"), std::int64_t(-50));
  CHECK(s.account().initial_requirement > 0);
  std::uint64_t cv = s.submit(shares("BTC", 50));            // cover: at the ask
  CHECK(s.order(cv)->state == OrderState::Filled);
  CHECK(s.violations().empty());
  s.snapshot_now();
  Recovered rec;
  std::string err;
  CHECK(recover_journal_text(j.str(), rec, &err));
  CHECK(rec.ok());
  CHECK_EQ(rec.ledger.cash(), s.ledger().cash());
  // A cash account cannot sell short
  std::ostringstream j2;
  Session c(base_config(), j2, et("2026-12-14T09:30:00"));
  VectorSource src2({stock("2026-12-14T10:00:00", "99.98", "100.02")});
  c.run(src2);
  CHECK(c.order(c.submit(shares("STO", 10)))->reason == "short stock needs a margin account");
  CHECK(c.order(c.submit(shares("BTO", 10)))->state == OrderState::Filled);
}

TEST(stub_model_plans) {
  J ctx = {{"underlyings", J::array({{{"symbol", "XYZ"}, {"spot", 100.0}, {"read", {{"tag", "heavy_calls"}, {"near_tag", "heavy_calls"}}},
                                      {"chain", J::array()}}})},
           {"positions", J::array()}};
  for(double k : {90.0, 95.0, 100.0, 105.0, 110.0})
    for(const char *r : {"C", "P"}) {
      char sym[32];
      std::snprintf(sym, sizeof(sym), "XYZ261218%s%08d", r, (int)(k * 1000));
      ctx["underlyings"][0]["chain"].push_back({{"symbol", sym}, {"expiry", "2026-12-18"}, {"days", 4}, {"right", r}, {"strike", k}});
    }
  J p = stub_plan(ctx, "directional");
  CHECK_EQ(p["entries"].size(), std::size_t(1));
  CHECK_EQ(p["entries"][0]["legs"][0]["symbol"].get<std::string>(), std::string("XYZ261218C00100000"));
  CHECK_EQ(p["entries"][0]["legs"][1]["symbol"].get<std::string>(), std::string("XYZ261218C00105000"));
  CHECK(p["entries"][0]["reason"].get<std::string>().rfind("[bull call spread]", 0) == 0);
  ctx["underlyings"][0]["read"]["tag"] = "balanced";
  J ic = stub_plan(ctx, "premium");
  CHECK_EQ(ic["entries"][0]["legs"].size(), std::size_t(4));
  CHECK(stub_plan(ctx, "directional")["entries"].empty());   // balanced: no directional setup
  ctx["positions"] = J::array({{{"underlying", "XYZ"}}});
  CHECK(stub_plan(ctx, "premium")["entries"].empty());       // already holding XYZ
}

namespace {
// A trader session: heavy call volume on XYZ, prints every 30 minutes for a day, the call spread rising later
std::vector<MarketRecord> flow_day() {
  std::vector<MarketRecord> v;
  const char *times[] = {"2026-12-14T10:00:00", "2026-12-14T10:30:00", "2026-12-14T11:00:00", "2026-12-14T11:30:00"};
  for(int i = 0; i < 4; i++) {
    const char *t = times[i];
    bool up = i >= 2;
    v.push_back(opt(t, C100, up ? "3.40" : "2.00", up ? "3.50" : "2.10", 50, 50, 1000, 900));
    v.push_back(opt(t, C105, up ? "1.20" : "0.80", up ? "1.30" : "0.90", 50, 50, 1000, 600));
    v.push_back(opt(t, P95, "1.00", "1.10", 50, 50, 1000, 100));
    v.push_back(opt(t, P90, "0.40", "0.45", 50, 50, 1000, 50));
    v.push_back(und(t, "XYZ", up ? "103" : "100"));
  }
  return v;
}

AiTraderConfig stub_trader(const char *name, const char *style) {
  AiTraderConfig c;
  c.name = name;
  c.model.backend = "stub";
  c.model.style = style;
  c.underlyings = {"XYZ"};
  c.windows = {{9 * 60 + 30, 16 * 60}};
  c.every_min = 30;
  return c;
}
}  // namespace

TEST(trader_run_records_decisions) {
  TempDir d("ooa_test_agents_run");
  std::vector<AiTraderConfig> ts = {stub_trader("dir", "directional"), stub_trader("naked", "naked")};
  auto res = run_traders_replay(ts, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(),
                                d.dir.string(), default_options_prompt(), et("2026-12-14T15:00:00"));
  CHECK_EQ(res.size(), std::size_t(2));
  for(const auto &r : res) {
    CHECK(r.ran);
    CHECK(r.violations.empty());
  }
  // The directional trader bought the 100/105 call spread on the heavy call flow, with its decision record
  std::string dec = slurp(d.dir / "dir" / "decisions.jsonl");
  CHECK(dec.find("\"status\":\"filled\"") != std::string::npos);
  CHECK(dec.find("[bull call spread]") != std::string::npos);
  std::string journal = slurp(d.dir / "dir" / "journal.jsonl");
  CHECK(journal.find("\"trader\": \"dir\"") != std::string::npos);
  CHECK(journal.find("\"method\": \"bull call spread\"") != std::string::npos);
  CHECK(journal.find("\"read_tag\": \"heavy_calls\"") != std::string::npos);
  CHECK(journal.find("\"context_file\": ") != std::string::npos);
  // ... and took profit when the spread widened (net 1.30 -> 2.20 mid, past +50%)
  CHECK(dec.find("\"exit\":\"take profit\"") != std::string::npos);
  CHECK(fs::exists(d.dir / "dir" / "context" / "run_1.json"));
  J ctx = J::parse(slurp(d.dir / "dir" / "context" / "run_1.json"));
  CHECK_EQ(ctx["schema"].get<std::string>(), std::string("options_context/1"));
  CHECK(!ctx["underlyings"][0]["chain"].empty());
  CHECK(ctx["underlyings"][0]["chain"][0].contains("iv"));
  // The naked trader's entries were all refused by the risk gate, and nothing traded
  std::string naked = slurp(d.dir / "naked" / "decisions.jsonl");
  CHECK(naked.find("\"status\":\"refused\"") != std::string::npos);
  CHECK(naked.find("allow_naked_shorts is off") != std::string::npos);
  CHECK(slurp(d.dir / "naked" / "journal.jsonl").find("\"event\": \"fill\"") == std::string::npos);
  // The scoreboard
  auto board = scoreboard(d.dir.string());
  CHECK_EQ(board.size(), std::size_t(2));
  if(board.size() == 2) {
    const TraderScore &s = board[0];   // "dir"
    CHECK_EQ(s.name, std::string("dir"));
    CHECK_EQ(s.wins, 1);
    CHECK_EQ(s.losses, 0);
    CHECK(s.pnl > 0);
    CHECK(s.spread_cost > 0);           // bought at the ask, sold at the bid
    CHECK_EQ(board[1].refused, board[1].runs);
  }
  CHECK(format_scoreboard(board).find("win%") != std::string::npos);
}

TEST(kill_switch_and_cost_cap_with_command_backend) {
  TempDir d("ooa_test_agents_cmd");
  // A fake AI agent: writes the decision file and reports its cost; it sees its key only in its environment
  fs::path agent = d.dir / "fake_agent.sh";
  std::ofstream(agent) << "#!/bin/sh\n"
                          "# fake_agent.sh CONTEXT DECISION: an empty plan; fails when the key is missing\n"
                          "[ -n \"$FAKE_AI_KEY\" ] || exit 3\n"
                          "echo '{\"schema\": \"options_plan/1\", \"entries\": [], \"lessons\": [{\"text\": \"wait for flow\"}], "
                          "\"playbook\": \"Only trade heavy flow.\", \"reason\": \"nothing yet\"}' > \"$2\"\n"
                          "echo '{\"total_cost_usd\": 0.75}'\n";
  fs::permissions(agent, fs::perms::owner_all);
  setenv("FAKE_AI_KEY", "sk-test-secret-value", 1);
  AiTraderConfig c = stub_trader("cmd", "directional");
  c.model.backend = "command";
  c.model.command = {agent.string(), "{context_file}", "{decision_file}"};
  c.model.key_env = "FAKE_AI_KEY";
  c.max_cost_usd_per_day = 1.0;   // two runs (0.75 each) pass the cap: the third is skipped
  auto res = run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(),
                                d.dir.string(), default_options_prompt(), et("2026-12-14T15:00:00"));
  CHECK(res.size() == 1 && res[0].ran);
  std::string costs = slurp(d.dir / "cmd" / "costs.jsonl");
  CHECK_EQ(std::count(costs.begin(), costs.end(), '\n'), 2);
  std::string runs = slurp(d.dir / "cmd" / "runs.log");
  CHECK(runs.find("reached the cap") != std::string::npos);
  CHECK(runs.find("sk-test-secret-value") == std::string::npos);   // never logged
  CHECK(slurp(d.dir / "cmd" / "playbook.md") == "Only trade heavy flow.");
  CHECK(slurp(d.dir / "cmd" / "lessons.jsonl").find("wait for flow") != std::string::npos);
  auto board = scoreboard(d.dir.string());
  if(!board.empty()) CHECK(board[0].ai_cost > 1.49 && board[0].ai_cost < 1.51);
  // Without its key the agent fails, and the run says so
  unsetenv("FAKE_AI_KEY");
  TempDir d2("ooa_test_agents_nokey");
  run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(), d2.dir.string(),
                     default_options_prompt(), et("2026-12-14T15:00:00"));
  CHECK(slurp(d2.dir / "cmd" / "decisions.jsonl").find("no key: FAKE_AI_KEY") != std::string::npos);
  // KILL: no runs at all
  TempDir d3("ooa_test_agents_kill");
  fs::create_directories(d3.dir / "dir");
  std::ofstream(d3.dir / "dir" / "KILL") << "testing the kill switch\n";
  run_traders_replay({stub_trader("dir", "directional")}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); },
                     base_config(), d3.dir.string(), default_options_prompt(), et("2026-12-14T15:00:00"));
  CHECK(!fs::exists(d3.dir / "dir" / "decisions.jsonl"));
  CHECK(slurp(d3.dir / "dir" / "runs.log").find("skipped: killed (testing the kill switch)") != std::string::npos);
  auto kb = scoreboard(d3.dir.string());
  CHECK(!kb.empty() && kb[0].status == "killed: testing the kill switch");
}

// The AI trader trades shares (a covered call: 100 shares, then a short call covered by them) and reads the stock's
// daily history from OSA's bars
TEST(ai_trader_trades_shares_and_reads_history) {
  TempDir d("ooa_test_agents_stock");
  fs::create_directories(d.dir / "osa" / "all_stocks" / "XYZ");
  {
    std::ofstream b((d.dir / "osa" / "all_stocks" / "XYZ" / "XYZ_bars_20261211_203000.csv").string());
    b << "Date,Time,Timezone,Open,High,Low,Close,Volume,SMA_50,SMA_200,RSI_14,Trend,Trend_Age\n";
    for(int i = 0; i < 70; i++)   // a long slide: 160 down to 91
      b << "2026-09-" << (i < 9 ? "0" : "") << (i % 28 + 1) << ",00:00:00,,1,"
        << 161 - i << "," << 159 - i << "," << 160 - i << ",1000," << 150 << "," << 140 << ",25.5,Bearish," << i + 1 << "\n";
  }
  setenv("OSA_DATA", (d.dir / "osa").c_str(), 1);
  fs::path agent = d.dir / "agent.sh";
  std::ofstream(agent) << "#!/bin/sh\n"
                          "grep -q change_60d_pct \"$1\" || exit 4\n"
                          "echo '{\"schema\": \"options_plan/1\", \"entries\": ["
                          "{\"stock\": \"xyz\", \"intent\": \"BUY\", \"qty\": 100, \"reason\": \"[covered call] shares\"},"
                          "{\"legs\": [{\"symbol\": \"XYZ261218C00105000\", \"intent\": \"STO\"}], \"qty\": 1, \"reason\": \"[covered call] call\"},"
                          "{\"stock\": \"XYZ\", \"intent\": \"SHORT\", \"qty\": 10, \"reason\": \"[short] not allowed\"}], \"reason\": \"cc\"}' > \"$2\"\n";
  fs::permissions(agent, fs::perms::owner_all);
  AiTraderConfig c = stub_trader("cc", "directional");
  c.model.backend = "command";
  c.model.command = {agent.string(), "{context_file}", "{decision_file}"};
  c.account_type = "margin";
  c.limits.min_open_interest = 0;
  c.limits.min_volume = 0;
  c.limits.max_margin_pct = 100;
  c.every_min = 1000;   // one run
  run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(), d.dir.string(),
                     default_options_prompt(), et("2026-12-14T15:00:00"));
  unsetenv("OSA_DATA");
  std::string dec = slurp(d.dir / "cc" / "decisions.jsonl");
  J rec = J::parse(dec.substr(0, dec.find('\n')));
  CHECK(rec.value("ok", false));
  CHECK_EQ(rec["entries"][0].value("status", ""), std::string("filled"));   // 100 shares
  CHECK_EQ(rec["entries"][1].value("status", ""), std::string("filled"));   // the call they cover
  CHECK(rec["entries"][2].value("why", "").find("allow_short_stock is off") != std::string::npos);
  J ctx = J::parse(slurp(d.dir / "cc" / "context" / "run_1.json"));
  J h = ctx["underlyings"][0]["history"];
  CHECK(h.is_object());
  CHECK(h["change_60d_pct"].get<double>() < -30);
  CHECK(h["streak_days"].get<int>() < 0);
  CHECK_EQ(h.value("trend", ""), std::string("Bearish"));
  std::string journal = slurp(d.dir / "cc" / "journal.jsonl");
  CHECK(journal.find("\"symbol\": \"XYZ\", \"stock\": true") != std::string::npos);
}

// OSA's stock data for the trader (12/06/2026): its market feed's daily and 5 minute bars, short interest from its
// inputs, the options volume by side, the watch list written for OSA's feed
TEST(osa_signals_feed_inputs_and_flow_side) {
  TempDir d("ooa_test_osa_signals");
  fs::path osa = d.dir / "osa";
  fs::create_directories(osa / "market" / "feed" / "2026-12-14");
  fs::create_directories(osa / "market" / "feed" / "2026-12-20");   // after the trader's day: not read
  fs::create_directories(osa / "market" / "inputs");
  {
    std::ofstream f((osa / "market" / "feed" / "2026-12-14" / "bars.jsonl").string());
    for(int i = 0; i < 30; i++)
      f << "{\"k\": \"d\", \"s\": \"XYZ\", \"d\": \"2026-11-" << (i < 9 ? "0" : "") << i + 1 << "\", \"o\": 1, \"h\": " << 101 + i
        << ", \"l\": " << 99 + i << ", \"c\": " << 100 + i << ", \"v\": 1000.0, \"f\": 1}\n";
    f << "{\"k\": \"d\", \"s\": \"XYZ\", \"d\": \"2026-12-14\", \"o\": 1, \"h\": 1, \"l\": 1, \"c\": 999, \"v\": 1}\n";   // today: not history
    f << "{\"k\": \"d\", \"s\": \"OTHER\", \"d\": \"2026-11-01\", \"o\": 1, \"h\": 1, \"l\": 1, \"c\": 5, \"v\": 1}\nnot json\n";
    auto m = [&](const char *t, double o, double h, double l, double c, double v) {
      f << "{\"k\": \"m\", \"s\": \"XYZ\", \"ts\": " << et(t) / kNsPerSecond << ", \"o\": " << o << ", \"h\": " << h << ", \"l\": " << l
        << ", \"c\": " << c << ", \"v\": " << v << ", \"f\": 1}\n";
    };
    m("2026-12-14T08:00:00", 128, 128, 128, 128, 50);   // pre-market
    m("2026-12-14T09:30:00", 130, 131, 129, 130, 1000);
    m("2026-12-14T10:00:00", 130, 133, 130, 132, 1000);
    m("2026-12-14T10:30:00", 132, 136, 132, 135, 2000);
    m("2026-12-14T15:00:00", 135, 500, 135, 500, 1);    // after the trader's clock
  }
  std::ofstream((osa / "market" / "feed" / "2026-12-20" / "bars.jsonl").string())
      << "{\"k\": \"d\", \"s\": \"XYZ\", \"d\": \"2026-12-19\", \"o\": 1, \"h\": 1, \"l\": 1, \"c\": 1, \"v\": 1}\n";
  std::ofstream((osa / "market" / "inputs" / "inputs.json").string())
      << "{\"updated\": \"2026-12-14T01:00:00\", \"symbols\": {\"XYZ\": {\"floatShares\": 143280000.0, \"shortPercentOfFloat\": 0.2765, "
         "\"shortRatio\": 7.78}, \"NONE\": {\"marketCap\": 1}}}";
  setenv("OSA_DATA", osa.c_str(), 1);
  Timestamp now = et("2026-12-14T10:35:00");
  auto feed = read_osa_feed({"XYZ"}, now);
  CHECK_EQ(feed.size(), std::size_t(1));
  CHECK_EQ(feed["XYZ"].daily.size(), std::size_t(30));
  CHECK_EQ(feed["XYZ"].minutes.size(), std::size_t(4));
  J h = feed_history(feed["XYZ"]);
  CHECK_EQ(h.value("date", ""), std::string("2026-11-30"));
  CHECK_EQ(h["change_5d_pct"].get<double>(), 4.03);   // 129 / 124
  CHECK_EQ(h["streak_days"].get<int>(), 29);
  CHECK_EQ(h["rsi_14"].get<double>(), 100.0);
  CHECK(h["sma_50"].is_null());
  J in = feed_intraday(feed["XYZ"], now);
  CHECK_EQ(in.value("session", ""), std::string("regular"));
  CHECK_EQ(in["last"].get<double>(), 135.0);
  CHECK_EQ(in["prev_close"].get<double>(), 129.0);
  CHECK_EQ(in["change_today_pct"].get<double>(), 4.65);
  CHECK_EQ(in["change_30m_pct"].get<double>(), 2.27);   // vs the 10:00 bar's 132
  CHECK_EQ(in["open"].get<double>(), 130.0);
  CHECK_EQ(in["volume"].get<std::int64_t>(), std::int64_t(4000));
  CHECK_EQ(in["vwap"].get<double>(), 132.58);
  CHECK_EQ(in["high"].get<double>(), 136.0);
  J si = short_interest(osa_inputs(), "XYZ");
  CHECK_EQ(si["short_pct_of_float"].get<double>(), 27.65);
  CHECK_EQ(si["days_to_cover"].get<double>(), 7.78);
  CHECK(short_interest(osa_inputs(), "NONE").is_null());
  std::vector<QuoteUpdate> qs;
  auto q = [&](const char *sym, const char *bid, const char *ask, const char *last, std::int64_t vol) {
    QuoteUpdate u;
    u.contract = *parse_occ(sym);
    u.bid = usd(bid);
    u.ask = usd(ask);
    u.last = usd(last);
    u.volume = vol;
    qs.push_back(u);
  };
  q("XYZ261218C00105000", "1.00", "1.10", "1.10", 900);   // bought
  q("XYZ261218C00110000", "0.50", "0.55", "0.50", 100);   // sold
  q("XYZ261218P00095000", "1.00", "1.10", "1.05", 300);   // between
  J fs2 = flow_side(qs);
  CHECK_EQ(fs2["call_volume_at_ask"].get<std::int64_t>(), std::int64_t(900));
  CHECK_EQ(fs2["calls_bought_pct"].get<double>(), 90.0);
  CHECK(fs2["puts_bought_pct"].is_null());
  CHECK_EQ(fs2["tags"].dump(), std::string("[\"call_buying\"]"));
  CHECK(publish_osa_watch({"XYZ", "SPY", "XYZ"}));
  CHECK(!publish_osa_watch({"SPY", "XYZ"}));   // unchanged
  CHECK(slurp(osa / "market" / "inputs" / "extra_symbols.txt").find("\nSPY\nXYZ\n") != std::string::npos);
  setenv("OOA_STANDALONE", "1", 1);
  CHECK(read_osa_feed({"XYZ"}, now).empty());
  unsetenv("OOA_STANDALONE");
  unsetenv("OSA_DATA");
}

TEST(trader_configs_and_key_files) {
  TempDir d("ooa_test_agents_cfg");
  fs::path f = d.dir / "traders.json";
  std::ofstream(f) << R"({"traders": [{"name": "a", "model": {"backend": "stub", "style": "premium"}, "underlyings": ["SPY"],
     "windows": ["09:45-10:45", "14:00-15:30"], "every_min": 15, "starting_cash": "25000",
     "limits": {"max_contracts_per_order": 3, "max_daily_loss": "500", "allow_naked_shorts": true}},
     {"name": "b", "enabled": false, "model": {"backend": "claude_code", "model": "m", "auth": "cli"}}]})";
  std::vector<AiTraderConfig> ts;
  std::string err;
  CHECK(load_trader_configs(f.string(), ts, &err));
  CHECK_EQ(ts.size(), std::size_t(2));
  if(ts.size() == 2) {
    CHECK_EQ(ts[0].windows.size(), std::size_t(2));
    CHECK_EQ(ts[0].windows[1].first, 14 * 60);
    CHECK_EQ(ts[0].starting_cash, usd("25000"));
    CHECK_EQ(ts[0].limits.max_daily_loss, usd("500"));
    CHECK(ts[0].limits.allow_naked_shorts);
    CHECK(!ts[1].enabled);
    CHECK_EQ(ts[1].model.backend, std::string("claude_code"));
  }
  std::ofstream(f) << R"({"traders": [{"name": "a"}, {"name": "a"}]})";
  ts.clear();
  CHECK(!load_trader_configs(f.string(), ts, &err));
  // Keys come only from the environment: no key file is read, a config naming one is refused, a live key is refused
  std::string why;
  unsetenv("OOA_TEST_KEY");
  CHECK_EQ(load_key("OOA_TEST_KEY", &why), std::string(""));
  CHECK(why.find("not set") != std::string::npos);
  setenv("OOA_TEST_KEY", "secret-from-env\n", 1);
  CHECK_EQ(load_key("OOA_TEST_KEY", &why), std::string("secret-from-env"));
  unsetenv("OOA_TEST_KEY");
  for(const char *live : {"ALPACA_LIVE_SECRET", "COINBASE_TRADE_API_KEY", "SCHWAB_APP_SECRET", "WEBULL_LIVE_KEY", "my_broker_key"}) {
    setenv(live, "x", 1);
    why.clear();
    CHECK_EQ(load_key(live, &why), std::string(""));
    CHECK(why.find("live trading key") != std::string::npos);
    CHECK(is_live_key_name(live));
    unsetenv(live);
  }
  CHECK(!is_live_key_name("APCA_API_KEY_ID"));
  CHECK(!is_live_key_name("ANTHROPIC_API_KEY"));
  CHECK(!is_live_key_name("GEMINI_API_KEY"));
  {
    fs::path k = d.dir / "key";
    std::ofstream(k) << "secret-from-file\n";
    ::chmod(k.c_str(), 0600);
    J m = {{"backend", "command"}, {"command", {"/bin/true"}}, {"key_env", "OOA_TEST_KEY"}, {"key_file", k.string()}};
    ModelConfig mc = model_config_from_json(m);
    CHECK(mc.key_file_given);
    auto model = make_model(mc);
    ModelReply rep = model->decide("p", (d.dir / "ctx.json").string(), (d.dir / "dec.json").string(), d.dir.string());
    CHECK(!rep.ok);
    CHECK(rep.why.find("key_file") != std::string::npos);
    CHECK(rep.why.find("secret-from-file") == std::string::npos);
    J api = {{"backend", "api"}, {"model", "m"}, {"key_env", "ALPACA_LIVE_SECRET"}};
    rep = make_model(model_config_from_json(api))->decide("p", (d.dir / "ctx.json").string(), (d.dir / "dec.json").string(), d.dir.string());
    CHECK(!rep.ok);
    CHECK(rep.why.find("live trading key") != std::string::npos);
  }
  // The example config reads
  const char *repo = std::getenv("OOA_SOURCE_DIR");
  if(repo && *repo) {
    ts.clear();
    CHECK(load_trader_configs(std::string(repo) + "/automate/ooa_traders.example.json", ts, &err));
    CHECK(ts.size() >= 4);
  }
}

TEST(cores_host_hot_add_remove_update) {
  TempDir d("ooa_test_cores");
  std::string root = (d.dir / "cores").string();
  auto stub = [](const char *style) {
    return J{{"model", {{"backend", "stub"}, {"style", style}}}, {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 30}};
  };
  std::string err;
  CHECK(!valid_core_name("_removed"));
  CHECK(!valid_core_name("a/b"));
  CHECK(core_add(root, "dir", stub("directional"), &err));
  CHECK_EQ(production_core(root), std::string("dir"));   // the first core is production
  CHECK(!core_add(root, "dir", stub("premium"), &err));  // names are unique
  CHECK(!core_add(root, "nounder", J{{"model", {{"backend", "stub"}}}}, &err));
  std::vector<MarketRecord> day = flow_day();
  std::atomic<Timestamp> now{day.front().ts};
  {
    CoreHost host(root, base_config(), default_options_prompt(), [&] { return now.load(); });
    auto ch = host.rescan();
    CHECK_EQ(ch.size(), std::size_t(1));
    CHECK(ch.size() == 1 && ch[0].action == "started");
    for(std::size_t i = 0; i < 5; i++) {   // the first print
      now = day[i].ts;
      host.feed(day[i]);
    }
    // Two more cores while the host runs: started at the next rescan, the first one keeps running
    CHECK(core_add(root, "prem", stub("premium"), &err));
    CHECK(core_add(root, "naked", stub("naked"), &err));
    ch = host.rescan();
    CHECK_EQ(ch.size(), std::size_t(2));
    CHECK_EQ(host.running().size(), std::size_t(3));
    CHECK(host.rescan().empty());   // nothing changed
    // An edit is applied in place (no restart)
    CoreInfo c;
    CHECK(read_core(root, "dir", c));
    J m = J::parse(c.manifest_text);
    m["underlyings"] = {"XYZ", "ABC"};
    std::ofstream((d.dir / "cores" / "dir" / "core.json").string()) << m.dump(2);
    ch = host.rescan();
    CHECK(ch.size() == 1 && ch[0].action == "updated");
    CHECK_EQ(host.underlyings().size(), std::size_t(2));
    for(std::size_t i = 5; i < 10; i++) {   // the second print reaches all three
      now = day[i].ts;
      host.feed(day[i]);
    }
    // Remove one, disable another: both stop; production cannot be removed
    CHECK(!core_remove(root, "dir", &err));
    CHECK(core_remove(root, "naked", &err));
    CHECK(fs::exists(d.dir / "cores" / "naked"));   // stays until the host stopped it
    CHECK(core_set_enabled(root, "prem", false, &err));
    ch = host.rescan();
    CHECK_EQ(ch.size(), std::size_t(3));   // naked stopped + moved, prem stopped
    std::string moved;
    for(const auto &x : ch) {
      CHECK(x.action == "stopped" || x.action == "removed");
      if(x.action == "removed") moved = x.detail.substr(std::string("moved to ").size());
    }
    CHECK(!fs::exists(d.dir / "cores" / "naked"));
    CHECK_EQ(host.running().size(), std::size_t(1));
    for(std::size_t i = 10; i < day.size(); i++) {
      now = day[i].ts;
      host.feed(day[i]);
    }
    host.stop_all();
    CHECK(fs::exists(fs::path(moved) / "journal.jsonl"));   // the removed core's records are kept
    CHECK(slurp(fs::path(moved) / "decisions.jsonl").find("allow_naked_shorts is off") != std::string::npos);
    CHECK(slurp(d.dir / "cores" / "host.log").find("naked stopped: removed") != std::string::npos);
    J st = J::parse(slurp(d.dir / "cores" / "host.json"));
    CHECK_EQ(st.value("state", ""), std::string("stopped"));
  }
  // The directional core traded all day (it ran through the other cores' starts and stops)
  std::string dec = slurp(d.dir / "cores" / "dir" / "decisions.jsonl");
  CHECK(dec.find("[bull call spread]") != std::string::npos);
  CHECK(dec.find("\"exit\":\"take profit\"") != std::string::npos);
  auto board = scoreboard(root);
  CHECK_EQ(board.size(), std::size_t(2));   // dir and prem (naked moved to _removed)
  // A new host resumes a core's account from its journal
  CHECK(core_set_enabled(root, "prem", true, &err));
  CHECK(core_promote(root, "prem", &err));
  CHECK_EQ(production_core(root), std::string("prem"));
  CoreHost host2(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  auto ch = host2.rescan();
  CHECK_EQ(ch.size(), std::size_t(2));
  for(const auto &x : ch) CHECK_EQ(x.detail, std::string("resumed from its journal"));
  host2.stop_all();
  // A broken manifest is refused (once) and does not stop the others
  std::ofstream((d.dir / "cores" / "dir" / "core.json").string()) << "{ broken";
  CoreHost host3(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  ch = host3.rescan();
  bool refused = false;
  for(const auto &x : ch) refused = refused || (x.core == "dir" && x.action == "refused");
  CHECK(refused);
  CHECK_EQ(host3.running().size(), std::size_t(1));
  CHECK(host3.rescan().empty());
}

// The host's periodic snapshot (12/04/2026): every running core's journal gets a snapshot line between closes, so the
// website's account, positions and equity follow the day; the journal still recovers
TEST(cores_host_snapshot_all) {
  TempDir d("ooa_test_snapshot_all");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "dir", J{{"model", {{"backend", "stub"}, {"style", "directional"}}}, {"underlyings", {"XYZ"}},
                                {"windows", {"09:30-16:00"}}, {"every_min", 30}}, &err));
  std::vector<MarketRecord> day = flow_day();
  std::atomic<Timestamp> now{day.front().ts};
  CoreHost host(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  host.rescan();
  for(std::size_t i = 0; i < day.size() / 2; i++) {
    now = day[i].ts;
    host.feed(day[i]);
  }
  auto snapshots = [&] {
    std::string j = slurp(d.dir / "cores" / "dir" / "journal.jsonl");
    std::size_t n = 0;
    for(std::size_t p = 0; (p = j.find("\"event\": \"snapshot\"", p)) != std::string::npos; p++) n++;
    return n;
  };
  std::size_t before = snapshots();
  // A core still busy with the fed day (its session lock held) is left for snapshot_due(), as the manager loop does;
  // under load the 50 ms try in snapshot_all() is not always enough (the test was flaky at load 15 on 12/09)
  std::size_t due = host.snapshot_all();
  for(int i = 0; i < 5000 && due != 0; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    due = host.snapshot_due();
  }
  CHECK_EQ(due, std::size_t(0));
  CHECK_EQ(snapshots(), before + 1);
  host.stop_all();
  Recovered rec;
  CHECK(recover_journal((d.dir / "cores" / "dir" / "journal.jsonl").string(), rec, &err));
  CHECK(rec.ok());
}

TEST(restart_restores_open_entries) {
  // A core stopped with an entry open (the manager stops the host every evening) gets that entry back from its
  // journal when it starts again, and its take profit still closes it
  TempDir d("ooa_test_restore");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "dir", J{{"model", {{"backend", "stub"}, {"style", "directional"}}}, {"underlyings", {"XYZ"}},
                                 {"windows", {"09:30-16:00"}}, {"every_min", 30}}, &err));
  std::vector<MarketRecord> day = flow_day();
  std::atomic<Timestamp> now{day.front().ts};
  {
    CoreHost host(root, base_config(), default_options_prompt(), [&] { return now.load(); });
    host.rescan();
    for(std::size_t i = 0; i < 10; i++) {   // 10:00 and 10:30: the entry opens, prices still down
      now = day[i].ts;
      host.feed(day[i]);
    }
    host.stop_all();
  }
  std::string dec = slurp(d.dir / "cores" / "dir" / "decisions.jsonl");
  CHECK(dec.find("\"status\":\"filled\"") != std::string::npos);
  CHECK(dec.find("\"exit\":\"take profit\"") == std::string::npos);
  {
    // A replay host's stop runs its session to the end (the entry expires there); a live stop does not. Keep the
    // journal as a live stop leaves it: up to the first close, with the entry still open.
    fs::path jp = d.dir / "cores" / "dir" / "journal.jsonl";
    std::string all = slurp(jp), keep;
    std::stringstream ss(all);
    std::string line;
    while(std::getline(ss, line)) {
      keep += line + "\n";
      if(line.find("\"end_of_day\"") != std::string::npos) break;   // the first close: the entry still open
    }
    std::ofstream(jp.string(), std::ios::trunc) << keep;
  }
  CoreHost host2(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  auto ch2 = host2.rescan();
  CHECK(ch2.size() == 1 && ch2[0].detail == "resumed from its journal");
  for(std::size_t i = 10; i < day.size(); i++) {   // 11:00 and 11:30: prices up, the take profit hits
    now = day[i].ts;
    host2.feed(day[i]);
  }
  host2.stop_all();
  CHECK(slurp(d.dir / "cores" / "dir" / "runs.log").find("restored 1 open entries") != std::string::npos);
  CHECK(slurp(d.dir / "cores" / "dir" / "decisions.jsonl").find("\"exit\":\"take profit\"") != std::string::npos);
}

// A stock entry (12/06/2026) comes back after a restart too, with the plan's take profit, and closes on it
TEST(restart_restores_stock_entries) {
  TempDir d("ooa_test_restore_stock");
  std::string root = (d.dir / "cores").string();
  fs::path agent = d.dir / "agent.sh";   // buys 100 shares once (take profit at +2%), then holds
  std::ofstream(agent) << "#!/bin/sh\n"
                          "if [ -f \"" << (d.dir / "bought").string() << "\" ]; then echo '{\"entries\": []}' > \"$2\"; exit 0; fi\n"
                          "touch \"" << (d.dir / "bought").string() << "\"\n"
                          "echo '{\"entries\": [{\"stock\": \"XYZ\", \"intent\": \"BUY\", \"qty\": 100, \"take_profit_pct\": 2, "
                          "\"reason\": \"[shares] test\"}]}' > \"$2\"\n";
  fs::permissions(agent, fs::perms::owner_all);
  std::string err;
  CHECK(core_add(root, "stk", J{{"model", {{"backend", "command"}, {"command", {agent.string(), "{context_file}", "{decision_file}"}}}},
                                 {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 30}}, &err));
  std::vector<MarketRecord> day = flow_day();
  std::atomic<Timestamp> now{day.front().ts};
  {
    CoreHost host(root, base_config(), default_options_prompt(), [&] { return now.load(); });
    host.rescan();
    for(std::size_t i = 0; i < 10; i++) {   // XYZ at 100: the shares are bought
      now = day[i].ts;
      host.feed(day[i]);
    }
    host.stop_all();
  }
  fs::path jp = d.dir / "cores" / "stk" / "journal.jsonl";
  {
    std::string all = slurp(jp), keep;
    std::stringstream ss(all);
    std::string line;
    while(std::getline(ss, line)) {
      keep += line + "\n";
      if(line.find("\"end_of_day\"") != std::string::npos) break;
    }
    std::ofstream(jp.string(), std::ios::trunc) << keep;
  }
  CHECK(slurp(jp).find("\"symbol\": \"XYZ\", \"stock\": true") != std::string::npos);
  CoreHost host2(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  host2.rescan();
  for(std::size_t i = 10; i < day.size(); i++) {   // XYZ at 103: +3%, past the 2% take profit
    now = day[i].ts;
    host2.feed(day[i]);
  }
  host2.stop_all();
  CHECK(slurp(d.dir / "cores" / "stk" / "runs.log").find("restored 1 open entries") != std::string::npos);
  std::string dec = slurp(d.dir / "cores" / "stk" / "decisions.jsonl");
  CHECK(dec.find("\"exit\":\"take profit\"") != std::string::npos);
  CHECK(slurp(jp).find("\"intent\": \"STC\"") != std::string::npos);
}

TEST(ai_policy_written_by_the_trader) {
  TempDir d("ooa_test_agents_policy");
  // The agent writes its own risk policy: the first run a valid one (with naked shorts, which must not stick),
  // later runs an invalid one (refused, the valid one stays)
  fs::path agent = d.dir / "policy_agent.sh";
  std::ofstream(agent) << "#!/bin/sh\n"
                          "if [ ! -f \"$(dirname \"$2\")/../policy.json\" ]; then\n"
                          "echo '{\"schema\": \"options_plan/1\", \"entries\": [], \"policy\": {\"max_contracts_per_order\": 3, \"max_daily_loss\": 400, "
                          "\"max_margin_pct\": 25, \"allow_naked_shorts\": true, \"notes\": \"small until I win\"}, \"underlyings\": [\"xyz\", \"ABC\", \"XYZ\"], \"reason\": \"set policy\"}' > \"$2\"\n"
                          "else\n"
                          "echo '{\"schema\": \"options_plan/1\", \"entries\": [], \"policy\": {\"max_margin_pct\": 500}, \"underlyings\": [\"NOT A TICKER\"], \"reason\": \"bad policy\"}' > \"$2\"\n"
                          "fi\n";
  fs::permissions(agent, fs::perms::owner_all);
  AiTraderConfig c = stub_trader("pol", "directional");
  c.model.backend = "command";
  c.model.command = {agent.string(), "{context_file}", "{decision_file}"};
  c.ai_policy = true;
  c.max_cost_usd_per_day = 0;
  run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(), d.dir.string(),
                     default_options_prompt(), et("2026-12-14T15:00:00"));
  J pol = J::parse(slurp(d.dir / "pol" / "policy.json"), nullptr, false);
  CHECK(pol.is_object());
  CHECK_EQ(pol["limits"]["max_contracts_per_order"].get<int>(), 3);
  CHECK_EQ(pol["limits"]["max_margin_pct"].get<double>(), 25.0);   // the refused 500 did not replace it
  CHECK(!pol["limits"].contains("allow_naked_shorts"));
  CHECK_EQ(pol["notes"].get<std::string>(), std::string("small until I win"));
  std::string dec = slurp(d.dir / "pol" / "decisions.jsonl");
  CHECK(dec.find("\"policy\":\"updated\"") != std::string::npos);
  CHECK(dec.find("refused: policy max_margin_pct") != std::string::npos);
  // A new trader on the same folder starts from the saved policy; naked shorts stay the manifest's (off)
  AiTrader t(c, (d.dir / "pol").string(), default_options_prompt());
  CHECK_EQ(t.config().limits.max_contracts_per_order, 3);
  // Its own watch list: upper-cased, de-duplicated, kept across a restart; a bad list is refused
  CHECK(t.config().underlyings == std::vector<std::string>({"XYZ", "ABC"}));
  CHECK(dec.find("refused: not a ticker") != std::string::npos);
  CHECK(slurp(d.dir / "pol" / "context" / "run_1.json").find("\"market_candidates\"") != std::string::npos);
  CHECK(!t.config().limits.allow_naked_shorts);
  // Without ai_policy a plan's policy is ignored
  TempDir d2("ooa_test_agents_nopolicy");
  c.ai_policy = false;
  run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(), d2.dir.string(),
                     default_options_prompt(), et("2026-12-14T15:00:00"));
  CHECK(!fs::exists(d2.dir / "pol" / "policy.json"));
}

TEST(osa_chain_open_interest) {
  TempDir d("ooa_test_osa_oi");
  fs::create_directories(d.dir / "all_stocks" / "XYZ");
  std::ofstream(d.dir / "all_stocks" / "XYZ" / "XYZ_options_20261201_200000.csv")
      << "Type,Expiration,contractSymbol,strike,openInterest\nCall,2026-12-18,XYZ261218C00100000,100.0,11\n";
  std::ofstream(d.dir / "all_stocks" / "XYZ" / "XYZ_options_20261202_200000.csv")
      << "Type,Expiration,contractSymbol,strike,openInterest\nCall,2026-12-18,XYZ261218C00100000,100.0,1234\nPut,2026-12-18,XYZ261218P00095000,95.0,56\n";
  std::map<std::string, std::int64_t> oi;
  CHECK_EQ(load_osa_chain_open_interest(d.dir.string(), {"XYZ", "NOPE"}, oi), 1);
  CHECK_EQ(oi.size(), std::size_t(2));
  CHECK_EQ(oi["XYZ261218C00100000"], 1234);   // the newest file wins
  CHECK_EQ(oi["XYZ261218P00095000"], 56);
}

TEST(standalone_ideas_and_news) {
  // OOA on a node of its own: the context's ideas and news come from its own Alpaca files, not OSA's
  TempDir d("ooa_test_standalone");
  fs::create_directories(d.dir / "ideas");
  std::ofstream(d.dir / "ideas" / "alpaca_ideas.json") << R"({"most_actives": ["ZZZ"], "gainers": [{"ticker": "YYY", "change_pct": 12}]})";
  setenv("OOA_STANDALONE", "1", 1);
  setenv("OOA_DATA", d.dir.string().c_str(), 1);
  AiTraderConfig c = stub_trader("sa", "directional");
  c.ai_policy = true;
  run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(),
                     (d.dir / "traders").string(), default_options_prompt(), et("2026-12-14T15:00:00"));
  unsetenv("OOA_STANDALONE");
  unsetenv("OOA_DATA");
  J ctx = J::parse(slurp(d.dir / "traders" / "sa" / "context" / "run_1.json"), nullptr, false);
  CHECK(ctx.is_object());
  CHECK(ctx["market_candidates"]["most_actives"][0] == "ZZZ");
  CHECK(!ctx["market_candidates"].contains("osa_daytrade_top10"));
  CHECK(ctx["news"]["source"].get<std::string>().find("Alpaca") != std::string::npos);
}

TEST(site_export_production_only_and_public) {
  TempDir d("ooa_test_site");
  std::string root = (d.dir / "cores").string();
  auto stub = [](const char *style) {
    return J{{"model", {{"backend", "stub"}, {"style", style}}}, {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 30}};
  };
  std::string err;
  // No production core yet: production is null
  J empty = site_export(root);
  CHECK(empty["production"].is_null());
  CHECK(core_add(root, "prod", stub("directional"), &err));
  CHECK(core_add(root, "cand", stub("premium"), &err));
  {
    std::ofstream j((fs::path(root) / "prod" / "journal.jsonl").string());
    j << R"({"time": "2026-12-07T09:30:00", "event": "start", "cash": 100000})" "\n"
      << R"({"time": "2026-12-07T10:00:00", "event": "fill", "order_id": 1, "symbol": "XYZ261218C00100000", "intent": "BTO", "qty": 1, "price": 2.5, "fee": 0.65, "bid": 2.4, "ask": 2.5, "realized": 0, "decision": {"method": "long call", "reason": "flow heavy_calls", "context_file": "/home/someone/ctx/run_1.json"}})" "\n"
      << R"({"time": "2026-12-07T16:00:01", "event": "end_of_day", "cash": 99749.35, "equity": 99990, "realized": 0, "unrealized": -10, "fees": 0.65, "positions": [{"instrument": "O:XYZ261218C00100000", "qty": 1, "multiplier": 100, "basis": 250, "mark": 2.4, "market_value": 240, "unrealized": -10}]})" "\n"
      << R"({"time": "2026-12-08T11:00:00", "event": "fill", "order_id": 2, "symbol": "XYZ261218C00100000", "intent": "STC", "qty": 1, "price": 3.0, "fee": 0.65, "bid": 3.0, "ask": 3.1, "realized": 50})" "\n";
    std::ofstream dl((fs::path(root) / "prod" / "decisions.jsonl").string());
    dl << R"({"run": 1, "time": "2026-12-07T10:00:00", "ok": true, "plan_reason": "buy a call", "context_file": "/home/someone/ctx/run_1.json", "entries": [{"status": "placed"}, {"status": "refused"}]})" "\n";
  }
  CHECK(write_site_export(root, (d.dir / "web").string(), {}, &err));
  std::ifstream in((d.dir / "web" / "ooa_site.json").string());
  std::stringstream ss;
  ss << in.rdbuf();
  std::string text = ss.str();
  J x = J::parse(text, nullptr, false);
  CHECK(x.is_object());
  CHECK_EQ(x["production"]["name"].get<std::string>(), std::string("Rules Trader"));
  CHECK_EQ(x["production"]["model_kind"].get<std::string>(), std::string("rules"));
  CHECK_EQ(x["candidate_cores"].get<int>(), 1);
  CHECK_EQ(x["trades"].size(), std::size_t(2));
  CHECK_EQ(x["trades"][0]["order_id"].get<int>(), 2);                  // newest first
  CHECK_EQ(x["trades"][1]["decision"]["method"].get<std::string>(), std::string("long call"));
  CHECK_EQ(x["days"].size(), std::size_t(1));
  CHECK_EQ(x["account"]["positions"].size(), std::size_t(1));
  CHECK_EQ(x["runs"][0]["entries"].get<int>(), 1);
  CHECK_EQ(x["runs"][0]["refused"].get<int>(), 1);
  CHECK_EQ(x["validation"]["round_trips"].size(), std::size_t(1));      // the call, bought and sold
  CHECK_EQ(x["validation"]["round_trips"][0]["net"].get<double>(), 48.7);   // 50 realized - 2 x 0.65 fees
  CHECK_EQ(x["validation"]["round_trips"][0]["result"].get<std::string>(), std::string("win"));
  CHECK_EQ(x["validation"]["open_trades"].get<int>(), 0);
  CHECK(text.find("context_file") == std::string::npos);                 // no local paths are published
  CHECK(text.find("/home/someone") == std::string::npos);
  CHECK(text.find("\"cand\"") == std::string::npos);                     // candidates stay private
}

static std::string lower_copy(std::string s) {
  for(char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// No AI model or vendor is named on the public site (personal 12/08/2026): an AI production core is published as
// "AI Trader" with a generic description, its text is scrubbed, a rules core keeps its name, and the host lists only
// the published core
TEST(site_export_never_names_ai_models) {
  TempDir d("ooa_test_site_ai");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "claude_code_ai", J{{"model", {{"backend", "claude_code"}, {"model", "claude-sonnet-5-5"}}}, {"underlyings", {"XYZ"}},
                                           {"windows", {"09:30-16:00"}}, {"every_min", 20}, {"description", "Claude AI options trader"}}, &err));
  CHECK(core_add(root, "gemini_ai_trader", J{{"model", {{"backend", "api"}, {"model", "gemini-3-pro"}}}, {"underlyings", {"XYZ"}},
                                             {"windows", {"09:30-16:00"}}, {"every_min", 20}}, &err));
  CHECK(core_add(root, "personal_rules", J{{"model", {{"backend", "rules"}, {"style", "personal"}}}, {"underlyings", {"XYZ"}},
                                        {"windows", {"09:30-16:00"}}, {"every_min", 5}}, &err));
  {
    std::ofstream h((fs::path(root) / "host.json").string());
    h << R"({"state": "running", "time": "2026-12-08T10:00:00", "cores": [{"name": "claude_code_ai"}, {"name": "gemini_ai_trader"}, {"name": "personal_rules"}]})" "\n";
    std::ofstream dl((fs::path(root) / "claude_code_ai" / "decisions.jsonl").string());
    dl << R"({"run": 1, "time": "2026-12-08T10:00:00", "ok": true, "plan_reason": "Claude (claude-sonnet-5-5) via claude_code: buy a call; Gemini agrees", "entries": []})" "\n";
  }
  auto banned = [](const std::string &text) {
    std::string low = text;
    for(char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for(const char *w : {"claude", "gemini", "anthropic", "sonnet", "openai", "gpt"})
      if(low.find(w) != std::string::npos) return true;
    return false;
  };
  CHECK(core_promote(root, "claude_code_ai", &err));
  J ai = site_export(root);
  CHECK(!banned(ai.dump()));
  CHECK_EQ(ai["production"]["name"].get<std::string>(), std::string("AI Trader"));
  CHECK_EQ(ai["production"]["model_kind"].get<std::string>(), std::string("ai"));
  CHECK(ai["production"]["running"].get<bool>());
  CHECK_EQ(ai["host"]["running"].size(), std::size_t(1));
  CHECK_EQ(ai["host"]["running"][0].get<std::string>(), std::string("AI Trader"));
  CHECK_EQ(ai["runs"][0]["plan_reason"].get<std::string>().find("buy a call") != std::string::npos, true);
  CHECK(core_promote(root, "personal_rules", &err));
  J rules = site_export(root);
  CHECK(!banned(rules.dump()));
  CHECK_EQ(rules["production"]["name"].get<std::string>(), std::string("Rules Trader"));   // no code name yet
  CHECK_EQ(rules["production"]["model_kind"].get<std::string>(), std::string("rules"));   // "rules" backend is not AI
  CHECK(!rules["production"].contains("style"));
  CHECK_EQ(rules["host"]["running"].size(), std::size_t(1));
  CHECK_EQ(rules["candidate_cores"].get<int>(), 2);
  CHECK(rules.dump().find("personal") == std::string::npos);
}

// A rules core is published under its code name (core.json "public_name"): never its core name, style or owner
// (personal 12/08/2026), so a contributor's core can run and publish under a code name
TEST(site_export_publishes_code_name_not_owner) {
  TempDir d("ooa_test_site_code");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "jdoe_rules", J{{"model", {{"backend", "rules"}, {"style", "jdoe"}}}, {"underlyings", {"XYZ"}},
                                       {"windows", {"09:30-16:00"}}, {"every_min", 5},
                                       {"description", "jdoe fixed rules core"},
                                       {"public_name", "Falcon"}, {"public_description", "Fixed rules: jdoe's trend entries"},
                                       {"owner", {{"name", "Jane Doe"}, {"email", "jane.doe@example.com"}, {"phone", "555-0100"}}}}, &err));
  {
    std::ofstream j((fs::path(root) / "jdoe_rules" / "journal.jsonl").string());
    j << R"({"time": "2026-12-08T10:00:00", "event": "fill", "order_id": 1, "symbol": "XYZ261218C00100000", "intent": "BTO", "qty": 1, "price": 2.5, "fee": 0.65, "decision": {"method": "long call", "reason": "jdoe rules: Jane's trend turn"}})" "\n";
  }
  J x = site_export(root);
  std::string t = lower_copy(x.dump());
  CHECK_EQ(x["production"]["name"].get<std::string>(), std::string("Falcon"));
  CHECK_EQ(x["public_names"].get<int>(), 1);
  for(const char *w : {"jdoe", "jane", "doe", "example.com", "555-0100"}) CHECK(t.find(w) == std::string::npos);
  CHECK(t.find("trend entries") != std::string::npos);
  CHECK(t.find("trend turn") != std::string::npos);
}

// The one public AI trader (personal 12/08/2026): a candidate AI core marked "public_ai" is exported beside the rules
// production core as "AI Trader" in ooa_site_ai.json; unmarked AI cores stay private
TEST(site_export_ai_trader_beside_production) {
  TempDir d("ooa_test_site_aitr");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "personal_rules", J{{"model", {{"backend", "rules"}, {"style", "personal"}}}, {"underlyings", {"XYZ"}},
                                        {"windows", {"09:30-16:00"}}, {"every_min", 5}, {"public_name", "tshark"}}, &err));
  CHECK(core_add(root, "claude_code_ai", J{{"model", {{"backend", "claude_code"}, {"model", "claude-sonnet-5-5"}}}, {"underlyings", {"XYZ"}},
                                           {"windows", {"09:30-16:00"}}, {"every_min", 20}}, &err));
  CHECK(core_add(root, "gemini_ai_trader", J{{"model", {{"backend", "command"}, {"model", "gemini-3"}}}, {"underlyings", {"XYZ"}},
                                             {"windows", {"09:30-16:00"}}, {"every_min", 20}}, &err));
  CHECK(site_export_ai(root)["production"].is_null());          // nothing marked: no AI trader published
  {
    std::ifstream in((fs::path(root) / "claude_code_ai" / "core.json").string());
    J m = J::parse(in);
    m["public_ai"] = true;
    std::ofstream o((fs::path(root) / "claude_code_ai" / "core.json").string());
    o << m.dump(2);
    std::ofstream dl((fs::path(root) / "claude_code_ai" / "decisions.jsonl").string());
    dl << R"({"run": 1, "time": "2026-12-08T10:00:00", "ok": true, "plan_reason": "Claude: buy a call", "entries": []})" "\n";
  }
  J ai = site_export_ai(root);
  std::string t = lower_copy(ai.dump());
  CHECK_EQ(ai["production"]["name"].get<std::string>(), std::string("AI Trader"));
  CHECK_EQ(ai["core_role"].get<std::string>(), std::string("ai"));
  CHECK_EQ(ai["runs"].size(), std::size_t(1));
  for(const char *w : {"claude", "gemini", "sonnet", "personal"}) CHECK(t.find(w) == std::string::npos);
  CHECK_EQ(site_export(root)["production"]["name"].get<std::string>(), std::string("tshark"));
  CHECK(write_site_export(root, (d.dir / "web").string(), {}, &err));
  CHECK(fs::exists(d.dir / "web" / "ooa_site_ai.json"));
  {   // its code name, when set, is its public name (personal 12/08/2026)
    std::ifstream in((fs::path(root) / "claude_code_ai" / "core.json").string());
    J m = J::parse(in);
    m["public_name"] = "mako";
    std::ofstream o((fs::path(root) / "claude_code_ai" / "core.json").string());
    o << m.dump(2);
  }
  J named = site_export_ai(root);
  CHECK_EQ(named["production"]["name"].get<std::string>(), std::string("mako"));
  CHECK(lower_copy(named.dump()).find("claude") == std::string::npos);
  // An AI production core is the one AI trader: no second export
  CHECK(core_promote(root, "gemini_ai_trader", &err));
  CHECK(site_export_ai(root)["production"].is_null());
  CHECK_EQ(site_export(root)["production"]["name"].get<std::string>(), std::string("AI Trader"));
}

int main() { return ooa_test::run_all(); }

// A core busy in a model run holds its session lock for the whole run: the host's main loop (the poller's held
// strikes, the recorder's held contracts, the periodic snapshot) must not wait it out (12/04/2026)
TEST(cores_host_does_not_wait_out_a_model_run) {
  TempDir d("ooa_test_busy_core");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "slow", J{{"model", {{"backend", "command"}, {"command", {"sh", "-c", "sleep 3"}}, {"timeout_sec", 20}}},
                                 {"underlyings", {"XYZ"}}, {"windows", {"00:00-23:59"}}, {"every_min", 600}}, &err));
  std::vector<MarketRecord> day = flow_day();
  std::atomic<Timestamp> now{day.front().ts};
  CoreHost host(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  host.rescan();
  host.held_strikes();   // a first read while idle
  for(const MarketRecord &r : day) {
    now = r.ts;
    host.feed(r);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(500));   // the first underlying print started the run
  auto t0 = std::chrono::steady_clock::now();
  host.held_strikes();
  host.held_contracts();
  std::size_t due = host.snapshot_all();
  double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  CHECK(ms < 1000);
  CHECK_EQ(due, std::size_t(1));   // written once the run ends
  for(int i = 0; i < 100 && due; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    due = host.snapshot_due();
  }
  CHECK_EQ(due, std::size_t(0));
  host.stop_all();
}

// 12/08/2026: the personal checklist from OSA's feed bars, and the personal rules core's plan
TEST(feed_technicals_personal_checklist) {
  OsaFeedSymbol s;
  for(int i = 0; i < 60; i++) {   // 60 rising daily bars
    char d[16];
    std::snprintf(d, sizeof(d), "2026-%02d-%02d", 9 + i / 28, 1 + i % 28);
    s.daily[d] = OsaFeedBar{100.0 + i, 101.0 + i, 99.0 + i, 100.5 + i, 1000};
  }
  Timestamp start = et("2026-12-14T08:00:00");
  for(int i = 0; i < 40; i++) {   // 5 minute bars from 08:00 to 11:15, rising faster and faster
    double c = 160 + 0.01 * i * i;
    s.minutes[start / kNsPerSecond + i * 300] = OsaFeedBar{c - 0.1, c + 0.05, c - 0.2, c, 1000};
  }
  J t = feed_technicals(s, et("2026-12-14T11:20:00"));
  CHECK_EQ(t["5m"].value("state", ""), std::string("bull"));
  CHECK_EQ(t["5m"]["bars"].get<int>(), 40);
  CHECK(t["5m"]["checks"].value("ema9", false));
  CHECK(t["5m"]["checks"].value("sar", false));
  CHECK(t["5m"]["checks"].value("macd", false));   // the histogram over 0
  CHECK(t["5m"]["checks"].contains("vwap"));
  CHECK(!t["5m"]["checks"].contains("sma200"));   // under 200 bars: no check
  CHECK_EQ(t["15m"]["bars"].get<int>(), 14);
  CHECK_EQ(t["daily"].value("state", ""), std::string("bull"));
  CHECK(t["daily"].contains("atr14_pct"));
  CHECK(t["vwap"].get<double>() > 160);
  CHECK_EQ(t["5m"]["last_low"].get<double>(), 175.01);
  CHECK(feed_technicals(OsaFeedSymbol{}, et("2026-12-14T11:20:00")).is_null());
}
