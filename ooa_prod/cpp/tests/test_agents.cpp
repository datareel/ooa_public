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
#include "core_manifest.h"
#include "cores.h"
#include "host_settings.h"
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
    for(int i = 0; i < 100 && ch.empty(); i++) ch = host.rescan();   // a core in the middle of a run takes it at a later scan
    CHECK(ch.size() == 1 && ch[0].action == "updated");
    CHECK_EQ(host.underlyings().size(), std::size_t(2));
    for(std::size_t i = 5; i < 10; i++) {   // the second print reaches all three
      now = day[i].ts;
      host.feed(day[i]);
    }
    // The naked core's plan of this print is judged before it is removed: a core on its way out plans nothing more
    for(int i = 0; i < 1000 && slurp(d.dir / "cores" / "naked" / "decisions.jsonl").find("allow_naked_shorts is off") == std::string::npos; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    // Remove one, disable another: both stop; production cannot be removed
    CHECK(!core_remove(root, "dir", &err));
    CHECK(core_remove(root, "naked", &err));
    CHECK(fs::exists(d.dir / "cores" / "naked"));   // stays until the host stopped it
    CHECK(core_set_enabled(root, "prem", false, &err));
    ch = host.rescan();
    for(int i = 0; i < 100 && ch.size() < 3; i++)
      for(auto &x : host.rescan()) ch.push_back(x);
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
    // Killed right after its first fill (12/23/2026): the core starts again with that position, also when no snapshot
    // was written yet
    std::string cut, bare;
    std::stringstream ks(keep);
    while(std::getline(ks, line)) {
      cut += line + "\n";
      if(line.find("\"event\": \"snapshot\"") == std::string::npos) bare += line + "\n";
      if(line.find("\"event\": \"fill\"") != std::string::npos) break;
    }
    CHECK(cut.find("\"event\": \"fill\"") != std::string::npos);
    int k = 0;
    for(const std::string &text : {cut, bare}) {
      std::string root3 = (d.dir / ("killed" + std::to_string(k++))).string();
      fs::copy(root, root3, fs::copy_options::recursive);
      std::ofstream((fs::path(root3) / "dir" / "journal.jsonl").string(), std::ios::trunc) << text;
      CoreHost host3(root3, base_config(), default_options_prompt(), [&] { return now.load(); });
      auto ch3 = host3.rescan();
      CHECK(ch3.size() == 1 && ch3[0].detail == "resumed from its journal");
      Recovered rec;
      std::string rerr;
      CHECK(recover_journal_text(text, rec, &rerr));
      CHECK(!rec.ledger.open_instruments().empty());
    }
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

TEST(a_news_item_counts_once) {
  // the reader gave the items again (OSA moved to the other computer), and one of them corrected
  TempDir d("ooa_test_news_once");
  fs::create_directories(d.dir / "news" / "osa" / "items");
  const char *a = R"({"id":"a","symbols":["XYZ"],"time":"2026-12-14T19:00:00Z","title":"one","rating":"up_big"})";
  const char *b = R"({"id":"b","symbols":["XYZ"],"time":"2026-12-14T19:30:00Z","title":"two","rating":"up_big"})";
  const char *b2 = R"({"id":"b","symbols":["XYZ"],"time":"2026-12-14T19:30:00Z","title":"two, corrected","rating":"down_big"})";
  std::ofstream(d.dir / "news" / "osa" / "items" / "2026-12-13.jsonl") << a << "\n";
  std::ofstream(d.dir / "news" / "osa" / "items" / "2026-12-14.jsonl") << a << "\n" << b << "\n" << a << "\n" << b << "\n" << b2 << "\n";
  setenv("OOA_DATA", d.dir.string().c_str(), 1);
  AiTraderConfig c = stub_trader("nw", "directional");
  c.ai_policy = true;
  run_traders_replay({c}, [] { return std::unique_ptr<MarketDataSource>(new VectorSource(flow_day())); }, base_config(),
                     (d.dir / "traders").string(), default_options_prompt(), et("2026-12-14T15:00:00"));
  unsetenv("OOA_DATA");
  J ctx = J::parse(slurp(d.dir / "traders" / "nw" / "context" / "run_1.json"), nullptr, false);
  CHECK(ctx.is_object());
  CHECK_EQ(ctx["news"]["hot"].size(), std::size_t(1));
  CHECK_EQ(ctx["news"]["hot"][0]["items_6h"].get<int>(), 2);
  CHECK_EQ(ctx["news"]["hot"][0]["rated_up"].get<int>(), 1);
  CHECK_EQ(ctx["news"]["hot"][0]["rated_down"].get<int>(), 1);
  CHECK_EQ(ctx["news"]["hot"][0]["latest"].get<std::string>(), std::string("two, corrected"));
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
  CHECK(t.find("trend entries") == std::string::npos);   // its rules are private too (12/24/2026)
  CHECK(t.find("trend turn") == std::string::npos);
}

// A rules core's rules stay private (12/24/2026): no description of its own and no trade, run or exit reason in the
// export, while its results stay whole; an AI core's reasons are still published. Scratch folder only.
TEST(site_export_keeps_a_rules_cores_reasons_private) {
  TempDir d("ooa_test_site_private");
  std::string root = (d.dir / "cores").string();
  std::string err;
  CHECK(core_add(root, "a_rules", J{{"model", {{"backend", "rules"}, {"style", "personal"}}}, {"underlyings", {"XYZ"}},
                                    {"windows", {"09:30-16:00"}}, {"every_min", 5}, {"public_name", "tshark"},
                                    {"description", "SECRET-A own text"}, {"public_description", "SECRET-B never above VWAP"}}, &err));
  CHECK(core_add(root, "an_ai", J{{"model", {{"backend", "command"}, {"model", "m"}}}, {"underlyings", {"XYZ"}},
                                  {"windows", {"09:30-16:00"}}, {"every_min", 20}, {"public_ai", true}}, &err));
  for(const char *c : {"a_rules", "an_ai"}) {
    std::ofstream j((fs::path(root) / c / "journal.jsonl").string());
    j << R"({"time": "2026-12-07T10:00:00", "event": "fill", "order_id": 1, "symbol": "XYZ261218C00100000", "intent": "BTO", "qty": 1, "price": 2.5, "fee": 0.65, "decision": {"run": 1, "method": "calls", "reason": "SECRET-C stop tier 3%"}})" "\n"
      << R"({"time": "2026-12-07T11:00:00", "event": "fill", "order_id": 2, "symbol": "XYZ261218C00100000", "intent": "STC", "qty": 1, "price": 3.0, "fee": 0.65, "realized": 50, "decision": {"entry_order": 1, "exit": "plan exit: SECRET-D trend turned"}})" "\n"
      << R"({"time": "2026-12-07T12:00:00", "event": "fill", "order_id": 3, "symbol": "XYZ261218C00100000", "intent": "BTO", "qty": 1, "price": 2.5, "fee": 0.65, "decision": {"reason": "SECRET-C alone"}})" "\n"
      << R"({"time": "2026-12-07T13:00:00", "event": "fill", "order_id": 4, "symbol": "XYZ261218C00100000", "intent": "STC", "qty": 1, "price": 2.0, "fee": 0.65, "realized": -50, "decision": {"entry_order": 3, "exit": "stop loss"}})" "\n";
    std::ofstream dl((fs::path(root) / c / "decisions.jsonl").string());
    dl << R"({"run": 1, "time": "2026-12-07T10:00:00", "ok": true, "plan_reason": "SECRET-E calls wait: 0.12% over VWAP", "entries": [{"status": "placed"}]})" "\n";
  }
  CHECK(core_promote(root, "a_rules", &err));
  CHECK(write_site_export(root, (d.dir / "web").string(), {}, &err));
  auto file = [&](const char *n) {
    std::ifstream in((d.dir / "web" / n).string());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  std::string text = file("ooa_site.json");
  CHECK(text.find("SECRET") == std::string::npos);
  CHECK(text.find("\"reason\"") == std::string::npos);
  CHECK(text.find("plan_reason") == std::string::npos);
  J x = J::parse(text, nullptr, false);
  CHECK(x.is_object());
  CHECK_EQ(x["production"]["name"].get<std::string>(), std::string("tshark"));
  CHECK_EQ(x["production"]["description"].get<std::string>(), std::string("Fixed rules options trader: no AI, the same rules every run"));
  CHECK_EQ(x["trades"].size(), std::size_t(4));                         // newest first
  CHECK_EQ(x["trades"][3]["decision"]["method"].get<std::string>(), std::string("calls"));
  CHECK(!x["trades"][1].contains("decision"));                          // nothing public is left of it
  CHECK_EQ(x["runs"][0]["entries"].get<int>(), 1);
  const J &rt = x["validation"]["round_trips"];
  CHECK_EQ(rt.size(), std::size_t(2));
  CHECK_EQ(rt[0]["method"].get<std::string>(), std::string("calls"));
  CHECK_EQ(rt[0]["net"].get<double>(), 48.7);
  CHECK_EQ(rt[0]["closed_reasons"][0].get<std::string>(), std::string("plan exit"));
  CHECK_EQ(rt[1]["closed_reasons"][0].get<std::string>(), std::string("stop loss"));
  std::string ai = file("ooa_site_ai.json");                            // the AI trader's reasons stay public
  for(const char *w : {"SECRET-C", "SECRET-D", "SECRET-E"}) CHECK(ai.find(w) != std::string::npos);
  CHECK(ai.find("SECRET-A") == std::string::npos);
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

// 12/14/2026: the 09:30 restart. A restored entry is priced by the 30% vol model until its option quote arrives;
// that guess must not fire the stop, and once a real quote shows the stop crossed the close must go out and fill
// (before the fix the model price fired the stop, the long leg had no quote, the entry was "left to expire" and stayed
// closing with no order, so its stop never ran again)
namespace {
void long_call_core(const TempDir &d, const std::string &root, const char *contract, int sl) {
  fs::path agent = d.dir / "agent.sh";   // buys one call once, then holds
  std::ofstream(agent) << "#!/bin/sh\n"
                          "if [ -f \"" << (d.dir / "bought").string() << "\" ]; then echo '{\"entries\": []}' > \"$2\"; exit 0; fi\n"
                          "touch \"" << (d.dir / "bought").string() << "\"\n"
                          "echo '{\"entries\": [{\"legs\": [{\"symbol\": \"" << contract << "\", \"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 1, "
                          "\"take_profit_pct\": 200, \"stop_loss_pct\": " << sl << ", \"reason\": \"[long call] test\"}]}' > \"$2\"\n";
  fs::permissions(agent, fs::perms::owner_all);
  std::string err;
  CHECK(core_add(root, "lc", J{{"model", {{"backend", "command"}, {"command", {agent.string(), "{context_file}", "{decision_file}"}}}},
                                {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 30}}, &err));
}

// Run a first host over `day` (the call is bought), keep its journal as a live stop leaves it (up to the first close)
void open_then_stop(const std::string &root, const fs::path &jp, const std::vector<MarketRecord> &day) {
  std::atomic<Timestamp> now{day.front().ts};
  {
    CoreHost host(root, base_config(), default_options_prompt(), [&] { return now.load(); });
    host.rescan();
    for(const MarketRecord &r : day) {
      now = r.ts;
      host.feed(r);
    }
    host.stop_all();
  }
  std::string all = slurp(jp), keep;
  std::stringstream ss(all);
  std::string line;
  while(std::getline(ss, line)) {
    keep += line + "\n";
    if(line.find("\"end_of_day\"") != std::string::npos) break;
  }
  std::ofstream(jp.string(), std::ios::trunc) << keep;
}

std::size_t count_of(const std::string &s, const std::string &what) {
  std::size_t n = 0;
  for(std::size_t p = 0; (p = s.find(what, p)) != std::string::npos; p++) n++;
  return n;
}
}  // namespace

TEST(restart_model_price_does_not_fire_stop) {
  TempDir d("ooa_test_restart_model_stop");
  std::string root = (d.dir / "cores").string();
  long_call_core(d, root, C100, 30);   // bought at the 2.10 ask, stop at mid 1.47
  fs::path jp = d.dir / "cores" / "lc" / "journal.jsonl";
  open_then_stop(root, jp, {opt("2026-12-14T10:00:00", C100, "2.00", "2.10", 50, 50, 1000, 900), und("2026-12-14T10:00:00", "XYZ", "100")});
  CHECK_EQ(count_of(slurp(jp), "\"intent\": \"BTO\""), std::size_t(2));   // the order and its fill
  std::vector<MarketRecord> next = {
      und("2026-12-15T09:30:05", "XYZ", "92"),   // no option quote yet: the model prices the call near 0.4, under the stop
      opt("2026-12-15T09:35:00", C100, "1.95", "2.05", 50, 50, 1000, 900), und("2026-12-15T09:35:00", "XYZ", "100"),   // real: 2.00
      opt("2026-12-15T10:00:00", C100, "0.50", "0.60", 50, 50, 1000, 900), und("2026-12-15T10:00:00", "XYZ", "92")};   // real: 0.55
  std::atomic<Timestamp> now{next.front().ts};
  CoreHost host2(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  host2.rescan();
  for(std::size_t i = 0; i < next.size(); i++) {
    now = next[i].ts;
    host2.feed(next[i]);
  }
  host2.stop_all();
  // (The host's queue is asynchronous, so only the end state is checked.) Neither the model price at 09:30 nor the
  // real 2.00 at 09:35 is a stop; the real 0.55 at 10:00 is: one stop, sent once, filled at the 0.50 bid
  std::string dec = slurp(d.dir / "cores" / "lc" / "decisions.jsonl");
  CHECK_EQ(count_of(dec, "\"exit\":\"stop loss\""), std::size_t(1));
  CHECK_EQ(count_of(dec, "\"state\":\"deferred\""), std::size_t(0));
  CHECK(dec.find("\"exit\":\"stop loss\",\"exit_order\"") != std::string::npos);
  std::string j = slurp(jp);
  CHECK_EQ(count_of(j, "\"event\": \"fill\", \"ts\""), std::size_t(2));   // the buy and the one sell
  CHECK(j.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 0.5") != std::string::npos);
}

TEST(restart_deferred_close_retried_on_quote) {
  // The expiry day close falls due before the restored call has a quote: the close waits (logged once as deferred)
  // and goes out at the first real quote, instead of the call being left to expire unsold
  TempDir d("ooa_test_restart_deferred_close");
  std::string root = (d.dir / "cores").string();
  const char *c15 = "XYZ261215C00100000";
  long_call_core(d, root, c15, 90);
  fs::path jp = d.dir / "cores" / "lc" / "journal.jsonl";
  open_then_stop(root, jp, {opt("2026-12-14T10:00:00", c15, "2.00", "2.10", 50, 50, 1000, 900), und("2026-12-14T10:00:00", "XYZ", "101")});
  std::vector<MarketRecord> next = {und("2026-12-15T15:31:00", "XYZ", "101"), und("2026-12-15T15:32:00", "XYZ", "101"),
                                    opt("2026-12-15T15:33:00", c15, "1.00", "1.05", 50, 50, 1000, 900), und("2026-12-15T15:33:00", "XYZ", "101")};
  std::atomic<Timestamp> now{next.front().ts};
  CoreHost host2(root, base_config(), default_options_prompt(), [&] { return now.load(); });
  host2.rescan();
  for(std::size_t i = 0; i < next.size(); i++) {
    now = next[i].ts;
    host2.feed(next[i]);
  }
  host2.stop_all();
  std::string dec = slurp(d.dir / "cores" / "lc" / "decisions.jsonl");
  CHECK_EQ(count_of(dec, "\"state\":\"deferred\""), std::size_t(1));   // 15:31 and 15:32: logged once, not every cycle
  CHECK(dec.find("\"exit\":\"expiry day close\",\"exit_order\"") != std::string::npos);
  CHECK(slurp(jp).find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1") != std::string::npos);
}

// 12/14/2026 loss fixes: each is a core.json setting whose legacy value keeps the behavior before it
namespace {
// A core whose agent places one entry (the JSON `entry`) on its first run, then holds; `extra`: settings
void one_entry_core(const TempDir &d, const std::string &root, const std::string &entry, const J &extra) {
  fs::path agent = d.dir / "agent.sh";
  std::ofstream(agent) << "#!/bin/sh\n"
                          "if [ -f \"" << (d.dir / "bought").string() << "\" ]; then echo '{\"entries\": []}' > \"$2\"; exit 0; fi\n"
                          "touch \"" << (d.dir / "bought").string() << "\"\n"
                          "cp \"$3\" \"" << (d.dir / "prompt_seen.md").string() << "\" 2>/dev/null\n"
                          "echo '{\"entries\": [" << entry << "]}' > \"$2\"\n";
  fs::permissions(agent, fs::perms::owner_all);
  J m = {{"model", {{"backend", "command"}, {"command", {agent.string(), "{context_file}", "{decision_file}", "{prompt_file}"}}}},
         {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 600}};
  for(auto it = extra.begin(); it != extra.end(); ++it) m[it.key()] = *it;
  std::string err;
  CHECK(core_add(root, "fx", m, &err));
}

// Run a host over the records, return (decisions.jsonl, journal.jsonl)
std::pair<std::string, std::string> run_core(const TempDir &d, const std::string &root, const std::vector<MarketRecord> &recs,
                                             const SessionConfig &base = base_config()) {
  std::atomic<Timestamp> now{recs.front().ts};
  {
    CoreHost host(root, base, default_options_prompt(), [&] { return now.load(); });
    host.rescan();
    for(const MarketRecord &r : recs) {
      now = r.ts;
      host.feed(r);
      std::this_thread::sleep_for(std::chrono::milliseconds(r.ts == recs.front().ts ? 300 : 20));   // the first run
    }
    host.stop_all();
  }
  return {slurp(d.dir / "cores" / "fx" / "decisions.jsonl"), slurp(d.dir / "cores" / "fx" / "journal.jsonl")};
}

const char *kLongCall = "{\"legs\": [{\"symbol\": \"XYZ261218C00100000\", \"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 1, "
                        "\"take_profit_pct\": 200, \"stop_loss_pct\": 30, \"reason\": \"[long call] test\"}";

std::vector<MarketRecord> at(const char *t, const char *bid, const char *ask) {
  return {opt(t, C100, bid, ask, 50, 50, 1000, 900), und(t, "XYZ", "100")};
}
std::vector<MarketRecord> cat(std::vector<std::vector<MarketRecord>> parts) {
  std::vector<MarketRecord> all;
  for(auto &p : parts) all.insert(all.end(), p.begin(), p.end());
  return all;
}
}  // namespace

TEST(loss_fix_settings_parse_and_legacy_defaults) {
  AiTraderConfig legacy = trader_config_from_json(J{{"name", "x"}});
  CHECK_EQ(legacy.last_entry_min, -1);
  CHECK_EQ(legacy.flat_by_min, -1);
  CHECK_EQ(legacy.tp_sl_basis, std::string("paid"));
  CHECK(!legacy.combo_width_cap);
  CHECK_EQ(legacy.exit_style, std::string("market"));
  CHECK_EQ(legacy.credit_stop_max_ratio, 0.0);
  CHECK(legacy.prompt_notes.empty());
  CHECK_EQ(legacy.chain_expiries, 3);
  AiTraderConfig c = trader_config_from_json(J{{"last_entry", "14:30"}, {"flat_by", "15:45"}, {"tp_sl_basis", "mid"}, {"combo_width_cap", true},
                                               {"exit_style", "mid_walk"}, {"exit_walk_steps", 4}, {"exit_walk_sec", 15},
                                               {"credit_stop_max_ratio", 1.0}, {"prompt_notes", "prefer verticals"}, {"chain_expiries", 12}});
  CHECK_EQ(c.last_entry_min, 14 * 60 + 30);
  CHECK_EQ(c.flat_by_min, 15 * 60 + 45);
  CHECK_EQ(c.tp_sl_basis, std::string("mid"));
  CHECK(c.combo_width_cap);
  CHECK_EQ(c.exit_style, std::string("mid_walk"));
  CHECK_EQ(c.exit_walk_steps, 4);
  CHECK_EQ(c.exit_walk_sec, 15);
  CHECK_EQ(c.credit_stop_max_ratio, 1.0);
  CHECK_EQ(c.prompt_notes.size(), std::size_t(1));
  CHECK_EQ(c.chain_expiries, 12);
  // Legacy spellings and bad values turn a setting off
  AiTraderConfig off = trader_config_from_json(J{{"last_entry", ""}, {"flat_by", "25:00"}, {"tp_sl_basis", "x"}, {"exit_style", "market"}});
  CHECK_EQ(off.last_entry_min, -1);
  CHECK_EQ(off.flat_by_min, -1);
  CHECK_EQ(off.tp_sl_basis, std::string("paid"));
  CHECK_EQ(parse_hhmm("9:45"), 9 * 60 + 45);
  CHECK_EQ(parse_hhmm("14:30x"), -1);
}

TEST(loss_fix_flat_by_and_last_entry) {
  auto recs = cat({at("2026-12-14T10:00:00", "2.00", "2.10"), at("2026-12-14T15:44:00", "2.20", "2.30"), at("2026-12-14T15:46:00", "2.20", "2.30")});
  {   // legacy: held overnight
    TempDir d("ooa_test_flat_legacy");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, J::object());
    auto r = run_core(d, root, recs);
    CHECK_EQ(count_of(r.second, "\"intent\": \"STC\""), std::size_t(0));
  }
  {   // flat_by 15:45: sold at the 15:46 bid, not at 15:44
    TempDir d("ooa_test_flat_by");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, J{{"flat_by", "15:45"}});
    auto r = run_core(d, root, recs);
    CHECK_EQ(count_of(r.first, "\"exit\":\"flat by 15:45\",\"exit_order\""), std::size_t(1));
    CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 2.2") != std::string::npos);
  }
  {   // last_entry 09:45: the 10:00 entry is refused
    TempDir d("ooa_test_last_entry");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, J{{"last_entry", "09:45"}});
    auto r = run_core(d, root, recs);
    CHECK(r.first.find("no new entries from 09:45 (last_entry)") != std::string::npos);
    CHECK_EQ(count_of(r.second, "\"event\": \"fill\""), std::size_t(0));
  }
}

// ---- 12/22/2026: the simulator's findings ----
namespace {
SessionConfig aged() {
  SessionConfig c = base_config();
  c.max_quote_age_sec = 60;
  c.max_stock_age_sec = 180;
  return c;
}
MarketRecord made(MarketRecord r, const char *t) {   // the poll answered, the exchange quote is from t
  r.quote_ts = et(t);
  return r;
}
MarketRecord polled(MarketRecord r, UnderlyingQuote::Poll p) {
  r.poll = p;
  return r;
}
}  // namespace

// Finding 1: no entry on a stale quote; a held entry's stop waits (said once), and works again at the first fresh quote
TEST(stale_quotes_block_entries_and_hold_the_stop) {
  {
    TempDir d("ooa_test_stale_entry");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, J::object());
    auto r = run_core(d, root, {made(opt("2026-12-14T10:05:45", C100, "2.00", "2.10", 50, 50, 1000, 900), "2026-12-14T10:00:00"),
                                und("2026-12-14T10:05:45", "XYZ", "100")}, aged());
    CHECK(r.first.find("stale quote XYZ261218C00100000 345s") != std::string::npos);
    CHECK_EQ(count_of(r.second, "\"event\": \"order\""), std::size_t(0));
    J ctx = J::parse(slurp(d.dir / "cores" / "fx" / "context" / "run_1.json"));
    CHECK(ctx["underlyings"][0]["chain"][0].value("stale", false));
    CHECK_EQ(ctx["underlyings"][0]["chain"][0].value("quote_age_sec", 0.0), 345.0);
  }
  TempDir d("ooa_test_stale_stop");
  std::string root = (d.dir / "cores").string();
  one_entry_core(d, root, kLongCall, J::object());   // bought at 2.10, stop at 1.47
  auto recs = cat({at("2026-12-14T10:00:00", "2.00", "2.10"),
                   // frozen under the stop for two polls: not judged
                   {made(opt("2026-12-14T10:10:00", C100, "1.00", "1.10", 50, 50, 1000, 900), "2026-12-14T10:05:00"), und("2026-12-14T10:10:00", "XYZ", "95")},
                   {made(opt("2026-12-14T10:10:15", C100, "1.00", "1.10", 50, 50, 1000, 900), "2026-12-14T10:05:00"), und("2026-12-14T10:10:15", "XYZ", "95")},
                   at("2026-12-14T10:10:30", "1.20", "1.30")});
  auto r = run_core(d, root, recs, aged());
  CHECK_EQ(count_of(r.first, "\"state\":\"waiting\""), std::size_t(1));
  CHECK_EQ(count_of(r.first, "\"state\":\"resumed\""), std::size_t(1));
  CHECK_EQ(count_of(r.first, "\"exit\":\"stop loss\""), std::size_t(1));
  CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.2") != std::string::npos);   // the fresh bid
}

// An exit that must go (flat_by, expiry) is sent on stale quotes, waits, and fills at the first fresh one
TEST(forced_exit_waits_for_a_fresh_quote) {
  TempDir d("ooa_test_stale_flat");
  std::string root = (d.dir / "cores").string();
  one_entry_core(d, root, kLongCall, J{{"flat_by", "15:45"}});
  auto r = run_core(d, root, cat({at("2026-12-14T10:00:00", "2.00", "2.10"), {und("2026-12-14T15:46:00", "XYZ", "100")},
                                  {und("2026-12-14T15:46:15", "XYZ", "100")}, at("2026-12-14T15:46:30", "2.20", "2.30")}), aged());
  CHECK_EQ(count_of(r.first, "\"exit\":\"flat by 15:45\""), std::size_t(1));
  CHECK_EQ(count_of(r.second, "\"event\": \"quote_stale\""), std::size_t(1));
  CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 2.2") != std::string::npos);
}

// Finding 2: a core decides once a poll, when the poll's option quotes are in
TEST(core_decides_on_the_complete_poll) {
  using P = UnderlyingQuote::Poll;
  auto poll = [](const char *t, const char *bid, const char *ask) {
    return std::vector<MarketRecord>{polled(und(t, "XYZ", "100"), P::More), opt(t, C100, bid, ask, 50, 50, 1000, 900),
                                     polled(und(t, "OTHER", "50"), P::Complete)};   // the closing record may be another core's name
  };
  TempDir d("ooa_test_poll_complete");
  std::string root = (d.dir / "cores").string();
  one_entry_core(d, root, kLongCall, J{{"windows", {"10:01-16:00"}}});
  auto r = run_core(d, root, cat({poll("2026-12-14T10:00:45", "2.00", "2.10"), poll("2026-12-14T10:01:00", "3.00", "3.10")}), aged());
  J ctx = J::parse(slurp(d.dir / "cores" / "fx" / "context" / "run_1.json"));
  CHECK_EQ(ctx["underlyings"][0]["chain"][0].value("bid", 0.0), 3.0);   // this poll's book, not the one before
  CHECK(r.second.find("\"intent\": \"BTO\", \"qty\": 1, \"price\": 3.1") != std::string::npos);
  CHECK_EQ(count_of(slurp(d.dir / "cores" / "fx" / "runs.log"), " run 1 "), std::size_t(1));
}

// Finding 4: from the expiry close time no entry that expires today; later expiries still go in
TEST(no_same_day_expiry_entry_after_the_expiry_close) {
  auto status = [](const char *t, const char *occ) {
    TempDir d("ooa_test_0dte");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, std::string("{\"legs\": [{\"symbol\": \"") + occ + "\", \"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 1, \"reason\": \"[t] t\"}", J::object());
    auto r = run_core(d, root, {opt(t, occ, "1.00", "1.10", 50, 50, 1000, 900), und(t, "XYZ", "100")});
    J dec = J::parse(r.first.substr(0, r.first.find('\n')));
    return dec["entries"][0].value("status", "") + "|" + dec["entries"][0].value("why", "");
  };
  CHECK_EQ(status("2026-12-18T15:29:00", "XYZ261218C00100000"), std::string("filled|"));
  CHECK_EQ(status("2026-12-18T15:31:00", "XYZ261218C00100000"),
           std::string("refused|XYZ261218C00100000 expires today, after the expiry close time (15:30)"));
  CHECK_EQ(status("2026-12-18T15:31:00", "XYZ261221C00100000"), std::string("filled|"));
  // An early close (12/24/2026, 1:00 PM): 12:30
  CHECK_EQ(status("2026-12-24T12:29:00", "XYZ261224C00100000"), std::string("filled|"));
  CHECK_EQ(status("2026-12-24T12:31:00", "XYZ261224C00100000"),
           std::string("refused|XYZ261224C00100000 expires today, after the expiry close time (12:30)"));
}

// Finding 5: a KILL on a core that holds a position stops its plans and entries, not its exits, and not the other cores
TEST(kill_switch_on_a_core_with_an_open_position) {
  TempDir d("ooa_test_kill_open");
  std::string root = (d.dir / "cores").string();
  fs::path agent = d.dir / "agent.sh";   // one more call at every run, one mark per run
  std::ofstream(agent) << "#!/bin/sh\necho x >> \"$1.ran\"\necho '{\"entries\": [" << kLongCall << "]}' > \"$2\"\n";
  fs::permissions(agent, fs::perms::owner_all);
  std::string err;
  for(const char *n : {"killme", "other"})
    CHECK(core_add(root, n, J{{"model", {{"backend", "command"}, {"command", {agent.string(), "{context_file}", "{decision_file}"}}}},
                              {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 5}}, &err));
  std::atomic<Timestamp> now{et("2026-12-18T10:00:00")};
  CoreHost host(root, aged(), default_options_prompt(), [&] { return now.load(); });
  host.rescan();
  auto feed = [&](const std::vector<MarketRecord> &recs) {
    for(const MarketRecord &r : recs) {
      now = r.ts;
      host.feed(r);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
  };
  auto fills = [&](const char *n, const char *intent) {
    return count_of(slurp(d.dir / "cores" / n / "journal.jsonl"), std::string("\"intent\": \"") + intent + "\", \"qty\": 1, \"price\"");
  };
  feed(at("2026-12-18T10:00:00", "2.00", "2.10"));
  CHECK_EQ(fills("killme", "BTO"), std::size_t(1));
  std::ofstream(d.dir / "cores" / "killme" / "KILL") << "test\n";
  feed(at("2026-12-18T10:10:00", "2.00", "2.10"));
  feed(at("2026-12-18T10:20:00", "2.00", "2.10"));
  CHECK_EQ(fills("killme", "BTO"), std::size_t(1));   // no new entry
  CHECK_EQ(fills("other", "BTO"), std::size_t(3));    // the other core trades on
  feed(at("2026-12-18T15:31:00", "2.20", "2.30"));    // expiry day: the killed core's position is still closed
  CHECK_EQ(fills("killme", "STC"), std::size_t(1));
  CHECK(slurp(d.dir / "cores" / "killme" / "decisions.jsonl").find("\"exit\":\"expiry day close\"") != std::string::npos);
  CHECK(slurp(d.dir / "cores" / "killme" / "runs.log").find("skipped: killed (test)") != std::string::npos);
  host.stop_all();
}

// An entry still waiting to fill when its close time comes is cancelled: it would be bought only to be closed at once
TEST(waiting_entry_is_cancelled_at_the_close_time) {
  auto run = [](const char *occ, const J &set, const char *before, const char *after) {
    TempDir d("ooa_test_waiting_entry");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, std::string("{\"legs\": [{\"symbol\": \"") + occ + "\", \"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 1, "
                            "\"limit\": 1.00, \"reason\": \"[t] t\"}", set);
    // The limit is under the ask until the last quote
    auto r = run_core(d, root, {opt(before, occ, "1.00", "1.10", 50, 50, 1000, 900), und(before, "XYZ", "100"), und(after, "XYZ", "100"),
                                opt("2026-12-18T15:50:00", occ, "0.80", "0.90", 50, 50, 1000, 900), und("2026-12-18T15:50:00", "XYZ", "100")});
    return std::to_string(count_of(r.second, "\"event\": \"cancelled\"")) + "|" + std::to_string(count_of(r.second, "\"event\": \"fill\""));
  };
  CHECK_EQ(run("XYZ261218C00100000", J::object(), "2026-12-18T15:25:00", "2026-12-18T15:30:10"), std::string("1|0"));
  CHECK_EQ(run("XYZ261221C00100000", J::object(), "2026-12-18T15:25:00", "2026-12-18T15:30:10"), std::string("0|1"));   // a later expiry goes on waiting
  CHECK_EQ(run("XYZ261221C00100000", J{{"flat_by", "15:45"}}, "2026-12-18T15:25:00", "2026-12-18T15:45:10"), std::string("1|0"));
}

// Finding 6: an entry filled only in part (the displayed size) and stopped out asked to sell all it had ordered: "not
// enough long contracts to close", at every event, while the rest of the entry could still fill. The exit now cancels
// the rest and sells what is held
TEST(exit_of_a_partly_filled_entry) {
  TempDir d("ooa_test_partial_exit");
  std::string root = (d.dir / "cores").string();
  one_entry_core(d, root, "{\"legs\": [{\"symbol\": \"XYZ261218C00100000\", \"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 5, "
                          "\"limit\": 2.10, \"take_profit_pct\": 200, \"stop_loss_pct\": 30, \"reason\": \"[long call] test\"}", J::object());
  auto r = run_core(d, root, {opt("2026-12-14T10:00:00", C100, "2.00", "2.10", 50, 2, 1000, 900), und("2026-12-14T10:00:00", "XYZ", "100"),
                              // under the stop, with no size on the ask: the rest of the entry stays open
                              opt("2026-12-14T10:10:00", C100, "1.00", "1.10", 50, 0, 1000, 900), und("2026-12-14T10:10:00", "XYZ", "95"),
                              opt("2026-12-14T10:10:15", C100, "1.00", "1.10", 50, 50, 1000, 900), und("2026-12-14T10:10:15", "XYZ", "95")});
  CHECK_EQ(count_of(r.second, "not enough long contracts to close"), std::size_t(0));
  CHECK_EQ(count_of(r.second, "\"intent\": \"BTO\", \"qty\": 2, \"price\": 2.1"), std::size_t(1));
  CHECK_EQ(count_of(r.second, "\"intent\": \"STC\", \"qty\": 2, \"price\": 1"), std::size_t(1));
  CHECK_EQ(count_of(r.second, "\"event\": \"fill\""), std::size_t(2));   // nothing bought after the stop
  CHECK_EQ(count_of(r.second, "\"event\": \"cancelled\""), std::size_t(1));
}

TEST(loss_fix_tp_sl_basis_mid) {
  // Bought at the 2.10 ask, mid 2.05, stop 30%: paid basis stops at a mark <= 1.47, mid basis at <= 1.435
  auto recs = cat({at("2026-12-14T10:00:00", "2.00", "2.10"), at("2026-12-14T10:30:00", "1.40", "1.50"), at("2026-12-14T11:00:00", "1.35", "1.45")});
  {
    TempDir d("ooa_test_basis_paid");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, J::object());
    auto r = run_core(d, root, recs);
    CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.4") != std::string::npos);   // 10:30
    CHECK(r.first.find("\"entry_mid\":2.05") != std::string::npos);   // recorded either way
  }
  {
    TempDir d("ooa_test_basis_mid");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, J{{"tp_sl_basis", "mid"}});
    auto r = run_core(d, root, recs);
    CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.35") != std::string::npos);   // 11:00
    CHECK_EQ(count_of(r.second, "\"intent\": \"STC\""), std::size_t(2));   // the order and its one fill
  }
}

