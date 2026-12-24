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
// Session: the virtual trading engine. One event queue and one clock drive market data, orders and timers; the
// ledger keeps the books; the journal records every order, fill and lifecycle event.
//
//   market data   option quotes update the quote cache and work the open orders on that contract; underlying
//                 prints update the spot cache (for marks and expiry)
//   orders        validated (quantity, contract not expired, quote rules, liquidity floor, position, cash
//                 account buying power), then accepted and worked by the fill simulator (trading/orders.h)
//   cash account  buying power = cash - short put collateral (strike x 100 per contract) - cash held for working
//                 orders. Short calls must be covered by shares; short puts must be cash secured.
//   timers        (each runs one second after its time, so prints stamped exactly then are seen first)
//                 close:<date> at 4:00 PM ET expires that day's DAY orders and writes an end-of-day snapshot;
//                 expiry:<date>:<pm|am> at the contract's cutoff settles the expiring positions:
//                 auto-exercise / assignment when in the money by $0.01 or more (physical: 100 shares per
//                 contract at the strike; index options: cash), otherwise expired worthless
//   marks         the quote's mid when two-sided; else a BSM model price at the last spot (flagged "model");
//                 else the last trade (flagged "last")
//
// Journal (one JSON object a line, OSA's ledger shape): {"time": <Eastern ISO>, "event": <name>, "ts": <ns>, ...}
// events: start, order, rejected, accepted, fill, cancelled, expired, exercise, assignment, cash_settlement,
// expired_worthless, snapshot. Order events carry "decision": the inputs given with the order.
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_SESSION_H
#define OOA_TRADING_SESSION_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <map>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "clock.h"
#include "contract.h"
#include "event_queue.h"
#include "json_writer.h"
#include "ledger.h"
#include "analytics.h"
#include "margin.h"
#include "ticket.h"
#include "market_data.h"
#include "orders.h"

