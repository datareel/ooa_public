// ----------------------------------------------------------- //
// C++ Header File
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
// AI options traders: osa_prod's AI trader cores (cpp/osa_trader/agent*.h, prompts/trade_plan_blank.md) ported to
// options on the OOA strategy hook. Each trader is a Strategy in its own Session (its own virtual account, journal
// and folder) and places orders only through that session: the same order manager, fill simulator and journal.
//
// Each run (every `every_min` minutes inside `windows`, Eastern time, on the underlying's prints):
//   1. skipped when the folder's KILL file exists (its first line is the reason), or today's AI cost reached
//      max_cost_usd_per_day
//   2. the context (account, limits, positions, the options read and the near-the-money chain with IV, delta, OI and
//      volume of each underlying, recent decisions, report card, playbook, lessons) -> context/run_<n>.json
//   3. the model (ai_model.h) answers an options_plan/1 decision (prompts/options_plan.md):
//      {"entries": [{"legs": [{"symbol", "intent", "ratio"}], "qty", "limit" (net, debit > 0, credit < 0; null =
//      market), "take_profit_pct", "stop_loss_pct", "reason": "[method] ..."}], "exits": [{"instrument", "reason"}],
//      "playbook": "...", "lessons": [{"text"}], "reason": "..."}
//   4. each entry passes the trader's risk gate (risk_check) or is refused with the reason; accepted ones are
//      submitted with a decision record (trader, backend, model, run, method, reason, spot, the options read)
//   5. decisions.jsonl gets the whole run: inputs file, the plan, each entry's outcome; costs.jsonl the cost
// Open entries are closed at take profit / stop loss (percent of the entry's net premium), on their first expiry day
// from 30 minutes before the close (15:30 ET, 12:30 on an early close), and when a plan lists them under exits. After a restart the open entries are rebuilt from the
// journal and decisions.jsonl, so their management resumes. (Until 12/03/2026: one day before their
// first expiry, and when a plan lists them under exits.
//
// With ai_policy the trader also chooses its own underlyings ("underlyings" in the plan: any tickers, up to the live
// poller's 40, kept in policy.json; its context lists OSA's day trade top 10, the biggest gainers and the most traded
// option underlyings as ideas), and writes its own risk policy ("policy" in the plan: the risk limit keys below, saved to
// policy.json, history in policy.jsonl) and learns from its closed trades: each closed entry goes to outcomes.jsonl
// (method, entry net, exit value at the last mark, the estimated P&L, why it closed) and the context carries the
// latest outcomes and a per-method tally (your_results).
//
// Risk limits (per trader): max_contracts_per_order, max_open_contracts, max_daily_loss (no new entries once the
// day's equity fell that far), max_margin_pct (initial requirement after the trade / equity), the liquidity floor
// (min_open_interest, min_volume per leg; unknown passes only with allow_unknown_liquidity), and no naked short
// options unless allow_naked_shorts (every short leg needs a long leg of the same type in the same order that
// expires no earlier and caps its risk).
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_AI_TRADER_H
#define OOA_AGENTS_AI_TRADER_H

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ai_model.h"
#include "strategy.h"