TEST(loss_fix_credit_stop_max_ratio) {
  // A call credit spread: sell C100 at 2.00, buy C105 at 0.90: credit 1.10, take profit 50, stop 200. At C100 mid 2.55,
  // C105 mid 0.85 it is down 0.60 (55% of the credit): no stop at 200, a stop with the ratio 1 (stop <= 50%)
  std::string entry = "{\"legs\": [{\"symbol\": \"XYZ261218C00100000\", \"intent\": \"STO\", \"ratio\": 1}, {\"symbol\": \"XYZ261218C00105000\", "
                      "\"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 1, \"take_profit_pct\": 50, \"stop_loss_pct\": 200, \"reason\": \"[credit] test\"}";
  auto q = [](const char *t, const char *b1, const char *a1, const char *b2, const char *a2) {
    return std::vector<MarketRecord>{opt(t, C100, b1, a1, 50, 50, 1000, 900), opt(t, C105, b2, a2, 50, 50, 1000, 900), und(t, "XYZ", "100")};
  };
  auto recs = cat({q("2026-12-14T10:00:00", "2.00", "2.10", "0.80", "0.90"), q("2026-12-14T10:30:00", "2.50", "2.60", "0.80", "0.90")});
  for(int ratio : {0, 1}) {
    TempDir d(ratio ? "ooa_test_credit_ratio" : "ooa_test_credit_legacy");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, entry, ratio ? J{{"credit_stop_max_ratio", 1.0}} : J::object());
    auto r = run_core(d, root, recs);
    CHECK_EQ(count_of(r.first, "\"exit\":\"stop loss\""), std::size_t(ratio ? 1 : 0));
  }
}