namespace ooa {

// Early assignment of short American options, decided at each close with a seeded RNG (deterministic):
//   a short call in the money whose time value is below the dividend going ex on the next weekday: p_dividend
//   a short option deep in the money (time value below deep_time_value): p_deep_itm
// Each contract is drawn separately.
struct EarlyAssignmentConfig {
  bool enabled = false;
  double p_dividend = 0.90;
  double p_deep_itm = 0.20;
  Price deep_time_value = 500;   // $0.05
  std::uint64_t seed = 1;
};

struct DividendEvent {
  std::string ticker;
  Date ex_date;
  Price amount = 0;
};

struct SessionConfig {
  Price starting_cash = 100000LL * kPriceScale;
  std::string account_type = "cash";   // cash or margin (Reg T strategy-based, portfolio/margin.h)
  FeeSchedule fees;
  FillConfig fill;
  double model_vol = 0.30;     // the mark model's volatility when a quote is one sided or missing
  double rate = 0.04;
  bool check_invariants = true;
  bool live = false;           // the clock follows the wall clock (live paper trading)
  // The oldest option quote an order may fill on, a position may be marked at or a take profit / stop judged on
  // (12/22/2026: in an Alpaca outage an order filled on a 345 s old quote). 0: off (replays); the live commands set 60.
  // A stale quote keeps the order working until a fresh one comes. max_stock_age_sec: the same for stock orders,
  // whose price may be OSA's latest bar (up to 180 s old by AlpacaConfig::bar_max_age_sec).
  int max_quote_age_sec = 0;
  int max_stock_age_sec = 0;
  EarlyAssignmentConfig early;
  std::vector<DividendEvent> dividends;
};

class Journal {
public:
  explicit Journal(std::ostream &out) : out_(out) {}
  void append(Timestamp ts, const std::string &event, const JsonObj &fields);
  std::size_t lines() const { return lines_; }
  // The last lines written (the activity log of the windows), oldest first
  const std::deque<std::string> &recent() const { return recent_; }

private:
  std::ostream &out_;
  std::size_t lines_ = 0;
  std::deque<std::string> recent_;
};

// Dollar Greeks of a book: delta in shares (per $1 of the underlying), gamma per $1, theta per calendar day,
// vega per vol point
struct BookGreeks {
  double delta = 0, gamma = 0, theta = 0, vega = 0;
};

struct PreviewLeg {
  OccSymbol contract;
  std::string intent;
  std::int64_t qty = 0;
  Price price = 0;   // the estimated fill: the ask (buy) or bid (sell) with slippage, or the limit
  Price bid = 0, ask = 0;
};

// What an order would do, without placing it (the Manual Trader's preview)
struct OrderPreview {
  bool ok = false;
  std::string reason;            // why the order would be rejected ("" when ok)
  std::vector<PreviewLeg> legs;
  Price net = 0;                 // per combo, per share (debit > 0, credit < 0)
  Price fees = 0;
  Price cash_change = 0;         // the whole order, fees included
  Price bp_before = 0, bp_after = 0;
  Price requirement_before = 0, requirement_after = 0;   // margin: initial requirement; cash: put collateral
  BookGreeks greeks_before, greeks_after;
  PayoffSummary payoff;          // the ticket alone, at the first expiry of its legs
};

struct DaySummary {
  std::string date;
  Price equity = 0, cash = 0, realized = 0, unrealized = 0, fees = 0;
};

struct Mark {
  Price price = 0;
  std::string source = "none";   // mid, model, last, none
};

struct AccountSummary {
  std::string type = "cash";
  Price cash = 0;
  Price collateral = 0;      // cash account: short put collateral
  Price reserved = 0;        // held for working orders
  Price buying_power = 0;    // cash: cash - collateral - reserved; margin: equity - long options - initial - reserved
  Price long_option_value = 0;
  Price initial_requirement = 0;      // margin account
  Price maintenance_requirement = 0;  // margin account
  Price excess = 0;                   // equity - long options - maintenance (margin account)
  bool margin_call = false;
  Price market_value = 0;    // positions at their marks
  Price equity = 0;          // cash + market value
  Price realized = 0;
  Price unrealized = 0;
  Price fees = 0;
  bool model_marks = false;  // a position was marked by the model or a stale last trade
};

struct PositionView {
  std::string instrument;    // O:<compact OCC> or S:<ticker>
  std::int64_t qty = 0;
  int multiplier = 1;
  Price basis = 0;
  Mark mark;
  Price market_value = 0;
  Price unrealized = 0;
};

// An outside venue for a session's orders (a broker account). When a session has one, an accepted option order is
// sent there instead of being worked by the fill simulator, and its fills and its end come back through
// Session::external_fill() / external_end(), journaled like the simulator's. Stock orders are refused, replace is
// not offered, and DAY orders are ended by the venue, not at the close timer.
class Session;
class OrderRouter {
public:
  virtual ~OrderRouter() = default;
  virtual std::string venue() const = 0;               // for the journal ("alpaca paper", ...)
  virtual std::string send(const Order &o) = 0;        // "" = sent; else why not (the order is rejected)
  virtual std::string cancel(const Order &o) = 0;      // "" = cancel asked; the order's end comes back later
  // After each event, under the session lock: read the venue's order status, report through external_fill() /
  // external_end(). The router paces its own reads.
  virtual void poll(Session &s) = 0;
};

class Session {
public:
  using Hook = std::function<void(Session &, const Event &, Timestamp)>;

  Session(SessionConfig cfg, std::ostream &journal, Timestamp start);

  // Queue an order for time ts (it runs in time order with the market data)
  void schedule_order(Timestamp ts, OrderSubmit o);
  // Queue a cancel request
  void schedule_cancel(Timestamp ts, std::uint64_t order_id);
  // Submit / cancel now, from inside a hook (strategies; the session lock is already held there)
  std::uint64_t submit(const OrderSubmit &o);
  bool cancel(std::uint64_t order_id, const std::string &why = "cancel requested");
  // The same from another thread (the HTTP API): takes the session lock; live sessions stamp the wall clock
  std::uint64_t submit_now(const OrderSubmit &o);
  bool cancel_now(std::uint64_t order_id);
  // Readers on other threads hold this while they read (account(), positions(), orders(), ...)
  std::mutex &mutex() { return mu_; }
  // Preview an order (the lock held by the caller); replace = cancel + a new order with the changes (qty/limit/stop
  // when > 0), returns the new id or 0 with why
  OrderPreview preview(const OrderSubmit &o) const;
  std::uint64_t replace_now(std::uint64_t order_id, std::int64_t qty, Price limit, Price stop, std::string &why);
  // The model view of the book (each position with its market state: spot, IV from its mark, time, rate)
  std::vector<std::pair<ModelPosition, MarketState>> model_book() const;
  BookGreeks greeks() const;
  const std::vector<DaySummary> &history() const { return history_; }
  // The book's market states at the last close (Greek attribution since then)
  const std::map<std::string, std::pair<ModelPosition, MarketState>> &close_states() const { return close_states_; }
  const std::deque<std::string> &recent_journal() const { return journal_.recent(); }
  // Write a snapshot line now (thread safe): the books after orders taken outside run()
  void snapshot_now();
  // The same when the session lock is free now; false (nothing written) when another thread holds it
  bool try_snapshot_now();
  // Ask run() to stop after the event in hand (thread safe)
  void request_stop() { stop_requested_ = true; }
  // Restore the books and the working orders recovered from a journal (before run(); see recovery.h)
  void restore(const Ledger &ledger, const std::vector<Order> &working, std::uint64_t next_order_id, const JsonObj &check);