namespace ooa {

struct RiskLimits {
  std::int64_t max_contracts_per_order = 10;
  std::int64_t max_open_contracts = 40;
  Price max_daily_loss = 2000LL * kPriceScale;
  double max_margin_pct = 50.0;
  std::int64_t min_open_interest = 100;
  std::int64_t min_volume = 10;
  bool allow_unknown_liquidity = false;
  bool allow_naked_shorts = false;
  // Shares (12/06/2026; the AI's policy may set them)
  std::int64_t max_shares_per_order = 1000;
  double max_stock_pct = 50.0;        // a stock position's value after the trade, percent of equity
  bool allow_short_stock = false;
  // A fixed premium budget (12/23/2026). Dollars of premium and fees paid for options, 0: no cap.
  // The period cap counts every purchase of the calendar period, read back from the journal after a restart; a sale
  // or a profit gives nothing back. The open cap is the cost of what is held and working. With either, only single long
  // options are bought.
  Price max_period_premium = 0;
  int premium_period_months = 1;      // 1: a calendar month, 3: a quarter, 12: a year
  Price max_open_premium = 0;
  bool long_options_only = false;     // no short leg, no spread, no shares
};

// core.json "far_chain": the options this core reads beyond the common poll (alpaca.h FarRange)
struct FarChain {
  bool on = false;
  char right = 'P';
  int min_days = 30, max_days = 180;
  double min_otm_pct = 5, max_otm_pct = 45;
};

struct AiTraderConfig {
  std::string name;
  bool enabled = true;
  ModelConfig model;
  std::vector<std::string> underlyings;
  std::vector<std::pair<int, int>> windows = {{9 * 60 + 45, 15 * 60 + 30}};   // minutes after midnight ET
  int every_min = 30;
  double max_cost_usd_per_day = 2.0;
  Price starting_cash = 100000LL * kPriceScale;
  std::string account_type = "margin";
  int chain_strikes = 6;     // strikes each side of the price in the context
  int chain_expiries = 3;
  int max_days = 45;
  FarChain far;              // the context's chain is then this range, not the strikes near the price
  RiskLimits limits;
  // ai_policy: the trader writes its own risk policy (the plan's "policy", saved to policy.json) and that policy is
  // its risk gate in place of `limits` (which are only its starting values). allow_naked_shorts stays the
  // manifest's: short legs stay covered unless a person allows naked shorts.
  bool ai_policy = false;
  // technicals: each underlying in the context gets "technicals" (osa_signals.h feed_technicals: OSA's personal
  // checklist on 5m / 15m / 60m / daily); the personal rules core reads it (12/08/2026)
  bool technicals = false;
  // Loss fixes (12/14/2026). Every one is off at its legacy value, which keeps the behavior before them; docs/core_settings.md
  int last_entry_min = -1;                  // "last_entry": "14:30": no new entries from then (ET); -1 / "" = none
  int flat_by_min = -1;                     // "flat_by": "15:45": every open entry is closed from then (ET), no overnight
  std::string tp_sl_basis = "paid";         // "paid": take profit / stop as percent of the net paid; "mid": of the
                                            // entry's mid net when it was submitted (the spread paid is not a loss)
  bool combo_width_cap = false;             // a multi-leg fill is never past the combination's payoff range (a vertical's
                                            // width): sets the session's FillConfig::combo_payoff_cap
  std::string exit_style = "market";        // "market"; "mid_walk": a limit at the mid, walked toward the far side
  int exit_walk_steps = 3;                  //   in this many steps, one every exit_walk_sec, then a market order
  int exit_walk_sec = 20;
  double credit_stop_max_ratio = 0;         // > 0: a credit entry's stop % is at most this times its take profit %
  std::vector<std::string> prompt_notes;    // added to the AI prompt as this core's guidance (an AI backend reads it)
};

// "HH:MM" -> minutes after midnight, -1 when empty or not a time
int parse_hhmm(const std::string &s);

// Read a traders file: {"traders": [{name, enabled, model: {...}, underlyings, windows: ["09:45-15:30"], every_min,
// max_cost_usd_per_day, starting_cash, account_type, limits: {...}}]}
bool load_trader_configs(const std::string &path, std::vector<AiTraderConfig> &out, std::string *error = nullptr);
AiTraderConfig trader_config_from_json(const nlohmann::json &j);

// The day's state the risk gate needs
struct TraderDay {
  std::string date;
  Price start_equity = 0;
};

// "" when the order passes the trader's limits, else why (session lock held)
std::string risk_check(const RiskLimits &lim, const OrderSubmit &o, const Session &s, const TraderDay &day);

class AiTrader : public Strategy {
public:
  // folder: the trader's own folder (created); prompt: the instructions (prompts/options_plan.md)
  AiTrader(AiTraderConfig cfg, std::string folder, std::string prompt);
  std::string name() const override { return cfg_.name; }
  void on_event(StrategyContext &ctx, const Event &e) override;
  void on_close(StrategyContext &ctx, const Date &d) override;