TEST(loss_fix_exit_mid_walk) {
  // Stop at 10:30 with the call at 1.20 / 1.40 (mid 1.30). Two steps, 20 s apart: a limit at 1.30, then 1.25, then a
  // market order at the 1.20 bid; when the bid comes up to the limit it fills there instead
  auto base = cat({at("2026-12-14T10:00:00", "2.00", "2.10"), at("2026-12-14T10:30:00", "1.20", "1.40")});
  J walk = {{"exit_style", "mid_walk"}, {"exit_walk_steps", 2}, {"exit_walk_sec", 20}};
  {
    TempDir d("ooa_test_walk_market");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, walk);
    auto r = run_core(d, root, cat({base, {und("2026-12-14T10:30:10", "XYZ", "100"), und("2026-12-14T10:30:25", "XYZ", "100"),
                                           und("2026-12-14T10:30:50", "XYZ", "100")}}));
    CHECK(r.first.find("\"limit\":1.3,") != std::string::npos);
    CHECK(r.first.find("\"limit\":1.25,") != std::string::npos);
    CHECK_EQ(count_of(r.second, "\"event\": \"cancelled\""), std::size_t(2));
    CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.2,") != std::string::npos);
    CHECK_EQ(count_of(r.second, "\"event\": \"fill\""), std::size_t(2));
  }
  {
    TempDir d("ooa_test_walk_limit");
    std::string root = (d.dir / "cores").string();
    one_entry_core(d, root, kLongCall, walk);
    auto r = run_core(d, root, cat({base, at("2026-12-14T10:30:10", "1.30", "1.40")}));
    CHECK(r.second.find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.3,") != std::string::npos);
    CHECK_EQ(count_of(r.second, "\"event\": \"cancelled\""), std::size_t(0));
  }
}

