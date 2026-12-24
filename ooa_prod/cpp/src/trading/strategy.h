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
// The strategy hook: a C++ Strategy receives every session event (after the engine has handled it) and places
// virtual orders through its StrategyContext; on_close runs at each 4:00 PM ET close timer. attach_strategy()
// wires one to a Session (replay or live). Orders carry a decision record of the inputs behind them.
//
// OptionsRead: OSA's per-stock options flow reads (python/osa_options/options_flow.py read(), from the handoff),
// computed from the session's latest quotes of an underlying:
//   call / put volume, call_put_ratio, put_share       contracts expiring within max_days (30)
//   ntm calls / puts                                    strikes within 10% of the price, expiring within 14 days
//   top call / top put                                  the busiest strike and expiry of each side
//   tag                                                 heavy_calls (calls / puts >= 3), heavy_puts (puts / calls
//                                                       >= 3), balanced, thin (under 500 contracts)
//   near expiry (7 days)                                the same volumes, ratio and tag, the busiest strike and
//                                                       its distance from the price
//
// FlowStrategy (an example, research only): when the read is heavy_calls and the near-expiry read agrees, buy one
// near-the-money call of the nearest expiry more than 2 days out (heavy_puts: a put); sell at +50% / -50% of the
// entry mark, or 1 day before expiry. One position per underlying. Inputs OOA does not have yet (open interest
// change, tape side, short interest) are recorded as "unknown".
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_STRATEGY_H
#define OOA_TRADING_STRATEGY_H

#include <map>
#include <string>
#include <vector>

#include "session.h"

namespace ooa {

class StrategyContext {
public:
  explicit StrategyContext(Session &s) : s_(s) {}
  std::uint64_t submit(const OrderSubmit &o) { return s_.submit(o); }
  bool cancel(std::uint64_t id) { return s_.cancel(id); }
  std::vector<QuoteUpdate> quotes_of(const std::string &underlying) const { return s_.quotes_of(underlying); }
  const QuoteUpdate *quote(const OccSymbol &c) const { return s_.quote(c); }
  bool spot(const std::string &t, Price &out) const { return s_.spot(t, out); }
  Mark mark(const OccSymbol &c) const { return s_.mark(c); }
  bool quote_age_on() const { return s_.config().max_quote_age_sec > 0; }
  double quote_age_sec(const QuoteUpdate &q) const { return s_.quote_age_sec(q); }
  bool stale(const QuoteUpdate &q) const { return s_.stale(q); }
  bool stale_at(const QuoteUpdate &q, Timestamp at) const { return s_.stale_at(q, at); }
  void wall_now() { s_.wall_now(); }   // live: the session's clock to the wall clock (after a slow model run)
  bool stock_stale(const std::string &t) const { return s_.stock_stale(t); }
  std::int64_t position(const OccSymbol &c) const { return s_.ledger().position(Session::option_instrument(c)); }
  // Shares (12/06/2026): the position in a ticker's stock and its last quote
  std::int64_t stock_position(const std::string &t) const { return s_.ledger().position(Session::stock_instrument(t)); }
  bool stock_quote(const std::string &t, Price &bid, Price &ask, Price &last) const { return s_.stock_quote(t, bid, ask, last); }
  AccountSummary account() const { return s_.account(); }
  const Order *order(std::uint64_t id) const { return s_.order(id); }
  Timestamp now() const { return s_.now(); }

private:
  Session &s_;
};

class Strategy {
public:
  virtual ~Strategy() = default;
  virtual std::string name() const = 0;
  virtual void on_event(StrategyContext &, const Event &) {}
  virtual void on_close(StrategyContext &, const Date &) {}
};

void attach_strategy(Session &s, Strategy &strategy);

struct OptionsRead {
  std::int64_t call_volume = 0, put_volume = 0;
  double call_put_ratio = 0, put_share = 0;
  std::int64_t ntm_calls = 0, ntm_puts = 0;
  OccSymbol top_call, top_put;
  bool has_top_call = false, has_top_put = false;
  std::string tag = "thin";
  std::int64_t near_call_volume = 0, near_put_volume = 0;
  double near_ratio = 0;
  std::string near_tag = "thin";
  OccSymbol near_top;
  bool has_near_top = false;
  double near_top_distance_pct = 0;
};

OptionsRead options_read(const std::vector<QuoteUpdate> &quotes, Price spot, Timestamp now, int max_days = 30);
std::string read_tag(std::int64_t calls, std::int64_t puts);

class FlowStrategy : public Strategy {
public:
  explicit FlowStrategy(std::vector<std::string> underlyings, int eval_minutes = 30)
    : underlyings_(std::move(underlyings)), eval_minutes_(eval_minutes) {}
  std::string name() const override { return "flow"; }
  void on_event(StrategyContext &ctx, const Event &e) override;

private:
  struct Held {
    OccSymbol contract;
    Price entry = 0;
    std::uint64_t entry_order = 0;
    bool exiting = false;
  };
  void evaluate(StrategyContext &ctx, const std::string &u);
  void manage(StrategyContext &ctx, const std::string &u);
  std::vector<std::string> underlyings_;
  int eval_minutes_;
  std::map<std::string, Timestamp> last_eval_;
  std::map<std::string, Held> held_;
};

}  // namespace ooa

#endif  // OOA_TRADING_STRATEGY_H