  // Run the source to its end (and the queue to empty, or to `until`), then write the final snapshot
  void run(MarketDataSource &src, Timestamp until = INT64_MAX);
  // Called after each event is handled (strategy hook)
  void set_hook(Hook h) { hook_ = std::move(h); }
  // Send orders to an outside venue (OrderRouter above); nullptr = the fill simulator. Set before run().
  void set_router(OrderRouter *r) { router_ = r; }
  OrderRouter *router() const { return router_; }
  // The venue's fills and ends (the session lock held by the caller). external_fill: qty more contracts (a combo:
  // units) at price per share (a combo: the net, debit > 0), fee in dollars (< 0: the fee schedule's), leg_prices
  // one per leg for a combo. false + why when the order is unknown, not working or the numbers don't fit.
  bool external_fill(std::uint64_t order_id, std::int64_t qty, Price price, Price fee, const std::vector<Price> &leg_prices,
                     std::string &why);
  bool external_end(std::uint64_t order_id, OrderState state, const std::string &why);

  const Ledger &ledger() const { return ledger_; }
  const std::map<std::uint64_t, Order> &orders() const { return orders_; }
  const Order *order(std::uint64_t id) const;
  AccountSummary account() const;
  std::vector<PositionView> positions() const;
  Mark mark(const OccSymbol &c) const;
  const QuoteUpdate *quote(const OccSymbol &c) const;
  // Seconds since the quote was made (0: its time is unknown); stale(): older than max_quote_age_sec (off: never)
  double quote_age_sec(const QuoteUpdate &q) const { return q.ts > 0 && now_ > q.ts ? static_cast<double>(now_ - q.ts) / 1e9 : 0; }
  bool stale_at(const QuoteUpdate &q, Timestamp at) const {
    return cfg_.max_quote_age_sec > 0 && q.ts > 0 && at - q.ts > static_cast<Timestamp>(cfg_.max_quote_age_sec) * kNsPerSecond;
  }
  bool stale(const QuoteUpdate &q) const { return stale_at(q, now_); }
  // The live settings of a running session (the session lock held): the fees of the next fills, the oldest quotes to act on
  void set_fees(const FeeSchedule &f) { cfg_.fees = f; }
  void set_max_quote_age(int option_sec, int stock_sec) {
    cfg_.max_quote_age_sec = option_sec;
    cfg_.max_stock_age_sec = stock_sec;
  }
  // Live: bring now() to the wall clock (the session lock held)
  void wall_now() {
    if(cfg_.live) now_ = std::max(now_, clock_.now());
  }
  bool stock_stale(const std::string &ticker) const;
  // A stock's last quote (bid / ask may be 0: last price only); false when none was seen
  bool stock_quote(const std::string &ticker, Price &bid, Price &ask, Price &last) const;
  // The latest quote of every contract of an underlying seen so far, in OCC order
  std::vector<QuoteUpdate> quotes_of(const std::string &underlying) const;
  bool spot(const std::string &ticker, Price &out) const;
  Timestamp now() const { return now_; }
  const SessionConfig &config() const { return cfg_; }
  // A core's combo_width_cap setting (12/14/2026): multi-leg fills held inside the combination's payoff range
  void set_combo_payoff_cap(bool on) { cfg_.fill.combo_payoff_cap = on; }
  // Invariant failures seen (empty when every check passed)
  const std::vector<std::string> &violations() const { return violations_; }
  std::size_t events_run() const { return events_; }