TEST(loss_fix_combo_payoff_cap) {
  // Buying back a 100 / 105 call spread can never cost more than its $5 width; selling one never costs money
  auto mk = [](std::vector<std::pair<const char *, Intent>> legs) {
    Order o;
    o.quantity = 1;
    for(auto &l : legs) o.legs.push_back(OrderLeg{occ(l.first), l.second, 1});
    o.contract = o.legs.front().contract;
    return o;
  };
  auto qu = [](const char *s, const char *b, const char *a) {
    QuoteUpdate q;
    q.contract = occ(s);
    q.bid = usd(b);
    q.ask = usd(a);
    q.bid_size = q.ask_size = 50;
    return q;
  };
  Order back = mk({{C100, Intent::BTC}, {C105, Intent::STC}});
  QuoteUpdate a = qu(C100, "6.00", "7.00"), b = qu(C105, "1.00", "1.20");
  FillConfig f;
  CHECK_EQ(simulate_combo(back, {&a, &b}, f).net, usd("6.00"));   // legacy: past the width
  f.combo_payoff_cap = true;
  ComboFill cf = simulate_combo(back, {&a, &b}, f);
  CHECK_EQ(cf.net, usd("5.00"));
  CHECK_EQ(cf.leg_prices[0], usd("7.00"));
  CHECK_EQ(cf.leg_prices[1], usd("2.00"));
  Order sell = mk({{C100, Intent::STC}, {C105, Intent::BTC}});
  QuoteUpdate c = qu(C100, "1.00", "1.10"), e = qu(C105, "1.40", "1.50");
  CHECK_EQ(simulate_combo(sell, {&c, &e}, f).net, usd("0.00"));
  f.combo_payoff_cap = false;
  CHECK_EQ(simulate_combo(sell, {&c, &e}, f).net, usd("0.50"));
  // Inside the range: untouched; a naked or calendar combo: no cap
  f.combo_payoff_cap = true;
  QuoteUpdate g = qu(C100, "2.00", "2.10"), h = qu(C105, "0.80", "0.90");
  CHECK_EQ(simulate_combo(back, {&g, &h}, f).net, usd("1.30"));
  Price lo = 0, hi = 0;
  CHECK(!combo_payoff_range(mk({{C100, Intent::BTO}, {P95, Intent::STO}}), lo, hi));   // a long call: unbounded above
  CHECK(combo_payoff_range(mk({{C100, Intent::BTO}, {C105, Intent::STO}, {P95, Intent::BTO}, {P90, Intent::STO}}), lo, hi));
  CHECK_EQ(lo, usd("0.00"));
  CHECK_EQ(hi, usd("5.00"));
}