  // One decision run now (the cadence is in on_event; tests call it directly)
  void run_once(StrategyContext &ctx);
  int runs() const { return runs_; }
  const std::string &folder() const { return folder_; }
  // Attach to the session (the trader needs the session itself for previews)
  void attach(Session &s);
  // Apply new settings to the running trader (a core's core.json was edited): the model, underlyings, windows,
  // cadence, cost cap, context sizes and limits change at once; its open entries, playbook and lessons stay.
  // starting_cash and account_type belong to the account and are kept. Takes the session lock when attached.
  void update_config(const AiTraderConfig &cfg);
  const AiTraderConfig &config() const { return cfg_; }
  // Draining (a core that is removed or disabled while it holds something, 12/23/2026): no new plan, its waiting entry
  // orders are cancelled, and its open entries keep their take profit, stop and closing times until they are gone.
  // stop_entries() takes no lock: a plan being made now opens nothing either. set_draining() takes the session lock.
  void stop_entries() { draining_ = true; }
  void set_draining(bool on);
  bool draining() const { return draining_; }
  // The host's shared instructions from the next run on (the session lock held by the caller)
  void set_prompt(const std::string &p) { prompt_ = p; }
  // The underlyings it follows now, safe from any thread (the cores host reads it for the poller while a model run,
  // under the session lock, may change the watch list)
  std::vector<std::string> underlyings() const {
    std::lock_guard<std::mutex> g(pub_mu_);
    return pub_underlyings_;
  }

private:
  void publish_underlyings() {
    std::lock_guard<std::mutex> g(pub_mu_);
    pub_underlyings_ = cfg_.underlyings;
  }
  mutable std::mutex pub_mu_;
  std::vector<std::string> pub_underlyings_;
  struct Entry {
    std::vector<OrderLegSpec> legs;
    std::int64_t qty = 0;
    double take_profit_pct = 50, stop_loss_pct = 50;
    std::uint64_t order_id = 0, exit_order = 0;
    Price entry_net = 0;   // per share, debit > 0
    std::string method;
    bool closing = false;
    Price last_value = 0;          // per share at the last mark (what closing would get)
    bool valued = false;
    std::string closed_why;        // take profit, stop loss, plan exit, ...
    Timestamp opened = 0;
    bool restored = false;         // rebuilt from the journal after a restart (its order is not in this session)
    bool deferred_logged = false;  // a close waiting for a quote was logged (once until real quotes return)
    bool stale_logged = false;     // its quotes went stale and that was logged (once until they are fresh again)
    Price entry_mid = 0;           // per share, the legs' mid net when the entry was submitted (0: unknown)
    int walk_step = 0;             // exit_style mid_walk: the step of the working exit limit
    Timestamp walk_at = 0;         //   and when it went out
    std::string stock;             // a stock entry (12/06/2026): its ticker (legs empty), bought (BTO) or sold short (STO)
    std::string stock_intent;
    int multiplier() const { return stock.empty() ? 100 : 1; }
  };
  nlohmann::json build_context(StrategyContext &ctx);
  void manage(StrategyContext &ctx);
  void close_entry(StrategyContext &ctx, Entry &en, const std::string &why);
  // exit_style mid_walk: the limit of step `step` for an exit order (single: the price; combo: the net), false when a
  // leg has no two-sided quote (the exit then goes at market)
  bool walk_limit(StrategyContext &ctx, const OrderSubmit &o, int step, Price &limit) const;
  std::string prompt_text() const;
  bool killed(std::string *why = nullptr) const;
  double cost_today(const std::string &date) const;
  void append(const std::string &file, const std::string &line) const;
  // AI policy (ai_policy): apply a policy object over the limits; false (and why) when it is not valid
  bool apply_policy(const nlohmann::json &p, std::string *why);
  // AI policy: its own watch list (the underlyings it follows); false (and why) when it is not valid
  bool apply_watchlist(const nlohmann::json &list, std::string *why);
  void load_policy();
  // The premium budget: what was paid in the period of `now`, what is held and working; "" or why `o` may not be sent
  struct Premium {
    Price period = 0, open = 0;
    int buys = 0;                // option purchases ever
    Timestamp last_buy = 0;
  };
  Premium premium(StrategyContext &ctx);
  std::string premium_refusal(StrategyContext &ctx, const OrderSubmit &o);
  void load_premium();
  std::map<std::uint64_t, std::pair<Timestamp, Price>> paid_;   // order -> first fill time, premium and fees paid
  void record_outcome(StrategyContext &ctx, const Entry &en);
  // After a restart: rebuild the open entries (legs, size, net, take profit / stop) from journal.jsonl and
  // decisions.jsonl, so their management resumes (once, on the first event)
  void restore_entries(StrategyContext &ctx);
  bool restore_done_ = false;
  std::atomic<bool> draining_{false};

  AiTraderConfig cfg_;
  std::string folder_, prompt_;
  std::unique_ptr<AiModel> model_;
  Session *session_ = nullptr;
  Timestamp last_run_ = INT64_MIN;
  int runs_ = 0;
  TraderDay day_;
  std::vector<Entry> entries_;
  std::string playbook_;
  std::vector<std::string> lessons_;
  std::vector<nlohmann::json> recent_;
  std::vector<nlohmann::json> outcomes_;   // closed entries (outcomes.jsonl), newest last
};

std::string default_options_prompt();   // the built-in prompt when prompts/options_plan.md is not found

}  // namespace ooa

#endif  // OOA_AGENTS_AI_TRADER_H
