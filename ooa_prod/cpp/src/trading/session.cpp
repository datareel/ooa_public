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
// The virtual trading engine (see session.h).
// ----------------------------------------------------------- //
#include "session.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>

#include "bsm.h"
#include "calendar.h"
#include "inputs.h"
#include "iv.h"

namespace ooa {

void Journal::append(Timestamp ts, const std::string &event, const JsonObj &fields) {
  JsonObj rec;
  rec.add("time", eastern_iso(ts)).add("event", event).add("ts", static_cast<std::int64_t>(ts));
  std::string body = fields.dump();
  std::string line = rec.dump();
  if(body.size() > 2) line = line.substr(0, line.size() - 1) + ", " + body.substr(1);
  out_ << line << '\n';
  lines_++;
  recent_.push_back(line);
  if(recent_.size() > 300) recent_.pop_front();
}

namespace {
JsonObj decision_obj(const std::vector<std::pair<std::string, std::string>> &d) {
  JsonObj o;
  for(const auto &kv : d) o.add(kv.first, kv.second);
  return o;
}
}  // namespace

Session::Session(SessionConfig cfg, std::ostream &journal, Timestamp start)
  : cfg_(std::move(cfg)), journal_(journal), clock_(cfg_.live ? SimClock::live() : SimClock::replay(start)), now_(start) {
  ledger_.deposit(start, cfg_.starting_cash, "starting cash");
  journal_cash_ = cfg_.starting_cash;
  rng_ = SplitMix64(cfg_.early.seed);
  JsonObj f;
  f.money("cash", cfg_.starting_cash)
      .add("account", cfg_.account_type)
      .add("fees", JsonObj()
                       .money("per_contract", cfg_.fees.per_contract)
                       .money("min_per_order", cfg_.fees.min_per_order)
                       .money("regulatory_per_contract", cfg_.fees.regulatory_per_contract)
                       .money("exercise_fee", cfg_.fees.exercise_fee)
                       .money("assignment_fee", cfg_.fees.assignment_fee))
      .add("fill", JsonObj()
                       .add("slippage_ticks", cfg_.fill.slippage_ticks)
                       .money("tick", cfg_.fill.tick)
                       .add("cap_by_displayed_size", cfg_.fill.cap_by_displayed_size)
                       .add("min_open_interest", cfg_.fill.min_open_interest)
                       .add("min_volume", cfg_.fill.min_volume)
                       .add("unknown_passes", cfg_.fill.unknown_passes))
      .add("early_assignment", JsonObj()
                                   .add("enabled", cfg_.early.enabled)
                                   .add("p_dividend", cfg_.early.p_dividend)
                                   .add("p_deep_itm", cfg_.early.p_deep_itm)
                                   .money("deep_time_value", cfg_.early.deep_time_value)
                                   .add("seed", cfg_.early.seed))
      .add("mode", "virtual");
  journal_.append(start, "start", f);
}

void Session::schedule_order(Timestamp ts, OrderSubmit o) { queue_.push(ts, std::move(o)); }

void Session::schedule_cancel(Timestamp ts, std::uint64_t order_id) {
  queue_.push(ts, Timer{next_timer_id_++, "cancel:" + std::to_string(order_id)});
}

const Order *Session::order(std::uint64_t id) const {
  auto it = orders_.find(id);
  return it == orders_.end() ? nullptr : &it->second;
}

const QuoteUpdate *Session::quote(const OccSymbol &c) const {
  auto it = quotes_.find(c);
  return it == quotes_.end() ? nullptr : &it->second;
}

std::vector<QuoteUpdate> Session::quotes_of(const std::string &underlying) const {
  std::vector<QuoteUpdate> v;
  for(const auto &kv : quotes_)
    if(contract_of(kv.second.contract).underlying == underlying) v.push_back(kv.second);
  std::sort(v.begin(), v.end(), [](const QuoteUpdate &a, const QuoteUpdate &b) { return a.contract < b.contract; });
  return v;
}

bool Session::spot(const std::string &ticker, Price &out) const {
  auto it = spots_.find(ticker);
  if(it == spots_.end()) return false;
  out = it->second;
  return true;
}

void Session::run(MarketDataSource &src, Timestamp until) {
  std::uint64_t feed_seq = 0;
  bool feed_live = true;
  auto pull = [&]() {
    MarketRecord r;
    if(!feed_live || !src.next(r)) {
      feed_live = false;
      if(!src.error().empty()) journal_.append(now_, "data_error", JsonObj().add("error", src.error()));
      return;
    }
    if(r.kind == MarketRecord::Kind::Option) feed_seq = queue_.push(r.ts, r.quote());
    else feed_seq = queue_.push(r.ts, r.underlying_quote());
  };
  pull();
  while(true) {
    Event e;
    {
      std::lock_guard<std::mutex> g(mu_);
      if(queue_.empty() || queue_.top().ts > until || stop_requested_) break;
      // Live: once the feed has ended, stop instead of waiting on the wall clock for future timers
      if(cfg_.live && !feed_live && queue_.top().ts > clock_.now()) break;
      e = queue_.pop();
    }
    Timestamp t = clock_.advance_to(e.ts);   // live mode may sleep here: not under the lock
    bool from_feed = false;
    {
      std::lock_guard<std::mutex> g(mu_);
      now_ = std::max(now_, t);
      queue_.set_floor(now_);
      handle(e, now_);
      events_++;
      from_feed = feed_live && e.seq == feed_seq;
      if(router_) router_->poll(*this);   // the venue's fills and ends (it paces its own reads)
      if(hook_) hook_(*this, e, now_);
      if(cfg_.check_invariants) check_if_changed();
    }
    if(from_feed) {   // the next record may block (a live source): outside the lock
      MarketRecord r;
      if(!src.next(r)) {
        feed_live = false;
        std::lock_guard<std::mutex> g(mu_);
        if(!src.error().empty()) journal_.append(now_, "data_error", JsonObj().add("error", src.error()));
      } else {
        std::lock_guard<std::mutex> g(mu_);
        if(r.kind == MarketRecord::Kind::Option) feed_seq = queue_.push(r.ts, r.quote());
        else feed_seq = queue_.push(r.ts, r.underlying_quote());
      }
    }
  }
  std::lock_guard<std::mutex> g(mu_);
  write_snapshot("snapshot");
}

void Session::restore(const Ledger &ledger, const std::vector<Order> &working_orders, std::uint64_t next_order_id, const JsonObj &check) {
  std::lock_guard<std::mutex> g(mu_);
  ledger_ = ledger;
  journal_cash_ = ledger_.cash();
  for(const Order &o : working_orders) {
    orders_[o.id] = o;
    if(o.tif == "DAY") schedule_close(now_);
  }
  next_order_id_ = std::max(next_order_id_, next_order_id);
  // Expiry and close timers for the restored positions
  for(const std::string &inst : ledger_.open_instruments())
    if(inst.rfind("O:", 0) == 0)
      if(auto occ = parse_occ(inst.substr(2))) schedule_expiry(contract_of(*occ));
  for(auto &kv : orders_) kv.second.reserved = working(kv.second.state) ? reserve_for(kv.second, kv.second.remaining()) : 0;
  journal_.append(now_, "restart", JsonObj()
                                       .money("cash", ledger_.cash())
                                       .add("positions", static_cast<std::int64_t>(ledger_.open_instruments().size()))
                                       .add("working_orders", static_cast<std::int64_t>(working_orders.size()))
                                       .add("check", check));
}

void Session::snapshot_now() {
  std::lock_guard<std::mutex> g(mu_);
  if(cfg_.live) now_ = std::max(now_, clock_.now());
  write_snapshot("snapshot");
}

bool Session::try_snapshot_now() {
  std::unique_lock<std::mutex> g(mu_, std::try_to_lock);
  if(!g.owns_lock()) return false;
  if(cfg_.live) now_ = std::max(now_, clock_.now());
  write_snapshot("snapshot");
  return true;
}

std::uint64_t Session::submit_now(const OrderSubmit &o) {
  std::lock_guard<std::mutex> g(mu_);
  if(cfg_.live) now_ = std::max(now_, clock_.now());
  return submit(o);
}

bool Session::cancel_now(std::uint64_t id) {
  std::lock_guard<std::mutex> g(mu_);
  if(cfg_.live) now_ = std::max(now_, clock_.now());
  return cancel(id, "cancel requested");
}

void Session::handle(const Event &e, Timestamp) {
  switch(e.type()) {
  case EventType::Quote: on_quote(std::get<QuoteUpdate>(e.payload)); break;
  case EventType::Underlying: {
    const auto &u = std::get<UnderlyingQuote>(e.payload);
    spots_[u.symbol] = u.price;
    spot_times_[u.symbol] = now_;
    stock_quotes_[u.symbol] = StockQuote{u.bid, u.ask, u.price, u.ts};
    for(auto &kv : orders_)   // the stock orders working on this ticker
      if(!router_ && kv.second.is_stock() && kv.second.stock == u.symbol && working(kv.second.state)) work_stock(kv.second);
    break;
  }
  case EventType::Order: on_order(std::get<OrderSubmit>(e.payload)); break;
  case EventType::Timer: on_timer(std::get<Timer>(e.payload)); break;
  }
}

void Session::on_quote(const QuoteUpdate &q) {
  quotes_.insert_or_assign(q.contract, q);
  if(router_) return;   // a venue works the orders
  for(auto &kv : orders_) {
    Order &o = kv.second;
    if(!working(o.state)) continue;
    if(o.combo()) {
      for(const OrderLeg &l : o.legs)
        if(l.contract == q.contract) {
          work_combo(o);
          break;
        }
    } else if(o.contract == q.contract) {
      work(o, q);
    }
  }
}

JsonObj Session::order_fields(const Order &o) const {
  JsonObj f;
  f.add("order_id", o.id);
  if(o.is_stock()) {
    f.add("symbol", o.stock).add("stock", true).add("intent", to_string(o.intent)).add("side", side_of(o.intent) == Side::Buy ? "buy" : "sell");
  } else if(o.combo()) {
    JsonArr legs;
    for(const OrderLeg &l : o.legs)
      legs.push(JsonObj().add("symbol", l.contract.to_compact()).add("intent", to_string(l.intent)).add("ratio", l.ratio));
    f.add("symbol", "COMBO").add("intent", "COMBO").add("legs", legs);
  } else {
    f.add("symbol", o.contract.to_compact())
        .add("intent", to_string(o.intent))
        .add("side", side_of(o.intent) == Side::Buy ? "buy" : "sell");
  }
  f.add("type", to_string(o.type));
  if(o.type == OrderType::Limit || o.type == OrderType::StopLimit) f.money("limit", o.limit);
  else f.null("limit");
  if(o.type == OrderType::Stop || o.type == OrderType::StopLimit) f.money("stop", o.stop);
  f.add("qty", o.quantity).add("tif", o.tif).add("tag", o.tag).add("state", to_string(o.state));
  return f;
}

Order Session::make_order(const OrderSubmit &s, std::string &bad) const {
  Order o;
  o.contract = s.legs.empty() ? s.contract : s.legs.front().contract;
  o.quantity = s.quantity;
  o.limit = s.limit;
  o.stop = s.stop;
  o.tif = s.tif.empty() ? "DAY" : s.tif;
  o.tag = s.tag;
  o.decision = s.decision;
  o.created = now_;
  if(s.type.empty()) o.type = s.limit != 0 ? OrderType::Limit : OrderType::Market;
  else if(s.type == "market") o.type = OrderType::Market;
  else if(s.type == "limit") o.type = OrderType::Limit;
  else if(s.type == "stop") o.type = OrderType::Stop;
  else if(s.type == "stop_limit") o.type = OrderType::StopLimit;
  else bad = "unknown order type " + s.type;
  o.stock = s.stock;
  if(o.is_stock()) {
    if(!parse_intent(s.intent, o.intent) && bad.empty()) bad = "unknown intent " + s.intent;
    if(!s.legs.empty() && bad.empty()) bad = "a stock order has no legs";
    if((o.type == OrderType::Stop || o.type == OrderType::StopLimit) && bad.empty()) bad = "stock orders are market or limit";
  } else if(s.legs.empty()) {
    if(!parse_intent(s.intent, o.intent) && bad.empty()) bad = "unknown intent " + s.intent;
  } else {
    for(const OrderLegSpec &l : s.legs) {
      OrderLeg leg;
      leg.contract = l.contract;
      leg.ratio = l.ratio;
      if(!parse_intent(l.intent, leg.intent) && bad.empty()) bad = "unknown leg intent " + l.intent;
      o.legs.push_back(leg);
    }
    o.intent = o.legs.front().intent;
  }
  return o;
}

std::uint64_t Session::submit(const OrderSubmit &s) {
  std::string bad;
  Order o = make_order(s, bad);
  o.id = s.order_id ? s.order_id : next_order_id_;
  if(orders_.count(o.id)) o.id = next_order_id_;   // a duplicate id gets a fresh one
  next_order_id_ = std::max(next_order_id_, o.id + 1);
  orders_[o.id] = o;
  Order &ord = orders_[o.id];
  journal_.append(now_, "order", order_fields(ord).add("decision", decision_obj(ord.decision)));
  if(!bad.empty()) {
    reject(ord, bad);
    return ord.id;
  }
  if(router_ && ord.is_stock()) {
    reject(ord, "stock orders are not sent to " + router_->venue());
    return ord.id;
  }
  std::string why = ord.is_stock() ? validate_stock(ord) : ord.combo() ? validate_combo(ord) : validate(ord);
  if(!why.empty()) {
    reject(ord, why);
    return ord.id;
  }
  ord.state = OrderState::Accepted;
  ord.reserved = reserve_for(ord, ord.quantity);
  journal_.append(now_, "accepted", JsonObj().add("order_id", ord.id).money("reserved", ord.reserved));
  if(ord.tif == "DAY") schedule_close(now_);
  if(router_) {
    std::string bad_send = router_->send(ord);
    if(!bad_send.empty()) {
      reject(ord, router_->venue() + ": " + bad_send);
      return ord.id;
    }
    journal_.append(now_, "routed", JsonObj().add("order_id", ord.id).add("venue", router_->venue()));
    return ord.id;
  }
  if(ord.is_stock()) {
    work_stock(ord);
  } else if(ord.combo()) {
    work_combo(ord);
  } else if(const QuoteUpdate *q = quote(ord.contract)) {
    work(ord, *q);
  }
  return ord.id;
}

void Session::on_order(const OrderSubmit &o) { submit(o); }

void Session::reject(Order &o, const std::string &why) {
  o.state = OrderState::Rejected;
  o.reason = why;
  o.reserved = 0;
  journal_.append(now_, "rejected", JsonObj().add("order_id", o.id).add("reason", why));
}

Price Session::collateral() const {
  if(cfg_.account_type == "margin") return 0;
  Price c = 0;
  for(const std::string &inst : ledger_.open_instruments()) {
    if(inst.rfind("O:", 0) != 0) continue;
    std::int64_t q = ledger_.position(inst);
    auto occ = parse_occ(inst.substr(2));
    if(q < 0 && occ && occ->right == OptionRight::Put)
      c += (-q) * (occ->strike_milli * 10) * ledger_.multiplier(inst);   // strike_milli * 10 = Price units
  }
  return c;
}

Price Session::reserved_total() const {
  Price r = 0;
  for(const auto &kv : orders_)
    if(working(kv.second.state)) r += kv.second.reserved;
  return r;
}

namespace {
// The estimated per-share price of one leg: the limit (single leg), else the ask (buy) / bid (sell) with slippage
Price leg_estimate(const QuoteUpdate *q, bool buy, const FillConfig &f) {
  if(!q) return 0;
  return buy ? q->ask + f.slippage_ticks * f.tick : std::max<Price>(q->bid - f.slippage_ticks * f.tick, 0);
}
}  // namespace

MarginResult Session::margin_now() const {
  MarginInputs in;
  for(const PositionView &p : positions()) {
    if(p.instrument.rfind("O:", 0) == 0) {
      auto occ = parse_occ(p.instrument.substr(2));
      if(occ) in.options.push_back(MarginPosition{*occ, p.qty, p.multiplier, p.mark.price});
    } else {
      in.shares[p.instrument.substr(2)] += p.qty;
    }
  }
  in.spots = spots_;
  return compute_margin(in);
}

Price Session::margin_buying_power() const {
  AccountSummary a = account();
  return a.buying_power;
}

Price Session::margin_bp_after(const Order &o, std::int64_t qty) const {
  // Positions after the order fills completely, marked as now; cash after paying / receiving the estimates
  std::map<std::string, MarginPosition> opts;
  std::map<std::string, std::int64_t> shares;
  Price cash = ledger_.cash(), mv = 0, long_value = 0;
  for(const PositionView &p : positions()) {
    if(p.instrument.rfind("O:", 0) == 0) {
      auto occ = parse_occ(p.instrument.substr(2));
      if(occ) opts[p.instrument] = MarginPosition{*occ, p.qty, p.multiplier, p.mark.price};
    } else {
      shares[p.instrument.substr(2)] += p.qty;
      mv += p.market_value;
    }
  }
  if(o.is_stock()) {   // shares: the cash at the estimated fill, the shares at the stock's mark
    bool buy = side_of(o.intent) == Side::Buy;
    Price px = o.type == OrderType::Limit ? o.limit : stock_price(o.stock, buy);
    Price mark = 0;
    spot(o.stock, mark);
    cash -= (buy ? 1 : -1) * qty * px + cfg_.fees.stock_fee(qty);
    shares[o.stock] += buy ? qty : -qty;
    mv += (buy ? 1 : -1) * qty * mark;
  }
  std::vector<OrderLeg> legs = o.is_stock() ? std::vector<OrderLeg>{} : o.combo() ? o.legs : std::vector<OrderLeg>{OrderLeg{o.contract, o.intent, 1}};
  for(const OrderLeg &l : legs) {
    bool buy = side_of(l.intent) == Side::Buy;
    std::int64_t n = qty * l.ratio;
    Contract c = contract_of(l.contract);
    Price px = !o.combo() && (o.type == OrderType::Limit || o.type == OrderType::StopLimit) ? o.limit
                                                                                            : leg_estimate(quote(l.contract), buy, cfg_.fill);
    cash -= (buy ? 1 : -1) * n * px * c.multiplier;
    cash -= cfg_.fees.fill_fee(n, true);
    std::string inst = option_instrument(l.contract);
    auto it = opts.find(inst);
    if(it == opts.end()) it = opts.emplace(inst, MarginPosition{l.contract, 0, c.multiplier, mark(l.contract).price}).first;
    it->second.qty += buy ? n : -n;
  }
  MarginInputs in;
  for(auto &kv : opts) {
    in.options.push_back(kv.second);
    Price v = kv.second.qty * kv.second.mark * kv.second.multiplier;
    mv += v;
    if(kv.second.qty > 0) long_value += v;
  }
  in.shares = shares;
  in.spots = spots_;
  MarginResult m = compute_margin(in);
  return cash + mv - long_value - m.initial();
}

Price Session::reserve_for(const Order &o, std::int64_t qty) const {
  if(qty <= 0) return 0;
  if(o.is_stock()) {
    if(cfg_.account_type == "margin") {
      Price before = account().buying_power + reserved_total() - o.reserved;
      return std::max<Price>(before - margin_bp_after(o, qty), 0);
    }
    // Cash account: a buy holds its cost; a sale holds nothing (short sales need a margin account)
    if(side_of(o.intent) != Side::Buy) return 0;
    Price px = o.type == OrderType::Limit ? o.limit : stock_price(o.stock, true);
    return qty * px + cfg_.fees.stock_fee(qty);
  }
  if(cfg_.account_type == "margin" || o.combo()) {
    // What the rest of the order would take from buying power (never negative: a closing order frees it later)
    Price before = account().buying_power + reserved_total() - o.reserved;
    Price after = margin_bp_after(o, qty);
    if(cfg_.account_type != "margin") {
      // Cash account combos (long legs only): the debit and fees
      Price debit = 0;
      for(const OrderLeg &l : o.legs) {
        bool buy = side_of(l.intent) == Side::Buy;
        Price px = leg_estimate(quote(l.contract), buy, cfg_.fill);
        debit += (buy ? 1 : -1) * qty * l.ratio * px * contract_of(l.contract).multiplier + (buy ? cfg_.fees.fill_fee(qty * l.ratio, true) : 0);
      }
      return std::max<Price>(debit, 0);
    }
    return std::max<Price>(before - after, 0);
  }
  Contract c = contract_of(o.contract);
  const QuoteUpdate *q = quote(o.contract);
  Price px = (o.type == OrderType::Limit || o.type == OrderType::StopLimit)
                 ? o.limit
                 : (o.type == OrderType::Stop ? std::max(o.stop, q ? q->ask : 0) + cfg_.fill.slippage_ticks * cfg_.fill.tick
                                              : (q ? q->ask + cfg_.fill.slippage_ticks * cfg_.fill.tick : 0));
  switch(o.intent) {
  case Intent::BTO:
  case Intent::BTC: return qty * px * c.multiplier + cfg_.fees.fill_fee(qty, o.filled == 0);
  case Intent::STO:
    if(o.contract.right == OptionRight::Put) return qty * (o.contract.strike_milli * 10) * c.multiplier;
    return 0;
  case Intent::STC: return 0;
  }
  return 0;
}

std::string Session::validate(Order &o) {
  if(o.quantity <= 0) return "quantity must be positive";
  if(o.tif != "DAY" && o.tif != "GTC") return "time in force " + o.tif + " not supported (DAY or GTC)";
  if((o.type == OrderType::Limit || o.type == OrderType::StopLimit) && o.limit <= 0) return "limit must be positive";
  if((o.type == OrderType::Stop || o.type == OrderType::StopLimit) && o.stop <= 0) return "stop must be positive";
  if(!o.contract.valid()) return "bad contract";
  Contract c = contract_of(o.contract);
  if(now_ >= pricing::expiry_cutoff(c)) return "contract expired";
  const QuoteUpdate *q = quote(o.contract);
  const bool buy = side_of(o.intent) == Side::Buy;
  if(o.type == OrderType::Market) {
    if(!q) return "no quote (market order)";
    if(buy && q->ask <= 0) return "no ask (market order)";
    if(!buy && q->bid <= 0) return "zero bid (market order)";
  }
  if(is_open(o.intent) && (cfg_.fill.min_open_interest > 0 || cfg_.fill.min_volume > 0)) {
    if(!q) return "no quote for the liquidity floor";
    std::string f = liquidity_floor(*q, cfg_.fill);
    if(!f.empty()) return "liquidity floor: " + f;
  }
  const std::string inst = option_instrument(o.contract);
  std::int64_t pos = ledger_.position(inst);
  std::int64_t working_close = 0, working_sto_calls = 0;
  for(const auto &kv : orders_) {
    const Order &w = kv.second;
    if(!working(w.state) || w.id == o.id || w.combo()) continue;
    if(w.contract == o.contract && (w.intent == Intent::BTC || w.intent == Intent::STC)) working_close += w.remaining();
    if(w.intent == Intent::STO && w.contract.right == OptionRight::Call && w.contract.root == o.contract.root)
      working_sto_calls += w.remaining();
  }
  switch(o.intent) {
  case Intent::BTO:
    if(pos < 0) return "position is short: close it with BTC";
    break;
  case Intent::STO:
    if(pos > 0) return "position is long: close it with STC";
    break;
  case Intent::STC:
    if(pos - working_close < o.quantity) return "not enough long contracts to close";
    break;
  case Intent::BTC:
    if(-pos - working_close < o.quantity) return "not enough short contracts to close";
    break;
  }
  if(cfg_.account_type == "margin") {
    if(is_open(o.intent) || o.intent == Intent::BTC) {
      Price after = margin_bp_after(o, o.quantity) - reserved_total();
      // A closing buy that leaves buying power no worse than now is always allowed
      if(after < 0 && !(o.intent == Intent::BTC && after >= margin_buying_power()))
        return "insufficient buying power (margin: short " + money_text(-after) + ")";
    }
    return "";
  }
  if(o.intent == Intent::STO && o.contract.right == OptionRight::Call) {
    // Cash account: a short call must be covered by shares not already covering other short calls
    std::int64_t shares = ledger_.position(stock_instrument(c.underlying));
    std::int64_t short_calls = 0;
    for(const std::string &i : ledger_.open_instruments()) {
      auto occ = i.rfind("O:", 0) == 0 ? parse_occ(i.substr(2)) : std::nullopt;
      if(occ && occ->right == OptionRight::Call && default_contract(*occ).underlying == c.underlying)
        short_calls += std::max<std::int64_t>(-ledger_.position(i), 0);
    }
    if(shares < (short_calls + working_sto_calls + o.quantity) * c.multiplier)
      return "naked short call not allowed in a cash account";
  }
  Price need = reserve_for(o, o.quantity);
  Price bp = ledger_.cash() - collateral() - reserved_total();
  if(o.intent == Intent::BTC && o.contract.right == OptionRight::Put)
    bp += o.quantity * (o.contract.strike_milli * 10) * c.multiplier;   // closing releases collateral
  if(need > bp) return "insufficient buying power (need " + money_text(need) + ", have " + money_text(bp) + ")";
  return "";
}

std::string Session::validate_combo(Order &o) {
  if(o.quantity <= 0) return "quantity must be positive";
  if(o.legs.size() < 2) return "a combo needs two or more legs";
  if(o.tif != "DAY" && o.tif != "GTC") return "time in force " + o.tif + " not supported (DAY or GTC)";
  if(o.type == OrderType::Stop || o.type == OrderType::StopLimit) return "stop orders are single leg only";
  bool shorts = false;
  for(const OrderLeg &l : o.legs) {
    if(l.ratio <= 0) return "leg ratio must be positive";
    if(!l.contract.valid()) return "bad leg contract";
    if(now_ >= pricing::expiry_cutoff(contract_of(l.contract))) return "leg contract expired: " + l.contract.to_compact();
    std::int64_t pos = ledger_.position(option_instrument(l.contract));
    std::int64_t n = o.quantity * l.ratio;
    if(l.intent == Intent::STO || l.intent == Intent::BTC) shorts = true;
    if(l.intent == Intent::STC && pos < n) return "not enough long contracts to close: " + l.contract.to_compact();
    if(l.intent == Intent::BTC && -pos < n) return "not enough short contracts to close: " + l.contract.to_compact();
    if(l.intent == Intent::BTO && pos < 0) return "leg position is short: use BTC for " + l.contract.to_compact();
    if(l.intent == Intent::STO && pos > 0) return "leg position is long: use STC for " + l.contract.to_compact();
    if(is_open(l.intent) && (cfg_.fill.min_open_interest > 0 || cfg_.fill.min_volume > 0)) {
      const QuoteUpdate *q = quote(l.contract);
      if(!q) return "no quote for the liquidity floor: " + l.contract.to_compact();
      std::string f = liquidity_floor(*q, cfg_.fill);
      if(!f.empty()) return "liquidity floor (" + l.contract.to_compact() + "): " + f;
    }
  }
  if(cfg_.account_type != "margin" && shorts) return "multi-leg orders with short legs need a margin account";
  if(o.type == OrderType::Market)
    for(const OrderLeg &l : o.legs)
      if(!quote(l.contract)) return "no quote for leg " + l.contract.to_compact() + " (market order)";
  if(cfg_.account_type == "margin") {
    Price after = margin_bp_after(o, o.quantity) - reserved_total();
    if(after < 0) return "insufficient buying power (margin: short " + money_text(-after) + ")";
  } else {
    Price need = reserve_for(o, o.quantity);
    Price bp = ledger_.cash() - collateral() - reserved_total();
    if(need > bp) return "insufficient buying power (need " + money_text(need) + ", have " + money_text(bp) + ")";
  }
  return "";
}

bool Session::stock_stale(const std::string &ticker) const {
  if(cfg_.max_stock_age_sec <= 0) return false;
  auto it = stock_quotes_.find(ticker);
  return it != stock_quotes_.end() && it->second.ts > 0 &&
         now_ - it->second.ts > static_cast<Timestamp>(cfg_.max_stock_age_sec) * kNsPerSecond;
}

void Session::note_stale(const Order &o, const std::string &symbol, Timestamp quote_ts) {
  if(!stale_noted_.insert(o.id).second) return;
  journal_.append(now_, "quote_stale", JsonObj()
                                           .add("order_id", o.id)
                                           .add("symbol", symbol)
                                           .add("quote_time", eastern_iso(quote_ts))
                                           .add("age_sec", static_cast<std::int64_t>((now_ - quote_ts) / kNsPerSecond))
                                           .add("reason", "no fill on a stale quote: the order waits for a fresh one"));
}

void Session::work(Order &o, const QuoteUpdate &q) {
  if(stale(q)) {   // neither a stop nor a fill on it
    note_stale(o, o.contract.to_compact(), q.ts);
    return;
  }
  if((o.type == OrderType::Stop || o.type == OrderType::StopLimit) && !o.triggered) {
    if(!stop_triggered(o, q)) return;
    o.triggered = true;
    journal_.append(now_, "stop_triggered", JsonObj().add("order_id", o.id).money("stop", o.stop).money("bid", q.bid).money("ask", q.ask));
  }
  FillDecision d = simulate_fill(o, q, cfg_.fill);
  if(d.qty <= 0) return;
  fill_single(o, d.qty, d.price, cfg_.fees.fill_fee(d.qty, o.filled == 0), q.bid, q.ask);
}

void Session::fill_single(Order &o, std::int64_t qty, Price price, Price fee, Price bid, Price ask) {
  Contract c = contract_of(o.contract);
  std::int64_t signed_qty = side_of(o.intent) == Side::Buy ? qty : -qty;
  TradeResult tr = ledger_.trade(now_, option_instrument(o.contract), c.multiplier, signed_qty, price, fee,
                                 std::string(to_string(o.intent)) + " order " + std::to_string(o.id));
  journal_cash_ += tr.cash;
  o.filled += qty;
  o.filled_value += qty * price;
  o.fees += fee;
  o.state = o.remaining() == 0 ? OrderState::Filled : OrderState::PartiallyFilled;
  o.reserved = 0;
  o.reserved = o.state == OrderState::Filled ? 0 : reserve_for(o, o.remaining());
  JsonObj f;
  f.add("order_id", o.id)
      .add("symbol", o.contract.to_compact())
      .add("intent", to_string(o.intent))
      .add("qty", qty)
      .money("price", price)
      .money("fee", fee)
      .money("cash", tr.cash)
      .money("realized", tr.realized)
      .money("bid", bid)
      .money("ask", ask)
      .add("filled", o.filled)
      .add("remaining", o.remaining())
      .add("state", to_string(o.state))
      .add("position", ledger_.position(option_instrument(o.contract)))
      .add("decision", decision_obj(o.decision));
  journal_.append(now_, "fill", f);
  if(is_open(o.intent)) schedule_expiry(c);
}

// ---- stock orders (12/06/2026): the AI trader may trade the underlying's shares ----

bool Session::stock_quote(const std::string &ticker, Price &bid, Price &ask, Price &last) const {
  auto it = stock_quotes_.find(ticker);
  if(it == stock_quotes_.end()) return false;
  bid = it->second.bid;
  ask = it->second.ask;
  last = it->second.last;
  return true;
}

// The estimated per-share fill: a buy at the ask, a sale at the bid (with the fill config's slippage); with no quote
// (a last price only, e.g. OSA's bar feed) the last price plus / minus a half spread of max(1 tick, 0.05%)
Price Session::stock_price(const std::string &ticker, bool buy) const {
  Price bid = 0, ask = 0, last = 0;
  if(!stock_quote(ticker, bid, ask, last)) return 0;
  const Price slip = cfg_.fill.slippage_ticks * cfg_.fill.tick;
  if(buy && ask > 0) return ask + slip;
  if(!buy && bid > 0) return std::max<Price>(bid - slip, 0);
  if(last <= 0) return 0;
  Price half = std::max<Price>(cfg_.fill.tick, last / 2000);
  return buy ? last + half + slip : std::max<Price>(last - half - slip, 0);
}

std::string Session::validate_stock(Order &o) {
  if(o.quantity <= 0) return "quantity must be positive";
  if(o.tif != "DAY" && o.tif != "GTC") return "time in force " + o.tif + " not supported (DAY or GTC)";
  if(o.type == OrderType::Limit && o.limit <= 0) return "limit must be positive";
  if(o.stock.size() > 6 || !std::isupper(static_cast<unsigned char>(o.stock[0]))) return "bad ticker " + o.stock;
  for(char ch : o.stock)
    if(!(std::isupper(static_cast<unsigned char>(ch)) || std::isdigit(static_cast<unsigned char>(ch)) || ch == '.')) return "bad ticker " + o.stock;
  const bool buy = side_of(o.intent) == Side::Buy;
  if(o.type == OrderType::Market && stock_price(o.stock, buy) <= 0) return "no price for " + o.stock + " (market order)";
  std::int64_t pos = ledger_.position(stock_instrument(o.stock)), working_close = 0;
  for(const auto &kv : orders_) {
    const Order &w = kv.second;
    if(working(w.state) && w.id != o.id && w.is_stock() && w.stock == o.stock && (w.intent == Intent::BTC || w.intent == Intent::STC))
      working_close += w.remaining();
  }
  switch(o.intent) {
  case Intent::BTO:
    if(pos < 0) return "position is short: buy to cover with BTC";
    break;
  case Intent::STO:
    if(pos > 0) return "position is long: sell it with STC";
    if(cfg_.account_type != "margin") return "short stock needs a margin account";
    break;
  case Intent::STC:
    if(pos - working_close < o.quantity) return "not enough shares to sell";
    break;
  case Intent::BTC:
    if(-pos - working_close < o.quantity) return "not enough short shares to cover";
    break;
  }
  if(cfg_.account_type == "margin") {
    if(o.intent != Intent::STC) {
      Price after = margin_bp_after(o, o.quantity) - reserved_total();
      if(after < 0 && !(o.intent == Intent::BTC && after >= margin_buying_power()))
        return "insufficient buying power (margin: short " + money_text(-after) + ")";
    }
    return "";
  }
  Price need = reserve_for(o, o.quantity);
  Price bp = ledger_.cash() - collateral() - reserved_total();
  if(need > bp) return "insufficient buying power (need " + money_text(need) + ", have " + money_text(bp) + ")";
  return "";
}

void Session::work_stock(Order &o) {
  if(stock_stale(o.stock)) {
    note_stale(o, o.stock, stock_quotes_[o.stock].ts);
    return;
  }
  const bool buy = side_of(o.intent) == Side::Buy;
  Price px = stock_price(o.stock, buy);
  if(px <= 0) return;
  if(o.type == OrderType::Limit && (buy ? px > o.limit : px < o.limit)) return;
  std::int64_t n = o.remaining();
  Price fee = cfg_.fees.stock_fee(n);
  TradeResult tr = ledger_.trade(now_, stock_instrument(o.stock), 1, buy ? n : -n, px, fee,
                                 std::string(to_string(o.intent)) + " stock order " + std::to_string(o.id));
  journal_cash_ += tr.cash;
  o.filled += n;
  o.filled_value += n * px;
  o.fees += fee;
  o.state = OrderState::Filled;
  o.reserved = 0;
  Price bid = 0, ask = 0, last = 0;
  stock_quote(o.stock, bid, ask, last);
  JsonObj f;
  f.add("order_id", o.id)
      .add("symbol", o.stock)
      .add("stock", true)
      .add("intent", to_string(o.intent))
      .add("qty", n)
      .money("price", px)
      .money("fee", fee)
      .money("cash", tr.cash)
      .money("realized", tr.realized)
      .money("bid", bid)
      .money("ask", ask)
      .money("last", last)
      .add("multiplier", 1)
      .add("filled", o.filled)
      .add("remaining", o.remaining())
      .add("state", to_string(o.state))
      .add("position", ledger_.position(stock_instrument(o.stock)))
      .add("decision", decision_obj(o.decision));
  journal_.append(now_, "fill", f);
}

void Session::work_combo(Order &o) {
  std::vector<const QuoteUpdate *> qs;
  for(const OrderLeg &l : o.legs) {
    qs.push_back(quote(l.contract));
    if(qs.back() && stale(*qs.back())) {   // one old leg makes the whole net old
      note_stale(o, l.contract.to_compact(), qs.back()->ts);
      return;
    }
  }
  ComboFill cf = simulate_combo(o, qs, cfg_.fill);
  if(!cf.fills) return;
  fill_combo(o, o.remaining(), cf.net, cf.leg_prices, 0, false);
}

void Session::fill_combo(Order &o, std::int64_t n, Price net, const std::vector<Price> &leg_prices, Price fee_total, bool fee_given) {
  Price cash = 0, realized = 0, fees = 0;
  JsonArr legs;
  for(std::size_t i = 0; i < o.legs.size(); i++) {
    const OrderLeg &l = o.legs[i];
    Contract c = contract_of(l.contract);
    std::int64_t q = n * l.ratio;
    bool buy = side_of(l.intent) == Side::Buy;
    Price fee = fee_given ? (i == 0 ? fee_total : 0) : cfg_.fees.fill_fee(q, true);
    const QuoteUpdate *lq = quote(l.contract);
    TradeResult tr = ledger_.trade(now_, option_instrument(l.contract), c.multiplier, buy ? q : -q, leg_prices[i], fee,
                                   std::string(to_string(l.intent)) + " combo " + std::to_string(o.id));
    cash += tr.cash;
    realized += tr.realized;
    fees += fee;
    legs.push(JsonObj()
                  .add("symbol", l.contract.to_compact())
                  .add("intent", to_string(l.intent))
                  .add("qty", q)
                  .money("price", leg_prices[i])
                  .money("fee", fee)
                  .money("bid", lq ? lq->bid : 0)
                  .money("ask", lq ? lq->ask : 0)
                  .add("position", ledger_.position(option_instrument(l.contract))));
    if(is_open(l.intent)) schedule_expiry(c);
  }
  journal_cash_ += cash;
  o.filled += n;
  o.filled_value += n * net;
  o.fees += fees;
  o.state = o.remaining() == 0 ? OrderState::Filled : OrderState::PartiallyFilled;
  o.reserved = o.state == OrderState::Filled ? 0 : reserve_for(o, o.remaining());
  JsonObj f;
  f.add("order_id", o.id)
      .add("symbol", "COMBO")
      .add("intent", "COMBO")
      .add("qty", n)
      .money("net", net)
      .money("fee", fees)
      .money("cash", cash)
      .money("realized", realized)
      .add("legs", legs)
      .add("filled", o.filled)
      .add("remaining", o.remaining())
      .add("state", to_string(o.state))
      .add("decision", decision_obj(o.decision));
  journal_.append(now_, "fill", f);
}

bool Session::external_fill(std::uint64_t order_id, std::int64_t qty, Price price, Price fee, const std::vector<Price> &leg_prices,
                            std::string &why) {
  auto it = orders_.find(order_id);
  if(it == orders_.end()) { why = "unknown order"; return false; }
  Order &o = it->second;
  if(!working(o.state)) { why = "order not working"; return false; }
  if(qty <= 0 || qty > o.remaining()) { why = "fill quantity " + std::to_string(qty) + " outside 1.." + std::to_string(o.remaining()); return false; }
  if(o.is_stock()) { why = "stock orders are not routed"; return false; }
  if(o.combo()) {
    if(leg_prices.size() != o.legs.size()) { why = "a combo fill needs one price per leg"; return false; }
    for(Price p : leg_prices) if(p < 0) { why = "a leg price below 0"; return false; }
    fill_combo(o, qty, price, leg_prices, fee, fee >= 0);
    return true;
  }
  if(price <= 0) { why = "a fill price must be above 0"; return false; }
  const QuoteUpdate *q = quote(o.contract);
  fill_single(o, qty, price, fee >= 0 ? fee : cfg_.fees.fill_fee(qty, o.filled == 0), q ? q->bid : 0, q ? q->ask : 0);
  return true;
}

bool Session::external_end(std::uint64_t order_id, OrderState state, const std::string &why) {
  auto it = orders_.find(order_id);
  if(it == orders_.end() || !working(it->second.state)) return false;
  if(state != OrderState::Cancelled && state != OrderState::Expired && state != OrderState::Rejected) return false;
  Order &o = it->second;
  if(state == OrderState::Rejected && o.filled == 0) {
    reject(o, why);
    return true;
  }
  o.state = state == OrderState::Rejected ? OrderState::Cancelled : state;
  o.reason = why;
  o.reserved = 0;
  journal_.append(now_, o.state == OrderState::Expired ? "expired" : "cancelled",
                  JsonObj().add("order_id", o.id).add("filled", o.filled).add("unfilled", o.remaining()).add("reason", why));
  return true;
}

bool Session::cancel(std::uint64_t order_id, const std::string &why) {
  auto it = orders_.find(order_id);
  if(it == orders_.end() || !working(it->second.state)) {
    journal_.append(now_, "cancel_refused", JsonObj().add("order_id", order_id).add("reason", it == orders_.end() ? "unknown order" : "order not working"));
    return false;
  }
  Order &o = it->second;
  if(router_) {     // the venue ends it (external_end); a fill may still come first
    std::string bad = router_->cancel(o);
    if(!bad.empty()) {
      journal_.append(now_, "cancel_refused", JsonObj().add("order_id", order_id).add("reason", router_->venue() + ": " + bad));
      return false;
    }
    journal_.append(now_, "cancel_requested", JsonObj().add("order_id", order_id).add("venue", router_->venue()).add("reason", why));
    return true;
  }
  o.state = OrderState::Cancelled;
  o.reason = why;
  o.reserved = 0;
  journal_.append(now_, "cancelled", JsonObj().add("order_id", o.id).add("filled", o.filled).add("unfilled", o.remaining()).add("reason", why));
  return true;
}

void Session::end_orders(OrderState state, const std::string &why, const std::function<bool(const Order &)> &which) {
  for(auto &kv : orders_) {
    Order &o = kv.second;
    if(!working(o.state) || !which(o)) continue;
    o.state = state;
    o.reason = why;
    o.reserved = 0;
    journal_.append(now_, state == OrderState::Expired ? "expired" : "cancelled",
                    JsonObj().add("order_id", o.id).add("filled", o.filled).add("unfilled", o.remaining()).add("reason", why));
  }
}

void Session::schedule_close(Timestamp t) {
  Date d = utc_to_eastern_date(t);
  std::string name = "close:" + date_text(d);
  if(!timers_.insert(name).second) return;
  // One second after the 4:00 PM close (1:00 PM on an early close), so prints stamped at the close are seen first
  int close = market_close_minute(d);
  queue_.push(eastern_to_utc(d, close / 60, close % 60, 1), Timer{next_timer_id_++, name});
}

void Session::schedule_expiry(const Contract &c) {
  std::string name = "expiry:" + date_text(c.id.expiry) + ":" + to_string(c.settle_time);
  if(!timers_.insert(name).second) return;
  // One second after the cutoff: the settlement price is the last underlying print at or before the cutoff
  queue_.push(pricing::expiry_cutoff(c) + kNsPerSecond, Timer{next_timer_id_++, name});
  // Every weekday close until then: DAY orders, early assignment, the margin check and the daily snapshot
  Date d = utc_to_eastern_date(now_);
  for(int i = 0; i < 400 && !(c.id.expiry < d); i++, d = add_days(d, 1))
    if(weekday(d) != 0 && weekday(d) != 6) schedule_close(eastern_to_utc(d, 12, 0));
}

void Session::on_timer(const Timer &t) {
  const std::string &n = t.name;
  if(n.rfind("cancel:", 0) == 0) {
    cancel(std::strtoull(n.c_str() + 7, nullptr, 10));
  } else if(n.rfind("close:", 0) == 0) {
    Date d;
    parse_date(n.substr(6), d);
    if(!router_)     // a venue ends its own DAY orders (external_end)
      end_orders(OrderState::Expired, "day order expired at the close", [&](const Order &o) {
        return o.tif == "DAY" && !(d < utc_to_eastern_date(o.created));
      });
    if(cfg_.early.enabled && !router_) early_assignments(d);   // a venue's account has its own (the drift check sees them)
    if(cfg_.account_type == "margin") margin_check(d);
    write_snapshot("end_of_day");
  } else if(n.rfind("expiry:", 0) == 0) {
    Date d;
    parse_date(n.substr(7, 10), d);
    settle_expiry(d, n.substr(18) == "am" ? SettlementTime::AM : SettlementTime::PM);
  }
}

JsonObj Session::settle_contracts(const std::string &inst, std::int64_t qty, Price s, const char *event, const std::string &why) {
  auto occ = parse_occ(inst.substr(2));
  Contract c = contract_of(*occ);
  Price k = occ->strike_milli * 10;
  Price intrinsic = occ->right == OptionRight::Call ? std::max<Price>(s - k, 0) : std::max<Price>(k - s, 0);
  JsonObj f;
  f.add("symbol", occ->to_compact()).add("qty", qty).money("strike", k).money("settlement_price", s).money("intrinsic", intrinsic);
  if(!why.empty()) f.add("reason", why);
  bool longpos = qty > 0;
  if(c.settlement == Settlement::Cash) {
    TradeResult tr = ledger_.trade(now_, inst, c.multiplier, -qty, intrinsic, 0, event);
    journal_cash_ += tr.cash;
    f.money("cash", tr.cash).money("realized", tr.realized);
  } else {
    TradeResult close = ledger_.trade(now_, inst, c.multiplier, -qty, intrinsic, 0, event);
    std::int64_t shares = qty * c.multiplier * (occ->right == OptionRight::Call ? 1 : -1);
    Price fee = longpos ? cfg_.fees.exercise_fee : cfg_.fees.assignment_fee;
    TradeResult stock = ledger_.trade(now_, stock_instrument(c.underlying), 1, shares, s, fee, std::string(event) + " shares");
    journal_cash_ += close.cash + stock.cash;
    f.add("shares", shares)
        .add("underlying", c.underlying)
        .money("fee", fee)
        .money("cash", close.cash + stock.cash)
        .money("realized", close.realized + stock.realized)
        .add("share_position", ledger_.position(stock_instrument(c.underlying)));
  }
  return f;
}

void Session::settle_expiry(const Date &d, SettlementTime st) {
  // Working orders on the expiring contracts end first
  end_orders(OrderState::Expired, "contract expired", [&](const Order &o) {
    if(o.combo()) {
      for(const OrderLeg &l : o.legs)
        if(l.contract.expiry == d && contract_of(l.contract).settle_time == st) return true;
      return false;
    }
    return o.contract.expiry == d && contract_of(o.contract).settle_time == st;
  });
  for(const std::string &inst : ledger_.open_instruments()) {
    if(inst.rfind("O:", 0) != 0) continue;
    auto occ = parse_occ(inst.substr(2));
    if(!occ || !(occ->expiry == d)) continue;
    Contract c = contract_of(*occ);
    if(c.settle_time != st) continue;
    std::int64_t qty = ledger_.position(inst);
    if(qty == 0) continue;
    Price s = 0;
    bool have = spot(c.underlying, s);
    Price k = occ->strike_milli * 10;
    Price intrinsic = !have ? 0 : (occ->right == OptionRight::Call ? std::max<Price>(s - k, 0) : std::max<Price>(k - s, 0));
    if(intrinsic >= 100) {   // in the money by $0.01 or more: auto-exercise / assignment / cash settlement
      const char *ev = c.settlement == Settlement::Cash ? "cash_settlement" : (qty > 0 ? "exercise" : "assignment");
      JsonObj f = settle_contracts(inst, qty, s, ev, "");
      f.add("settlement_price_time", eastern_iso(spot_times_[c.underlying]));
      journal_.append(now_, ev, f);
    } else {
      JsonObj f;
      f.add("symbol", occ->to_compact()).add("qty", qty).money("strike", k);
      if(have) f.money("settlement_price", s).add("settlement_price_time", eastern_iso(spot_times_[c.underlying]));
      else f.null("settlement_price");
      f.money("intrinsic", intrinsic);
      TradeResult tr = ledger_.trade(now_, inst, c.multiplier, -qty, 0, 0, "expired worthless");
      journal_cash_ += tr.cash;
      f.money("realized", tr.realized);
      if(!have) f.add("note", "no settlement price: expired worthless");
      journal_.append(now_, "expired_worthless", f);
    }
  }
}

void Session::early_assignments(const Date &d) {
  Date next = add_days(d, 1);
  while(weekday(next) == 0 || weekday(next) == 6) next = add_days(next, 1);
  for(const std::string &inst : ledger_.open_instruments()) {
    if(inst.rfind("O:", 0) != 0) continue;
    std::int64_t qty = ledger_.position(inst);
    if(qty >= 0) continue;
    auto occ = parse_occ(inst.substr(2));
    if(!occ) continue;
    Contract c = contract_of(*occ);
    if(c.exercise != ExerciseStyle::American || occ->expiry == d) continue;   // expiry day: the expiry handles it
    Price s = 0;
    if(!spot(c.underlying, s)) continue;
    Price k = occ->strike_milli * 10;
    Price intrinsic = occ->right == OptionRight::Call ? std::max<Price>(s - k, 0) : std::max<Price>(k - s, 0);
    if(intrinsic < 100) continue;
    Price time_value = std::max<Price>(mark(*occ).price - intrinsic, 0);
    double p = 0;
    std::string why;
    if(occ->right == OptionRight::Call)
      for(const DividendEvent &dv : cfg_.dividends)
        if(dv.ticker == c.underlying && dv.ex_date == next && time_value < dv.amount) {
          p = cfg_.early.p_dividend;
          why = "dividend " + money_text(dv.amount) + " goes ex " + date_text(next) + ", time value " + money_text(time_value);
        }
    if(p == 0 && time_value < cfg_.early.deep_time_value) {
      p = cfg_.early.p_deep_itm;
      why = "deep in the money, time value " + money_text(time_value);
    }
    if(p <= 0) continue;
    std::int64_t assigned = 0;
    for(std::int64_t i = 0; i < -qty; i++)
      if(rng_.uniform() < p) assigned++;
    if(assigned == 0) continue;
    JsonObj f = settle_contracts(inst, -assigned, s, "early_assignment", why);
    f.add("probability", p);
    journal_.append(now_, "early_assignment", f);
  }
}

void Session::margin_check(const Date &) {
  AccountSummary a = account();
  if(a.margin_call && !margin_call_)
    journal_.append(now_, "margin_call", JsonObj().money("equity", a.equity).money("maintenance", a.maintenance_requirement).money("deficit", -a.excess));
  else if(!a.margin_call && margin_call_)
    journal_.append(now_, "margin_call_met", JsonObj().money("excess", a.excess));
  margin_call_ = a.margin_call;
}

Mark Session::mark(const OccSymbol &c) const {
  Mark m;
  const QuoteUpdate *q = quote(c);
  if(q && q->bid > 0 && q->ask > 0) {
    m.price = (q->bid + q->ask) / 2;
    m.source = stale(*q) ? "stale" : "mid";   // stale: still the best value for the books, no reason to trade
    return m;
  }
  Contract ct = contract_of(c);
  Price s = 0;
  if(spot(ct.underlying, s)) {
    double t = pricing::years_to_expiry(now_, ct);
    pricing::BsmInputs in{s / 10000.0, c.strike_milli / 1000.0, t, cfg_.rate, 0.0, cfg_.model_vol, c.right};
    m.price = static_cast<Price>(std::llround(pricing::bsm_price(in) * 10000.0));
    m.source = "model";
    return m;
  }
  if(q && q->last > 0) {
    m.price = q->last;
    m.source = "last";
  }
  return m;
}

std::vector<PositionView> Session::positions() const {
  std::vector<PositionView> out;
  for(const std::string &inst : ledger_.open_instruments()) {
    PositionView p;
    p.instrument = inst;
    p.qty = ledger_.position(inst);
    p.multiplier = ledger_.multiplier(inst);
    p.basis = ledger_.basis(inst);
    if(inst.rfind("O:", 0) == 0) {
      auto occ = parse_occ(inst.substr(2));
      if(occ) p.mark = mark(*occ);
    } else {
      Price s = 0;
      if(spot(inst.substr(2), s)) {
        p.mark.price = s;
        p.mark.source = "last";
      }
    }
    p.market_value = p.qty * p.mark.price * p.multiplier;
    p.unrealized = p.market_value - p.basis;
    out.push_back(p);
  }
  return out;
}

AccountSummary Session::account() const {
  AccountSummary a;
  a.type = cfg_.account_type;
  a.cash = ledger_.cash();
  a.collateral = collateral();
  a.reserved = reserved_total();
  for(const PositionView &p : positions()) {
    a.market_value += p.market_value;
    a.unrealized += p.unrealized;
    if(p.instrument.rfind("O:", 0) == 0 && p.qty > 0) a.long_option_value += p.market_value;
    if(p.mark.source != "mid" && p.instrument.rfind("O:", 0) == 0) a.model_marks = true;
  }
  a.equity = a.cash + a.market_value;
  a.realized = ledger_.realized_pnl();
  a.fees = ledger_.fees_paid();
  if(cfg_.account_type == "margin") {
    MarginResult m = margin_now();
    a.initial_requirement = m.initial();
    a.maintenance_requirement = m.maintenance();
    a.excess = a.equity - a.long_option_value - a.maintenance_requirement;
    a.margin_call = a.excess < 0;
    a.buying_power = a.equity - a.long_option_value - a.initial_requirement - a.reserved;
  } else {
    a.buying_power = a.cash - a.collateral - a.reserved;
  }
  return a;
}

void Session::write_snapshot(const std::string &event) {
  AccountSummary a = account();
  JsonArr pos;
  for(const PositionView &p : positions())
    pos.push(JsonObj()
                 .add("instrument", p.instrument)
                 .add("qty", p.qty)
                 .add("multiplier", p.multiplier)
                 .money("basis", p.basis)
                 .money("mark", p.mark.price)
                 .add("mark_source", p.mark.source)
                 .money("market_value", p.market_value)
                 .money("unrealized", p.unrealized));
  JsonObj f;
  f.add("account", a.type)
      .money("cash", a.cash)
      .money("collateral", a.collateral)
      .money("reserved", a.reserved)
      .money("buying_power", a.buying_power)
      .money("market_value", a.market_value)
      .money("equity", a.equity)
      .money("realized", a.realized)
      .money("unrealized", a.unrealized)
      .money("fees", a.fees)
      .add("model_marks", a.model_marks);
  if(a.type == "margin")
    f.money("initial_requirement", a.initial_requirement)
        .money("maintenance_requirement", a.maintenance_requirement)
        .money("excess", a.excess)
        .add("margin_call", a.margin_call);
  f.add("positions", pos);
  journal_.append(now_, event, f);
  if(event == "end_of_day") {
    DaySummary d{date_text(utc_to_eastern_date(now_)), a.equity, a.cash, a.realized, a.unrealized, a.fees};
    if(!history_.empty() && history_.back().date == d.date) history_.back() = d;
    else history_.push_back(d);
    close_states_.clear();
    for(const auto &pm : model_book()) close_states_[pm.first.name] = pm;
  }
}

// The invariants hold over the ledger and the orders, which change only with a journal line (an order, a fill, a
// settlement, ...) or a ledger transaction: an event that changed neither (most market data) cannot break one, so
// the full check (Ledger::check recomputes every posting of the day) runs only after a change, and again after every
// event while one is broken (each is recorded, as before)
void Session::check_if_changed() {
  std::size_t lines = journal_.lines(), txns = ledger_.transactions().size(), orders = orders_.size();
  if(!check_failed_ && lines == checked_lines_ && txns == checked_txns_ && orders == checked_orders_) return;
  std::size_t before = violations_.size();
  check();
  check_failed_ = violations_.size() != before;
  checked_lines_ = journal_.lines();
  checked_txns_ = ledger_.transactions().size();
  checked_orders_ = orders_.size();
}

void Session::check() {
  std::string why = ledger_.check();
  if(why.empty() && ledger_.cash() != journal_cash_) why = "journal cash " + money_text(journal_cash_) + " != ledger cash " + money_text(ledger_.cash());
  if(why.empty()) {
    for(const auto &kv : orders_) {
      const Order &o = kv.second;
      if(o.filled < 0 || o.filled > o.quantity) why = "order " + std::to_string(o.id) + " filled out of range";
      else if(o.reserved < 0) why = "order " + std::to_string(o.id) + " negative reserve";
      else if(!working(o.state) && o.reserved != 0) why = "order " + std::to_string(o.id) + " holds cash after it ended";
      else if(o.state == OrderState::Filled && o.filled != o.quantity) why = "order " + std::to_string(o.id) + " filled state mismatch";
      if(!why.empty()) break;
    }
  }
  if(why.empty()) {
    // Equity identity: cash + basis of every position = capital + realized - fees
    Price basis = 0;
    for(const std::string &i : ledger_.open_instruments()) basis += ledger_.basis(i);
    if(ledger_.cash() + basis != ledger_.capital() + ledger_.realized_pnl() - ledger_.fees_paid())
      why = "cash + basis != capital + realized - fees";
  }
  if(!why.empty()) {
    violations_.push_back(eastern_iso(now_) + ": " + why);
    journal_.append(now_, "invariant_violation", JsonObj().add("reason", why));
  }
}

// ---- orders script ----

std::string orders_csv_header() { return "time,intent,symbol,qty,type,limit,tif,tag,decision,stop"; }

std::string orders_csv_row(Timestamp ts, const OrderSubmit &o) {
  std::string dec;
  for(const auto &kv : o.decision) dec += (dec.empty() ? "" : ";") + kv.first + "=" + kv.second;
  std::string sym = o.contract.to_compact();
  if(!o.legs.empty()) {
    sym.clear();
    for(const auto &l : o.legs) sym += (sym.empty() ? "" : "|") + l.intent + ":" + l.contract.to_compact() + "*" + std::to_string(l.ratio);
  }
  std::string type = !o.type.empty() ? o.type : (o.limit != 0 ? "limit" : "market");
  return std::to_string(ts) + "," + (o.legs.empty() ? o.intent : "COMBO") + "," + sym + "," + std::to_string(o.quantity) +
         "," + type + "," + (o.limit != 0 ? money_text(o.limit) : "") + "," + o.tif + "," + o.tag + "," + dec + "," +
         (o.stop > 0 ? money_text(o.stop) : "");
}

bool load_orders_csv(const std::string &path, std::vector<std::pair<Timestamp, OrderSubmit>> &out, std::string *error) {
  std::ifstream in(path);
  if(!in) {
    if(error) *error = "cannot open " + path;
    return false;
  }
  std::string line;
  long n = 0;
  bool header = false;
  while(std::getline(in, line)) {
    n++;
    if(!line.empty() && line.back() == '\r') line.pop_back();
    if(line.empty() || line[0] == '#') continue;
    if(!header) {
      header = true;
      if(line.rfind("time,", 0) == 0) continue;
    }
    std::vector<std::string> f;
    std::string cur;
    for(char ch : line) {
      if(ch == ',') {
        f.push_back(cur);
        cur.clear();
      } else {
        cur += ch;
      }
    }
    f.push_back(cur);
    auto bad = [&](const std::string &w) {
      if(error) *error = path + ":" + std::to_string(n) + ": " + w;
      return false;
    };
    if(f.size() < 4) return bad("expected time,intent,symbol,qty[,type,limit,tif,tag,decision,stop]");
    f.resize(10);
    Timestamp ts;
    if(!parse_time(f[0], ts)) return bad("bad time");
    OrderSubmit o;
    o.intent = f[1];
    if(o.intent == "COMBO") {
      std::size_t p = 0;
      std::string legs = f[2];
      while(p <= legs.size()) {
        std::size_t q = legs.find('|', p);
        std::string l = legs.substr(p, q == std::string::npos ? std::string::npos : q - p);
        std::size_t colon = l.find(':'), star = l.find('*');
        if(colon == std::string::npos) return bad("combo leg must be INTENT:SYMBOL[*RATIO]");
        OrderLegSpec leg;
        leg.intent = l.substr(0, colon);
        Intent tmp;
        if(!parse_intent(leg.intent, tmp)) return bad("bad leg intent");
        auto occ = parse_occ(l.substr(colon + 1, star == std::string::npos ? std::string::npos : star - colon - 1));
        if(!occ) return bad("bad leg OCC symbol");
        leg.contract = *occ;
        leg.ratio = star == std::string::npos ? 1 : std::atoi(l.c_str() + star + 1);
        if(leg.ratio <= 0) return bad("bad leg ratio");
        o.legs.push_back(leg);
        if(q == std::string::npos) break;
        p = q + 1;
      }
      o.contract = o.legs.front().contract;
    } else {
      Intent tmp;
      if(!parse_intent(o.intent, tmp)) return bad("intent must be BTO, STO, BTC, STC or COMBO");
      if(f[2].rfind("S:", 0) == 0 && f[2].size() > 2) {   // shares (12/06/2026): S:TICKER
        o.stock = f[2].substr(2);
      } else {
        auto occ = parse_occ(f[2]);
        if(!occ) return bad("bad OCC symbol or S:TICKER");
        o.contract = *occ;
      }
      o.side = side_of(tmp);
    }
    char *end = nullptr;
    o.quantity = std::strtoll(f[3].c_str(), &end, 10);
    if(!end || *end || o.quantity <= 0) return bad("bad quantity");
    o.type = f[4];
    if(!o.type.empty() && o.type != "market" && o.type != "limit" && o.type != "stop" && o.type != "stop_limit")
      return bad("type must be market, limit, stop or stop_limit");
    if(!f[5].empty() && !parse_money(f[5], o.limit)) return bad("bad limit");
    if((o.type == "limit" || o.type == "stop_limit") && f[5].empty()) return bad("limit price missing");
    if(!f[9].empty() && !parse_money(f[9], o.stop)) return bad("bad stop");
    if((o.type == "stop" || o.type == "stop_limit") && o.stop <= 0) return bad("stop price missing");
    o.tif = f[6].empty() ? "DAY" : f[6];
    o.tag = f[7];
    std::string dec = f[8];
    std::size_t p = 0;
    while(p < dec.size()) {
      std::size_t q = dec.find(';', p);
      std::string kv = dec.substr(p, q == std::string::npos ? std::string::npos : q - p);
      std::size_t eq = kv.find('=');
      if(!kv.empty()) o.decision.emplace_back(kv.substr(0, eq), eq == std::string::npos ? "" : kv.substr(eq + 1));
      if(q == std::string::npos) break;
      p = q + 1;
    }
    out.emplace_back(ts, o);
  }
  return true;
}

// ---- the windows' helpers: model book, Greeks, preview, replace ----

std::vector<std::pair<ModelPosition, MarketState>> Session::model_book() const {
  std::vector<std::pair<ModelPosition, MarketState>> out;
  for(const PositionView &v : positions()) {
    ModelPosition mp;
    MarketState ms;
    ms.r = cfg_.rate;
    mp.name = v.instrument;
    mp.qty = static_cast<double>(v.qty);
    if(v.instrument.rfind("S:", 0) == 0) {
      mp.stock = true;
      mp.multiplier = 1;
      ms.spot = v.mark.price / 10000.0;
    } else {
      auto occ = parse_occ(v.instrument.substr(2));
      if(!occ) continue;
      Contract c = contract_of(*occ);
      Price sp = 0;
      if(!spot(c.underlying, sp)) continue;
      mp.right = occ->right;
      mp.strike = occ->strike_milli / 1000.0;
      mp.multiplier = c.multiplier;
      ms.spot = sp / 10000.0;
      ms.t = pricing::years_to_expiry(now_, c);
      pricing::BsmInputs in{ms.spot, mp.strike, ms.t, ms.r, 0, 0, occ->right};
      pricing::IvResult iv = pricing::bsm_implied_vol(v.mark.price / 10000.0, in);
      ms.vol = iv.status == pricing::IvStatus::Ok ? iv.sigma : cfg_.model_vol;
    }
    out.emplace_back(mp, ms);
  }
  return out;
}

namespace {
BookGreeks greeks_of(const std::vector<std::pair<ModelPosition, MarketState>> &book) {
  BookGreeks g;
  for(const auto &pm : book) {
    const ModelPosition &p = pm.first;
    const MarketState &m = pm.second;
    if(p.stock) {
      g.delta += p.qty;
      continue;
    }
    pricing::Greeks x = pricing::bsm_greeks(pricing::BsmInputs{m.spot, p.strike, m.t, m.r, m.q, m.vol, p.right});
    double n = p.qty * p.multiplier;
    g.delta += n * x.delta;
    g.gamma += n * x.gamma;
    g.theta += n * x.theta_per_day;
    g.vega += n * x.vega_per_point;
  }
  return g;
}
}  // namespace

BookGreeks Session::greeks() const { return greeks_of(model_book()); }

OrderPreview Session::preview(const OrderSubmit &s) const {
  OrderPreview pv;
  std::string bad;
  Order o = make_order(s, bad);
  o.id = 0;
  if(bad.empty())
    bad = o.is_stock() ? const_cast<Session *>(this)->validate_stock(o)
                       : o.combo() ? const_cast<Session *>(this)->validate_combo(o) : const_cast<Session *>(this)->validate(o);
  pv.reason = bad;
  pv.ok = bad.empty();
  AccountSummary a = account();
  pv.bp_before = a.buying_power;
  pv.requirement_before = cfg_.account_type == "margin" ? a.initial_requirement : a.collateral;
  pv.greeks_before = greeks();
  if(o.is_stock()) {   // shares: no option legs; the fill, the cash, buying power, the delta after and the payoff
    bool buy = side_of(o.intent) == Side::Buy;
    Price px = o.type == OrderType::Limit ? o.limit : stock_price(o.stock, buy);
    std::int64_t n = o.quantity;
    pv.net = (buy ? 1 : -1) * px;
    pv.fees = cfg_.fees.stock_fee(n);
    pv.cash_change = (buy ? -1 : 1) * n * px - pv.fees;
    pv.greeks_after = pv.greeks_before;
    pv.greeks_after.delta += buy ? n : -n;
    if(cfg_.account_type == "margin") {
      pv.bp_after = margin_bp_after(o, n) - reserved_total();
      MarginInputs in;
      for(const PositionView &p : positions()) {
        if(p.instrument.rfind("O:", 0) == 0) {
          auto occ = parse_occ(p.instrument.substr(2));
          if(occ) in.options.push_back(MarginPosition{*occ, p.qty, p.multiplier, p.mark.price});
        } else {
          in.shares[p.instrument.substr(2)] += p.qty;
        }
      }
      in.shares[o.stock] += buy ? n : -n;
      in.spots = spots_;
      pv.requirement_after = compute_margin(in).initial();
    } else {
      pv.bp_after = pv.bp_before + pv.cash_change;
      pv.requirement_after = pv.requirement_before;
    }
    Price sp = 0;
    if(spot(o.stock, sp) && sp > 0) {
      PayoffLeg pl;
      pl.stock = true;
      pl.qty = static_cast<double>(buy ? n : -n);
      pl.multiplier = 1;
      pl.entry = px / 10000.0;
      pv.payoff = summarize({pl}, sp / 10000.0 * 0.6, sp / 10000.0 * 1.4, 300);
    }
    return pv;
  }
  std::vector<OrderLeg> legs = o.combo() ? o.legs : std::vector<OrderLeg>{OrderLeg{o.contract, o.intent, 1}};
  auto book = model_book();
  std::vector<PayoffLeg> pay;
  Date horizon{9999, 12, 31};
  for(const OrderLeg &l : legs)
    if(l.contract.expiry < horizon) horizon = l.contract.expiry;
  Price collateral_change = 0;
  for(const OrderLeg &l : legs) {
    if(!l.contract.valid()) continue;
    const QuoteUpdate *q = quote(l.contract);
    bool buy = side_of(l.intent) == Side::Buy;
    std::int64_t n = o.quantity * l.ratio;
    Price px;
    if(!o.combo() && (o.type == OrderType::Limit || o.type == OrderType::StopLimit)) px = o.limit;
    else if(!o.combo() && o.type == OrderType::Stop) px = o.stop;
    else px = q ? (buy ? q->ask + cfg_.fill.slippage_ticks * cfg_.fill.tick : std::max<Price>(q->bid - cfg_.fill.slippage_ticks * cfg_.fill.tick, 0)) : 0;
    Contract c = contract_of(l.contract);
    Price fee = cfg_.fees.fill_fee(n, true);
    pv.legs.push_back(PreviewLeg{l.contract, to_string(l.intent), n, px, q ? q->bid : 0, q ? q->ask : 0});
    pv.net += (buy ? 1 : -1) * px * l.ratio;
    pv.fees += fee;
    pv.cash_change += (buy ? -1 : 1) * n * px * c.multiplier - fee;
    if(l.contract.right == OptionRight::Put && cfg_.account_type != "margin") {
      Price k = l.contract.strike_milli * 10 * c.multiplier * n;
      if(l.intent == Intent::STO) collateral_change += k;
      if(l.intent == Intent::BTC) collateral_change -= k;
    }
    // The leg in the book after the trade (for the Greeks) and in the payoff
    ModelPosition mp;
    MarketState ms;
    mp.name = option_instrument(l.contract);
    mp.right = l.contract.right;
    mp.strike = l.contract.strike_milli / 1000.0;
    mp.multiplier = c.multiplier;
    mp.qty = static_cast<double>(buy ? n : -n);
    Price sp = 0;
    double iv = cfg_.model_vol;
    if(spot(c.underlying, sp)) {
      ms.spot = sp / 10000.0;
      ms.t = pricing::years_to_expiry(now_, c);
      ms.r = cfg_.rate;
      Mark mk = mark(l.contract);
      pricing::IvResult r = pricing::bsm_implied_vol(mk.price / 10000.0, pricing::BsmInputs{ms.spot, mp.strike, ms.t, ms.r, 0, 0, mp.right});
      if(r.status == pricing::IvStatus::Ok) iv = r.sigma;
      ms.vol = iv;
      book.emplace_back(mp, ms);
    }
    PayoffLeg pl;
    pl.right = l.contract.right;
    pl.strike = mp.strike;
    pl.qty = mp.qty;
    pl.multiplier = c.multiplier;
    pl.entry = px / 10000.0;
    pl.iv = iv;
    pl.r = cfg_.rate;
    pl.t_after = l.contract.expiry == horizon ? 0.0 : (days_from_civil(l.contract.expiry) - days_from_civil(horizon)) / 365.0;
    pay.push_back(pl);
  }
  pv.greeks_after = greeks_of(book);
  if(cfg_.account_type == "margin") {
    pv.bp_after = pv.ok || o.quantity > 0 ? margin_bp_after(o, o.quantity) - reserved_total() : pv.bp_before;
    // The requirement after: buying power after = equity after - long options after - requirement after
    MarginInputs in;
    std::map<std::string, MarginPosition> opts;
    for(const auto &pm : book)
      if(!pm.first.stock) {
        auto occ = parse_occ(pm.first.name.substr(2));
        if(!occ) continue;
        auto &mpos = opts[pm.first.name];
        mpos.contract = *occ;
        mpos.multiplier = static_cast<int>(pm.first.multiplier);
        mpos.qty += static_cast<std::int64_t>(pm.first.qty);
        mpos.mark = mark(*occ).price;
      } else {
        in.shares[pm.first.name.substr(2)] += static_cast<std::int64_t>(pm.first.qty);
      }
    for(auto &kv : opts) in.options.push_back(kv.second);
    in.spots = spots_;
    pv.requirement_after = compute_margin(in).initial();
  } else {
    pv.bp_after = pv.bp_before + pv.cash_change - collateral_change;
    pv.requirement_after = pv.requirement_before + collateral_change;
  }
  // The payoff over a range around the strikes and the price
  double lo = 1e300, hi = 0;
  Price sp = 0;
  if(!legs.empty() && spot(contract_of(legs.front().contract).underlying, sp)) {
    lo = std::min(lo, sp / 10000.0);
    hi = std::max(hi, sp / 10000.0);
  }
  for(const PayoffLeg &l : pay) {
    lo = std::min(lo, l.strike);
    hi = std::max(hi, l.strike);
  }
  if(hi > 0) pv.payoff = summarize(pay, lo * 0.6, hi * 1.4, 300);
  return pv;
}

std::uint64_t Session::replace_now(std::uint64_t order_id, std::int64_t qty, Price limit, Price stop, std::string &why) {
  if(router_) {
    why = "replace is not offered for orders sent to " + router_->venue() + ": cancel, then place a new order";
    return 0;
  }
  std::lock_guard<std::mutex> g(mu_);
  if(cfg_.live) now_ = std::max(now_, clock_.now());
  auto it = orders_.find(order_id);
  if(it == orders_.end() || !working(it->second.state)) {
    why = it == orders_.end() ? "unknown order" : "order not working";
    return 0;
  }
  const Order old = it->second;
  OrderSubmit s;
  s.contract = old.contract;
  s.intent = old.combo() ? "COMBO" : to_string(old.intent);
  for(const OrderLeg &l : old.legs) s.legs.push_back(OrderLegSpec{l.contract, to_string(l.intent), l.ratio});
  s.quantity = (qty > 0 ? qty : old.quantity) - old.filled;
  if(s.quantity <= 0) {
    why = "the new quantity is not above what has filled";
    return 0;
  }
  s.type = to_string(old.type);
  s.limit = limit != 0 ? limit : old.limit;
  s.stop = stop > 0 ? stop : old.stop;
  s.tif = old.tif;
  s.tag = old.tag;
  s.decision = old.decision;
  s.decision.emplace_back("replaces", std::to_string(order_id));
  cancel(order_id, "replaced");
  journal_.append(now_, "replace", JsonObj().add("order_id", order_id).add("qty", s.quantity).money("limit", s.limit).money("stop", s.stop));
  std::uint64_t id = submit(s);
  const Order *n = order(id);
  if(n && n->state == OrderState::Rejected) why = n->reason;
  return id;
}

}  // namespace ooa