  static std::string option_instrument(const OccSymbol &c) { return "O:" + c.to_compact(); }
  static std::string stock_instrument(const std::string &t) { return "S:" + t; }

private:
  void handle(const Event &e, Timestamp now);
  void on_quote(const QuoteUpdate &q);
  void on_order(const OrderSubmit &o);
  void on_timer(const Timer &t);
  void work(Order &o, const QuoteUpdate &q);
  // One fill of a single leg order (the simulator's and the venue's): ledger, order, journal
  void fill_single(Order &o, std::int64_t qty, Price price, Price fee, Price bid, Price ask);
  void fill_combo(Order &o, std::int64_t n, Price net, const std::vector<Price> &leg_prices, Price fee_total, bool fee_given);
  void reject(Order &o, const std::string &why);
  std::string validate(Order &o);
  Price reserve_for(const Order &o, std::int64_t qty) const;
  Price collateral() const;
  Price reserved_total() const;
  void end_orders(OrderState state, const std::string &why, const std::function<bool(const Order &)> &which);
  void settle_expiry(const Date &d, SettlementTime st);
  // Close `qty` contracts (signed like the position) at intrinsic value against spot s: exercise / assignment
  // (physical) or cash settlement. Returns the journal fields.
  JsonObj settle_contracts(const std::string &inst, std::int64_t qty, Price s, const char *event, const std::string &why);
  void early_assignments(const Date &d);
  void margin_check(const Date &d);
  void work_combo(Order &o);
  // One "quote_stale" journal line per order, the first time a stale quote keeps it from filling
  void note_stale(const Order &o, const std::string &symbol, Timestamp quote_ts);
  std::set<std::uint64_t> stale_noted_;
  std::string validate_combo(Order &o);
  // Stock orders (12/06/2026)
  std::string validate_stock(Order &o);
  void work_stock(Order &o);
  Price stock_price(const std::string &ticker, bool buy) const;   // the estimated fill: ask (buy) / bid (sell)
  MarginResult margin_now() const;
  // Buying power after the order fully filled at its estimated prices (margin account)
  Price margin_bp_after(const Order &o, std::int64_t qty) const;
  Price margin_buying_power() const;
  void schedule_expiry(const Contract &c);
  void schedule_close(Timestamp t);
  void write_snapshot(const std::string &event);
  void check();
  void check_if_changed();
  std::size_t checked_lines_ = SIZE_MAX, checked_txns_ = SIZE_MAX, checked_orders_ = SIZE_MAX;
  bool check_failed_ = false;
  JsonObj order_fields(const Order &o) const;
  Contract contract_of(const OccSymbol &c) const { return default_contract(c); }

  SessionConfig cfg_;
  Journal journal_;
  EventQueue queue_;
  SimClock clock_;
  Ledger ledger_;
  std::map<std::uint64_t, Order> orders_;
  std::map<OccSymbol, QuoteUpdate> quotes_;      // by contract (OCC order; no symbol text built per quote)
  std::map<std::string, Price> spots_;
  struct StockQuote {
    Price bid = 0, ask = 0, last = 0;
    Timestamp ts = 0;
  };
  std::map<std::string, StockQuote> stock_quotes_;   // each underlying's last bid / ask / last (stock orders)
  std::map<std::string, Timestamp> spot_times_;
  std::set<std::string> timers_;
  std::uint64_t next_order_id_ = 1;
  std::uint64_t next_timer_id_ = 1;
  Timestamp now_ = 0;
  Price journal_cash_ = 0;   // the sum of the journal's cash fields, checked against the ledger
  std::vector<std::string> violations_;
  Order make_order(const OrderSubmit &s, std::string &bad) const;
  std::vector<DaySummary> history_;
  std::map<std::string, std::pair<ModelPosition, MarketState>> close_states_;
  SplitMix64 rng_{1};
  std::mutex mu_;
  std::atomic<bool> stop_requested_{false};
  bool margin_call_ = false;
  std::size_t events_ = 0;
  Hook hook_;
  OrderRouter *router_ = nullptr;
};

// Orders script (CSV, header required, '#' comments): time,intent,symbol,qty,type,limit,tif,tag,decision[,stop]
//   intent COMBO: symbol = legs "BTO:SYM*1|STO:SYM*1", limit = net (debit > 0, credit < 0)
//   type: market, limit, stop, stop_limit; decision: "key=value;key=value" (the inputs recorded with the order)
bool load_orders_csv(const std::string &path, std::vector<std::pair<Timestamp, OrderSubmit>> &out, std::string *error);
std::string orders_csv_header();
std::string orders_csv_row(Timestamp ts, const OrderSubmit &o);

}  // namespace ooa

#endif  // OOA_TRADING_SESSION_H