TEST(loss_fix_prompt_notes) {
  TempDir d("ooa_test_prompt_notes");
  std::string root = (d.dir / "cores").string();
  one_entry_core(d, root, kLongCall, J{{"prompt_notes", J::array({"Prefer directional verticals."})}});
  run_core(d, root, at("2026-12-14T10:00:00", "2.00", "2.10"));
  std::string p = slurp(d.dir / "prompt_seen.md");
  CHECK(p.find("## This core's guidance") != std::string::npos);
  CHECK(p.find("- Prefer directional verticals.") != std::string::npos);
}

// ---- 12/23/2026: cores added, changed and removed while the host runs ----
namespace {
// Feeds records to a host and waits for the sessions to take them
struct LiveHost {
  std::atomic<Timestamp> now;
  CoreHost host;
  std::string root_;
  LiveHost(const std::string &root, const char *t) : now(et(t)), host(root, base_config(), default_options_prompt(), [this] { return now.load(); }), root_(root) {}
  void feed(const std::vector<MarketRecord> &recs, int ms = 60) {
    for(const MarketRecord &r : recs) {
      now = r.ts;
      host.feed(r);
      std::this_thread::sleep_for(std::chrono::milliseconds(ms * 5 / 2));   // room for a loaded computer
      for(int i = 0; i < 3000 && deciding(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  // A core is in a run: its context file is written, its decision record is not yet (the agent, a command, works)
  bool deciding() const {
    std::error_code ec;
    for(const auto &core : fs::directory_iterator(root_, ec)) {
      const auto decided = fs::last_write_time(core.path() / "decisions.jsonl", ec);
      const bool any = !ec;
      for(const auto &f : fs::directory_iterator(core.path() / "context", ec)) {
        const std::string n = f.path().filename().string();
        if(n.rfind("run_", 0) != 0 || n.find("decision") != std::string::npos) continue;
        const auto asked = fs::last_write_time(f.path(), ec);
        if(!ec && (!any || asked > decided)) return true;
      }
    }
    return false;
  }
};
std::string actions(const std::vector<CoreHost::Change> &cs) {   // "fx draining, other stopped"
  std::string out;
  for(const auto &c : cs) out += (out.empty() ? "" : ", ") + c.core + " " + c.action;
  return out;
}
void write_core(const TempDir &d, const std::string &name, const std::string &text) {
  std::ofstream((d.dir / "cores" / name / "core.json").string()) << text;
}
J read_manifest(const TempDir &d, const std::string &name) { return J::parse(slurp(d.dir / "cores" / name / "core.json")); }
const J kOther = {{"model", {{"backend", "stub"}, {"style", "directional"}}}, {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 30}};
}  // namespace

TEST(core_manifest_is_checked) {
  const J ok = {{"underlyings", {"SPY"}}, {"limits", {{"max_daily_loss", "750"}, {"max_open_contracts", 40}}}};
  auto with = [&](const std::string &k, const std::string &v) {
    J j = ok;
    CHECK(set_setting(j, k, v));
    return check_core_manifest(j);
  };
  CHECK_EQ(check_core_manifest(ok), std::string());
  CHECK_EQ(with("flat_by", "15:45"), std::string());
  CHECK_EQ(with("every_min", "five"), std::string("every_min must be a whole number from 1 to 1440, not \"five\""));
  for(const auto &kv : std::vector<std::pair<std::string, std::string>>{
          {"every_min", "0"}, {"every_min", "2.5"}, {"flat_by", "25:00"}, {"last_entry", "2pm"}, {"enabled", "yes"}, {"underlyings", "SPY"},
          {"underlyings", "[]"}, {"underlyings", "[\"spy\"]"}, {"underlyings", "[5]"}, {"windows", "[\"9-16\"]"}, {"windows", "[\"15:00-10:00\"]"},
          {"limits.max_daily_loss", "lots"}, {"limits.max_open_contracts", "-1"}, {"limits.max_open_contract", "5"}, {"limits", "5"},
          {"account_type", "both"}, {"exit_style", "slow"}, {"model", "7"}, {"model.backend", "magic"}, {"model.timeout", "5"},
          {"starting_cash", "0"}, {"prompt_notes", "[1]"}, {"broker", "x"}})
    if(with(kv.first, kv.second).empty()) CHECK_EQ(kv.first + " " + kv.second, std::string("refused"));
  for(const J &j : {J(), J(5), J::array(), J::object()}) CHECK(!check_core_manifest(j).empty());
  // Limits: looser by its value, looser because it is no longer stated, tighter
  J a = ok, b = ok;
  b["limits"]["max_open_contracts"] = 80;
  CHECK_EQ(limit_changes(a, b).loosened.size(), std::size_t(1));
  CHECK(limit_changes(a, b).silent.empty());
  b["limits"].erase("max_daily_loss");   // the default is 2000
  b["limits"]["max_open_contracts"] = 5;
  LimitChanges l = limit_changes(a, b);
  CHECK(l.silent.size() == 1 && l.silent[0] == "limits.max_daily_loss: 750 -> 2000");
  CHECK_EQ(manifest_diff(a, b).size(), std::size_t(2));
}

// A wrong edit never touches the running core (before: a wrong type ended the host, broken JSON stopped the core)
TEST(core_edits_are_checked_before_they_are_applied) {
  TempDir d("ooa_test_edit");
  std::string root = (d.dir / "cores").string(), err;
  one_entry_core(d, root, kLongCall, J{{"limits", {{"max_daily_loss", "750"}, {"max_open_contracts", 40}}}});
  CHECK(core_add(root, "other", kOther, &err));
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.rescan();
  h.feed(at("2026-12-14T10:00:00", "2.00", "2.10"), 300);
  const J good = read_manifest(d, "fx");
  auto edit = [&](const std::string &text) {
    write_core(d, "fx", text);
    auto ch = h.host.rescan();
    CHECK_EQ(h.host.running().size(), std::size_t(2));
    CHECK(h.host.rescan().empty());   // said once
    return ch.size() == 1 ? ch[0] : CoreHost::Change{actions(ch), "?", "", J()};
  };
  J j = good;
  j["every_min"] = "five";
  auto c = edit(j.dump());
  CHECK_EQ(c.action + ": " + c.detail, std::string("refused: every_min must be a whole number from 1 to 1440, not \"five\"; it runs on with its settings"));
  CHECK_EQ(edit("{ broken").action, std::string("refused"));
  j = good;
  j["limits"].erase("max_daily_loss");
  c = edit(j.dump());
  CHECK(c.action == "refused" && c.detail.find("max_daily_loss: 750 -> 2000") != std::string::npos);
  j = good;
  j["starting_cash"] = "5";
  CHECK_EQ(edit(j.dump()).action, std::string("refused"));
  // A good edit, a limit loosened by its value: applied and recorded with before and after
  j = good;
  j["take"] = 1;
  j["limits"]["max_open_contracts"] = 60;
  c = edit(j.dump());
  CHECK_EQ(c.action, std::string("updated"));
  CHECK(c.detail.find("LOOSER limits.max_open_contracts: 40 -> 60") != std::string::npos);
  CHECK(c.detail.find("not a setting: take") != std::string::npos);
  CHECK(slurp(d.dir / "cores" / "changes.jsonl").find("{\"after\":60,\"before\":40,\"key\":\"limits.max_open_contracts\"}") != std::string::npos);
  // The entry of before the edits is still managed: its stop works
  h.feed(at("2026-12-14T10:30:00", "1.20", "1.30"));
  h.host.stop_all();
  CHECK(slurp(d.dir / "cores" / "fx" / "journal.jsonl").find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.2") != std::string::npos);
  // An edit made while no host runs is recorded by the next one
  j["every_min"] = 500;
  write_core(d, "fx", j.dump());
  LiveHost h2(root, "2026-12-14T11:00:00");
  CHECK_EQ(actions(h2.host.rescan()), std::string("fx started, fx updated, other started"));
}

// Disabled or removed while it holds a position and an order waits: it drains, also over a restart, then stops
TEST(core_drains_before_it_stops) {
  for(bool remove : {false, true}) {
    TempDir d(remove ? "ooa_test_drain_remove" : "ooa_test_drain_disable");
    std::string root = (d.dir / "cores").string(), err;
    CHECK(core_add(root, "other", kOther, &err));   // production
    // Two entries: one fills, the other's limit is under the market and waits
    one_entry_core(d, root, std::string(kLongCall) + ", {\"legs\": [{\"symbol\": \"XYZ261218C00105000\", \"intent\": \"BTO\", \"ratio\": 1}], "
                            "\"qty\": 1, \"limit\": 0.10, \"reason\": \"[waits] test\"}", J{{"every_min", 5}});
    auto quotes = [&](const char *t, const char *bid, const char *ask) {
      auto q = at(t, bid, ask);
      q.insert(q.begin(), opt(t, C105, "0.80", "0.90", 50, 50, 1000, 900));
      return q;
    };
    const auto fx = [&] { return slurp(d.dir / "cores" / "fx" / "journal.jsonl"); };
    {
      LiveHost h(root, "2026-12-14T10:00:00");
      h.host.rescan();
      h.feed(quotes("2026-12-14T10:00:00", "2.00", "2.10"), 300);
      CHECK_EQ(count_of(fx(), "\"event\": \"fill\""), std::size_t(1));
      CHECK(remove ? core_remove(root, "fx", &err) : core_set_enabled(root, "fx", false, &err));
      CHECK_EQ(actions(h.host.rescan()), std::string("fx draining"));
      CHECK_EQ(count_of(fx(), "\"event\": \"cancelled\""), std::size_t(1));   // the waiting entry
      CHECK(h.host.rescan().empty());
      CHECK_EQ(h.host.running().size(), std::size_t(2));
      fs::remove(d.dir / "bought");   // its agent would enter again
      h.feed(quotes("2026-12-14T10:10:00", "2.00", "2.10"), 150);
      CHECK_EQ(count_of(fx(), "\"event\": \"order\""), std::size_t(2));   // nothing new
      // The host ends here (a replay's stop would run on to the option's expiry): the journal of this moment
      CHECK_EQ(h.host.snapshot_all(), std::size_t(0));
      const std::string held = fx();
      h.host.stop_all();
      std::ofstream((d.dir / "cores" / "fx" / "journal.jsonl").string()) << held;
    }
    // With no host its folder is not moved away while it holds a position
    if(remove) {
      CHECK(!core_move_removed(root, "fx", nullptr, &err));
      CHECK(err.find("still holds 1 position") != std::string::npos);
    }
    LiveHost h(root, "2026-12-14T11:00:00");
    CHECK_EQ(actions(h.host.rescan()), std::string("fx started, fx draining, other started"));
    h.feed(quotes("2026-12-14T11:00:00", "2.00", "2.10"), 150);
    CHECK_EQ(count_of(fx(), "\"event\": \"order\""), std::size_t(2));
    h.feed(quotes("2026-12-14T11:10:00", "1.20", "1.30"), 100);   // its stop
    CHECK(fx().find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.2") != std::string::npos);
    CHECK_EQ(actions(h.host.rescan()), std::string(remove ? "fx stopped, fx removed" : "fx stopped"));
    CHECK_EQ(h.host.running().size(), std::size_t(1));
    CHECK(h.host.rescan().empty());
    h.host.stop_all();
  }
}

// Enabled again while it drains: it plans again; and a kill file is obeyed from a hot added core's first event
TEST(core_resumes_and_hot_added_core_obeys_the_kill_switch) {
  TempDir d("ooa_test_resume");
  std::string root = (d.dir / "cores").string(), err;
  CHECK(core_add(root, "other", kOther, &err));
  one_entry_core(d, root, kLongCall, J{{"every_min", 5}});
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.rescan();
  // The plan comes from a command: on a busy computer it takes longer, so wait for the trade, not for a time
  const auto fills = [&] { return count_of(slurp(d.dir / "cores" / "fx" / "journal.jsonl"), "\"event\": \"fill\""); };
  const auto wait_fills = [&](std::size_t n) {
    for(int i = 0; i < 300 && fills() < n; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  };
  h.feed(at("2026-12-14T10:00:00", "2.00", "2.10"), 300);
  wait_fills(1);
  CHECK_EQ(fills(), std::size_t(1));
  CHECK(core_set_enabled(root, "fx", false, &err));
  CHECK_EQ(actions(h.host.rescan()), std::string("fx draining"));
  CHECK(core_set_enabled(root, "fx", true, &err));
  CHECK_EQ(actions(h.host.rescan()), std::string("fx resumed"));
  fs::remove(d.dir / "bought");
  h.feed(at("2026-12-14T10:10:00", "2.00", "2.10"), 300);
  wait_fills(2);
  CHECK_EQ(fills(), std::size_t(2));
  J hot = read_manifest(d, "fx");
  CHECK(core_add(root, "hot", hot, &err));
  std::ofstream((d.dir / "cores" / "hot" / "KILL").string()) << "test\n";
  CHECK_EQ(actions(h.host.rescan()), std::string("hot started"));
  fs::remove(d.dir / "bought");
  h.feed(at("2026-12-14T10:11:00", "2.00", "2.10"), 200);
  h.host.stop_all();
  CHECK(slurp(d.dir / "cores" / "hot" / "journal.jsonl").find("\"event\": \"order\"") == std::string::npos);
  CHECK(slurp(d.dir / "cores" / "hot" / "runs.log").find("skipped: killed") != std::string::npos);
}

// Added and removed again and again while another core trades: the other one is not touched; a name can come back
TEST(cores_added_and_removed_repeatedly) {
  TempDir d("ooa_test_churn");
  std::string root = (d.dir / "cores").string(), err;
  CHECK(core_add(root, "keep", kOther, &err));
  std::vector<MarketRecord> day = flow_day();
  LiveHost h(root, "2026-12-14T09:45:00");
  h.now = day.front().ts;
  h.host.rescan();
  std::size_t i = 0;
  for(int round = 0; round < 5; round++) {
    J m = kOther;
    m["model"]["style"] = "naked";   // refused by the risk gate: it never holds anything
    CHECK(core_add(root, "temp", m, &err));
    CHECK_EQ(actions(h.host.rescan()), std::string("temp started"));
    if(i < day.size()) h.feed({day[i++]}, 20);
    CHECK(core_remove(root, "temp", &err));
    CHECK_EQ(actions(h.host.rescan()), std::string("temp stopped, temp removed"));
    if(i < day.size()) h.feed({day[i++]}, 20);
  }
  for(; i < day.size(); i++) h.feed({day[i]}, 5);
  h.host.stop_all();
  CHECK(slurp(d.dir / "cores" / "keep" / "decisions.jsonl").find("[bull call spread]") != std::string::npos);
  std::size_t kept = 0;
  for(const auto &e : fs::directory_iterator(d.dir / "cores" / "_removed")) kept += e.is_directory();
  CHECK_EQ(kept, std::size_t(5));
}

// A name leaves a core's list while the core holds an option on it: it stays polled
TEST(held_names_stay_polled) {
  TempDir d("ooa_test_held_name");
  std::string root = (d.dir / "cores").string();
  one_entry_core(d, root, kLongCall, J::object());
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.rescan();
  h.feed(at("2026-12-14T10:00:00", "2.00", "2.10"), 300);
  CHECK(core_set(root, "fx", {{"underlyings", "[\"ABC\"]"}}, false));
  CHECK_EQ(actions(h.host.rescan()), std::string("fx updated"));
  CHECK(h.host.underlyings() == (std::vector<std::string>{"ABC", "XYZ"}));
  h.host.stop_all();
}

TEST(core_set_checks_and_asks_before_it_loosens) {
  TempDir d("ooa_test_core_set");
  std::string root = (d.dir / "cores").string(), err;
  J m = kOther;
  m["limits"] = {{"max_open_contracts", 10}};
  CHECK(core_add(root, "c", m, &err));
  const std::string before = slurp(d.dir / "cores" / "c" / "core.json");
  CHECK(!core_set(root, "c", {{"every_min", "5"}, {"limits.max_open_contracts", "x"}}, true, nullptr, &err));
  CHECK(!core_set(root, "c", {{"every_mins", "5"}}, false, nullptr, &err));
  CHECK(!core_set(root, "c", {{"limits.max_open_contracts", "20"}}, false, nullptr, &err));
  CHECK(err.find("--allow-looser") != std::string::npos);
  CHECK(!core_set(root, "c", {{"limits.max_open_contracts", "null"}}, true, nullptr, &err));   // by its default: never
  CHECK_EQ(slurp(d.dir / "cores" / "c" / "core.json"), before);
  J done;
  CHECK(core_set(root, "c", {{"limits.max_open_contracts", "20"}, {"flat_by", "15:45"}}, true, &done, &err));
  CHECK_EQ(done.size(), std::size_t(2));
  CHECK_EQ(read_manifest(d, "c")["limits"]["max_open_contracts"].get<int>(), 20);
}

// ---- 12/23/2026: the host's own settings, changed while it runs ----
TEST(host_settings_are_checked_whole) {
  const HostSettings start;
  HostSettings h;
  auto bad = [&](const char *text) {
    HostSettings same;
    same.poll_seconds = 77;
    const std::string w = read_host_settings(J::parse(text, nullptr, false), start, same);
    CHECK_EQ(same.poll_seconds, 77);   // nothing taken from a wrong file
    return w;
  };
  CHECK_EQ(read_host_settings(J{{"poll_seconds", 20}, {"feed", "indicative"}, {"comment", "x"}}, start, h), std::string(""));
  CHECK_EQ(h.poll_seconds, 20);
  CHECK_EQ(h.feed, std::string("indicative"));
  CHECK_EQ(h.max_quote_age_sec, 60);   // not in the file: the start's
  CHECK(bad("{\"poll_seconds\": \"fast\"}").find("poll_seconds must be") == 0);
  CHECK(!bad("{\"poll_seconds\": 0}").empty());
  CHECK(!bad("{\"poll_seconds\": 1e99}").empty());
  CHECK(!bad("{\"poll_seconds\": 15.5}").empty());
  CHECK(!bad("{\"poll_secs\": 20}").empty());   // a misspelt name does not pass in silence
  CHECK(!bad("{\"feed\": \"sip\"}").empty());
  CHECK(!bad("{\"strike_pct\": 1}").empty());
  CHECK(!bad("{\"poll_seconds\": 20, \"strike_pct\": -4}").empty());
  CHECK(!bad("{\"max_quote_age_sec\": 20}").empty());   // under two polls
  CHECK(!bad("{\"fees\": \"/no/such/file\"}").empty());
  CHECK(!bad("{\"prompt\": 5}").empty());
  CHECK(!bad("[1]").empty());
  CHECK(!bad("{broken").empty());
  // Taking the setting out may not let older quotes trade; writing the value may
  HostSettings tight, loose;
  tight.max_quote_age_sec = 40;
  CHECK(!host_settings_refusal(tight, loose, J::object()).empty());
  CHECK(host_settings_refusal(tight, loose, J{{"max_quote_age_sec", 60}}).empty());
  CHECK(host_settings_refusal(loose, tight, J{{"max_quote_age_sec", 40}}).empty());
}

TEST(host_set_writes_only_good_settings) {
  TempDir d("ooa_test_host_set");
  const std::string root = d.dir.string();
  std::string err;
  J done;
  CHECK(host_settings_set(root, {{"poll_seconds", "20"}, {"feed", "indicative"}}, false, &done, &err));
  CHECK_EQ(done.size(), std::size_t(2));
  const std::string before = slurp(d.dir / "host_settings.json");
  CHECK(!host_settings_set(root, {{"poll_seconds", "0"}}, false, nullptr, &err));
  CHECK(!host_settings_set(root, {{"no_such", "1"}}, false, nullptr, &err));
  CHECK(!host_settings_set(root, {{"max_quote_age_sec", "0"}}, false, nullptr, &err));
  CHECK(err.find("--allow-looser") != std::string::npos);
  CHECK_EQ(slurp(d.dir / "host_settings.json"), before);
  CHECK(host_settings_set(root, {{"max_quote_age_sec", "90"}}, true, nullptr, &err));
  CHECK(host_settings_set(root, {{"poll_seconds", "null"}}, false, nullptr, &err));
  CHECK(!J::parse(slurp(d.dir / "host_settings.json")).contains("poll_seconds"));
}

// The quote limit and the fees change for a core that holds a position: the position and its stop stay, the next fill
// pays the new fee, and a stop judged on a quote the new limit calls stale waits
TEST(shared_settings_change_while_a_position_is_open) {
  TempDir d("ooa_test_shared");
  std::string root = (d.dir / "cores").string(), err;
  one_entry_core(d, root, kLongCall, J::object());   // bought at 2.10, stop at 1.47
  const auto jr = [&] { return slurp(d.dir / "cores" / "fx" / "journal.jsonl"); };
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.rescan();
  h.feed(at("2026-12-14T10:00:00", "2.00", "2.10"), 300);
  CHECK_EQ(count_of(jr(), "\"event\": \"fill\""), std::size_t(1));
  SessionConfig b = base_config();
  b.fees = FeeSchedule();
  b.max_quote_age_sec = 60;
  b.max_stock_age_sec = 180;
  h.host.set_shared(b, "new instructions");
  CHECK(h.host.rescan().empty());   // no restart, no change of the core itself
  h.feed({made(opt("2026-12-14T10:10:00", C100, "1.00", "1.10", 50, 50, 1000, 900), "2026-12-14T10:05:00"), und("2026-12-14T10:10:00", "XYZ", "95")}, 150);
  CHECK(jr().find("\"intent\": \"STC\"") == std::string::npos);
  h.feed(at("2026-12-14T10:10:15", "1.20", "1.30"), 200);
  CHECK(jr().find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.2") != std::string::npos);
  h.host.log({"(host)", "updated", "test", J::array({J{{"key", "poll_seconds"}, {"before", 15}, {"after", 20}}})});
  h.host.stop_all();
  CHECK(slurp(d.dir / "cores" / "changes.jsonl").find("poll_seconds") != std::string::npos);
}

// Taken out while its quotes are gone (an outage): it keeps its position, waits, and leaves after the first fresh quote
TEST(core_removed_during_an_outage) {
  TempDir d("ooa_test_remove_outage");
  std::string root = (d.dir / "cores").string(), err;
  CHECK(core_add(root, "other", kOther, &err));   // production
  one_entry_core(d, root, kLongCall, J{{"flat_by", "15:45"}});
  SessionConfig b = base_config();
  b.max_quote_age_sec = 60;
  b.max_stock_age_sec = 180;
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.set_shared(b, default_options_prompt());
  h.host.rescan();
  h.feed(at("2026-12-14T10:00:00", "2.00", "2.10"), 300);
  const auto jr = [&] { return slurp(d.dir / "cores" / "fx" / "journal.jsonl"); };
  CHECK(core_remove(root, "fx", &err));
  CHECK_EQ(actions(h.host.rescan()), std::string("fx draining"));
  CHECK_EQ(h.host.running().size(), std::size_t(2));
  h.feed({und("2026-12-14T15:46:00", "XYZ", "90")}, 150);   // only the stock answers: the exit is sent and waits
  CHECK(h.host.rescan().empty());
  CHECK_EQ(h.host.running().size(), std::size_t(2));
  CHECK(jr().find("\"intent\": \"STC\", \"qty\": 1, \"price\"") == std::string::npos);
  h.feed(at("2026-12-14T15:46:30", "1.80", "1.90"), 150);
  CHECK(jr().find("\"intent\": \"STC\", \"qty\": 1, \"price\": 1.8") != std::string::npos);
  CHECK_EQ(actions(h.host.rescan()), std::string("fx stopped, fx removed"));
  h.host.stop_all();
}

// ---- 12/23/2026: a fixed premium budget and the far chain ----
namespace {
// A core whose agent asks for the entry at every run
void every_run_core(const TempDir &d, const std::string &root, const std::string &name, const std::string &entry, const J &extra) {
  fs::path agent = d.dir / (name + ".sh");
  std::ofstream(agent) << "#!/bin/sh\necho '{\"entries\": [" << entry << "]}' > \"$2\"\n";
  fs::permissions(agent, fs::perms::owner_all);
  J m = {{"model", {{"backend", "command"}, {"command", {agent.string(), "{context_file}", "{decision_file}"}}}},
         {"underlyings", {"XYZ"}}, {"windows", {"09:30-16:00"}}, {"every_min", 5}};
  for(auto it = extra.begin(); it != extra.end(); ++it) m[it.key()] = *it;
  std::string err;
  CHECK(core_add(root, name, m, &err));
}
const char *kFarPut = "XYZ270618P00080000";
const std::string kFarBuy = std::string("{\"legs\": [{\"symbol\": \"") + kFarPut + "\", \"intent\": \"BTO\", \"ratio\": 1}], \"qty\": 1, "
                            "\"take_profit_pct\": 40, \"stop_loss_pct\": 100, \"reason\": \"[far] test\"}";
std::vector<MarketRecord> far_at(const char *t, const char *bid, const char *ask) {
  return {opt(t, kFarPut, bid, ask, 50, 50, 1000, 900), und(t, "XYZ", "100")};
}
}  // namespace

TEST(premium_budget_holds_across_sales_and_restarts) {
  TempDir d("ooa_test_budget");
  std::string root = (d.dir / "cores").string(), err;
  // $210 + the commission a contract: two fit in $450 a month
  every_run_core(d, root, "fx", kFarBuy, J{{"limits", {{"max_period_premium", "450"}, {"long_options_only", true}}}});
  const auto jr = [&] { return slurp(d.dir / "cores" / "fx" / "journal.jsonl"); };
  const auto dec = [&] { return slurp(d.dir / "cores" / "fx" / "decisions.jsonl"); };
  const auto bought = [&] { return count_of(jr(), "\"intent\": \"BTO\", \"qty\": 1, \"price\": 2.1"); };
  std::string kept;
  {
    LiveHost h(root, "2026-12-14T10:00:00");
    h.host.rescan();
    h.feed(far_at("2026-12-14T10:00:00", "2.00", "2.10"), 200);
    CHECK_EQ(bought(), std::size_t(1));
    h.feed(far_at("2026-12-14T10:01:00", "3.20", "3.30"), 200);   // sold with a gain: nothing comes back into the budget
    CHECK_EQ(count_of(jr(), "\"intent\": \"STC\", \"qty\": 1, \"price\": 3.2"), std::size_t(1));
    h.feed(far_at("2026-12-14T10:10:00", "2.00", "2.10"), 200);
    CHECK_EQ(bought(), std::size_t(2));
    h.feed(far_at("2026-12-14T10:20:00", "2.00", "2.10"), 200);
    CHECK_EQ(bought(), std::size_t(2));
    CHECK(dec().find("max_period_premium: ") != std::string::npos);
    CHECK_EQ(h.host.snapshot_all(), std::size_t(0));
    kept = jr();
    h.host.stop_all();
    std::ofstream((d.dir / "cores" / "fx" / "journal.jsonl").string()) << kept;   // as of the restart (a replay's stop runs on)
  }
  const std::size_t refused = count_of(dec(), "max_period_premium: ");
  {
    LiveHost h(root, "2026-12-15T10:00:00");   // the next day, a new process: still nothing left
    h.host.rescan();
    h.feed(far_at("2026-12-15T10:00:00", "2.00", "2.10"), 200);
    h.feed(far_at("2026-12-15T10:10:00", "2.00", "2.10"), 200);
    CHECK_EQ(bought(), std::size_t(2));
    CHECK_EQ(count_of(dec(), "max_period_premium: "), refused + 2);
    // A looser budget only in writing, never by leaving it out
    J m = read_manifest(d, "fx");
    m["limits"].erase("max_period_premium");
    write_core(d, "fx", m.dump());
    CHECK_EQ(actions(h.host.rescan()), std::string("fx refused"));
    m["limits"]["max_period_premium"] = "450";
    write_core(d, "fx", m.dump());
    h.host.rescan();
    h.feed(far_at("2027-01-04T10:00:00", "2.00", "2.10"), 200);   // a new month
    CHECK_EQ(bought(), std::size_t(3));
    h.host.stop_all();
  }
}

TEST(open_premium_cap_and_long_options_only) {
  TempDir d("ooa_test_open_premium");
  std::string root = (d.dir / "cores").string();
  every_run_core(d, root, "fx", kFarBuy, J{{"limits", {{"max_open_premium", "250"}, {"long_options_only", true}}}});
  every_run_core(d, root, "short", "{\"legs\": [{\"symbol\": \"XYZ270618P00080000\", \"intent\": \"BTO\", \"ratio\": 1}, {\"symbol\": \"XYZ270618P00070000\", "
                 "\"intent\": \"STO\", \"ratio\": 1}], \"qty\": 1, \"reason\": \"[spread] test\"}, {\"stock\": \"XYZ\", \"intent\": \"BUY\", \"qty\": 1}",
                 J{{"limits", {{"long_options_only", true}, {"allow_unknown_liquidity", true}, {"allow_naked_shorts", true}}}});
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.rescan();
  for(const char *t : {"2026-12-14T10:00:00", "2026-12-14T10:10:00"}) {
    h.feed({opt(t, "XYZ270618P00070000", "1.00", "1.10", 50, 50, 1000, 900)}, 10);
    h.feed(far_at(t, "2.00", "2.10"), 200);
  }
  h.host.stop_all();
  CHECK_EQ(count_of(slurp(d.dir / "cores" / "fx" / "journal.jsonl"), "\"event\": \"order\""), std::size_t(1));
  CHECK(slurp(d.dir / "cores" / "fx" / "decisions.jsonl").find("max_open_premium: ") != std::string::npos);
  CHECK_EQ(count_of(slurp(d.dir / "cores" / "short" / "journal.jsonl"), "\"event\": \"order\""), std::size_t(0));
  CHECK_EQ(count_of(slurp(d.dir / "cores" / "short" / "decisions.jsonl"), "long_options_only: only single options"), std::size_t(4));
}

// The far chain reaches only the core that asked for it, and what it holds stays asked for after far_chain is gone
TEST(far_chain_goes_to_its_core_only) {
  TempDir d("ooa_test_far");
  std::string root = (d.dir / "cores").string();
  const J far = {{"right", "put"}, {"min_days", 60}, {"max_days", 200}, {"min_otm_pct", 10}, {"max_otm_pct", 40}};
  every_run_core(d, root, "far", kFarBuy, J{{"far_chain", far}, {"every_min", 600}});
  every_run_core(d, root, "near", "", J{{"chain_strikes", 50}, {"max_days", 400}, {"chain_expiries", 50}});
  LiveHost h(root, "2026-12-14T10:00:00");
  h.host.rescan();
  auto r = h.host.far_ranges(30);
  CHECK_EQ(r.size(), std::size_t(1));
  CHECK(r["XYZ"].right == 'P' && r["XYZ"].min_days == 60 && r["XYZ"].max_days == 200);
  auto recs = far_at("2026-12-14T10:00:00", "2.00", "2.10");
  recs[0].far = true;
  recs.insert(recs.begin(), opt("2026-12-14T10:00:00", C100, "2.00", "2.10"));
  h.feed(recs, 200);
  const J nearc = J::parse(slurp(d.dir / "cores" / "near" / "context" / "run_1.json")), farc = J::parse(slurp(d.dir / "cores" / "far" / "context" / "run_1.json"));
  CHECK_EQ(nearc["underlyings"][0]["chain"].size(), std::size_t(1));   // the common poll's call, not the far put
  CHECK_EQ(farc["underlyings"][0]["chain"].size(), std::size_t(1));
  CHECK_EQ(farc["underlyings"][0]["chain"][0].value("symbol", ""), std::string(kFarPut));
  CHECK_EQ(count_of(slurp(d.dir / "cores" / "far" / "journal.jsonl"), "\"event\": \"fill\""), std::size_t(1));
  CHECK(h.host.held_strikes(30).empty());   // it does not widen the common poll's strikes
  J m = read_manifest(d, "far");
  m.erase("far_chain");
  write_core(d, "far", m.dump());
  CHECK_EQ(actions(h.host.rescan()), std::string("far updated"));
  r = h.host.far_ranges(30);
  CHECK_EQ(r.size(), std::size_t(1));
  CHECK(r["XYZ"].keep_lo == 80 && r["XYZ"].min_days == 186 && r["XYZ"].max_days == 186);
  h.host.stop_all();
}
