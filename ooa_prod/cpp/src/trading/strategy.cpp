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
// The strategy hook, the options flow read and the example flow strategy (see strategy.h).
// ----------------------------------------------------------- //
#include "strategy.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "calendar.h"
#include "inputs.h"

namespace ooa {

void attach_strategy(Session &s, Strategy &strategy) {
  s.set_hook([&strategy](Session &ss, const Event &e, Timestamp) {
    StrategyContext ctx(ss);
    strategy.on_event(ctx, e);
    if(e.type() == EventType::Timer) {
      const std::string &n = std::get<Timer>(e.payload).name;
      Date d;
      if(n.rfind("close:", 0) == 0 && parse_date(n.substr(6), d)) strategy.on_close(ctx, d);
    }
  });
}

std::string read_tag(std::int64_t calls, std::int64_t puts) {
  if(calls + puts < 500) return "thin";
  if(calls >= 3 * std::max<std::int64_t>(puts, 1)) return "heavy_calls";
  if(puts >= 3 * std::max<std::int64_t>(calls, 1)) return "heavy_puts";
  return "balanced";
}

OptionsRead options_read(const std::vector<QuoteUpdate> &quotes, Price spot, Timestamp now, int max_days) {
  OptionsRead r;
  Date today = utc_to_eastern_date(now);
  std::int64_t top_c = -1, top_p = -1, top_n = -1;
  for(const QuoteUpdate &q : quotes) {
    if(q.volume <= 0) continue;
    std::int64_t days = days_from_civil(q.contract.expiry) - days_from_civil(today);
    if(days < 0 || days > max_days) continue;
    bool call = q.contract.right == OptionRight::Call;
    double strike = q.contract.strike_milli * 10.0;
    bool ntm = spot > 0 && std::fabs(strike - spot) <= 0.10 * spot && days <= 14;
    (call ? r.call_volume : r.put_volume) += q.volume;
    if(ntm) (call ? r.ntm_calls : r.ntm_puts) += q.volume;
    if(call && q.volume > top_c) {
      top_c = q.volume;
      r.top_call = q.contract;
      r.has_top_call = true;
    }
    if(!call && q.volume > top_p) {
      top_p = q.volume;
      r.top_put = q.contract;
      r.has_top_put = true;
    }
    if(days <= 7) {
      (call ? r.near_call_volume : r.near_put_volume) += q.volume;
      if(q.volume > top_n) {
        top_n = q.volume;
        r.near_top = q.contract;
        r.has_near_top = true;
        r.near_top_distance_pct = spot > 0 ? (strike - spot) / spot * 100.0 : 0;
      }
    }
  }
  r.call_put_ratio = r.put_volume ? static_cast<double>(r.call_volume) / r.put_volume : (r.call_volume ? 99.0 : 0.0);
  r.put_share = r.call_volume + r.put_volume ? static_cast<double>(r.put_volume) / (r.call_volume + r.put_volume) : 0.0;
  r.tag = read_tag(r.call_volume, r.put_volume);
  r.near_ratio = r.near_put_volume ? static_cast<double>(r.near_call_volume) / r.near_put_volume : (r.near_call_volume ? 99.0 : 0.0);
  r.near_tag = read_tag(r.near_call_volume, r.near_put_volume);
  return r;
}

namespace {
std::string num(double v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.3g", v);
  return buf;
}
}  // namespace

void FlowStrategy::on_event(StrategyContext &ctx, const Event &e) {
  if(e.type() != EventType::Underlying) return;
  const std::string &u = std::get<UnderlyingQuote>(e.payload).symbol;
  if(!underlyings_.empty() && std::find(underlyings_.begin(), underlyings_.end(), u) == underlyings_.end()) return;
  manage(ctx, u);
  auto it = last_eval_.find(u);
  if(it != last_eval_.end() && ctx.now() - it->second < static_cast<Timestamp>(eval_minutes_) * 60 * kNsPerSecond) return;
  last_eval_[u] = ctx.now();
  evaluate(ctx, u);
}

void FlowStrategy::manage(StrategyContext &ctx, const std::string &u) {
  auto it = held_.find(u);
  if(it == held_.end()) return;
  Held &h = it->second;
  const Order *entry = ctx.order(h.entry_order);
  if(!entry) return;
  if(entry->state == OrderState::Rejected || entry->state == OrderState::Expired || entry->state == OrderState::Cancelled) {
    if(entry->filled == 0) held_.erase(it);
    return;
  }
  std::int64_t pos = ctx.position(h.contract);
  if(pos <= 0) {
    if(h.exiting || entry->state == OrderState::Filled) held_.erase(it);
    return;
  }
  if(h.entry == 0) h.entry = entry->average_price();
  if(h.exiting) return;
  Mark m = ctx.mark(h.contract);
  Date today = utc_to_eastern_date(ctx.now());
  std::int64_t days_left = days_from_civil(h.contract.expiry) - days_from_civil(today);
  std::string why;
  if(m.price >= h.entry * 3 / 2) why = "target +50%";
  else if(m.price <= h.entry / 2) why = "stop -50%";
  else if(days_left <= 1) why = "one day to expiry";
  if(why.empty()) return;
  OrderSubmit o;
  o.intent = "STC";
  o.contract = h.contract;
  o.quantity = pos;
  o.tag = "flow";
  o.decision = {{"strategy", "flow"}, {"exit", why}, {"entry", money_text(h.entry)}, {"mark", money_text(m.price)},
                {"mark_source", m.source}};
  ctx.submit(o);
  h.exiting = true;
}

void FlowStrategy::evaluate(StrategyContext &ctx, const std::string &u) {
  if(held_.count(u)) return;
  Price spot = 0;
  if(!ctx.spot(u, spot)) return;
  std::vector<QuoteUpdate> qs = ctx.quotes_of(u);
  OptionsRead r = options_read(qs, spot, ctx.now());
  bool bull = r.tag == "heavy_calls" && r.near_tag == "heavy_calls";
  bool bear = r.tag == "heavy_puts" && r.near_tag == "heavy_puts";
  if(!bull && !bear) return;
  OptionRight want = bull ? OptionRight::Call : OptionRight::Put;
  Date today = utc_to_eastern_date(ctx.now());
  const QuoteUpdate *best = nullptr;
  for(const QuoteUpdate &q : qs) {
    if(q.contract.right != want || q.bid <= 0 || q.ask <= 0) continue;
    if(days_from_civil(q.contract.expiry) - days_from_civil(today) <= 2) continue;
    if(!best || q.contract.expiry < best->contract.expiry ||
       (q.contract.expiry == best->contract.expiry &&
        std::llabs(q.contract.strike_milli * 10 - spot) < std::llabs(best->contract.strike_milli * 10 - spot)))
      best = &q;
  }
  if(!best) return;
  OrderSubmit o;
  o.intent = "BTO";
  o.contract = best->contract;
  o.quantity = 1;
  o.tag = "flow";
  o.decision = {{"strategy", "flow"},
                {"signal", bull ? "heavy_calls" : "heavy_puts"},
                {"spot", money_text(spot)},
                {"call_volume", std::to_string(r.call_volume)},
                {"put_volume", std::to_string(r.put_volume)},
                {"call_put_ratio", num(r.call_put_ratio)},
                {"put_share", num(r.put_share)},
                {"ntm_calls", std::to_string(r.ntm_calls)},
                {"ntm_puts", std::to_string(r.ntm_puts)},
                {"tag", r.tag},
                {"top_call", r.has_top_call ? r.top_call.to_compact() : ""},
                {"top_put", r.has_top_put ? r.top_put.to_compact() : ""},
                {"near_call_volume", std::to_string(r.near_call_volume)},
                {"near_put_volume", std::to_string(r.near_put_volume)},
                {"near_ratio", num(r.near_ratio)},
                {"near_tag", r.near_tag},
                {"near_top", r.has_near_top ? r.near_top.to_compact() : ""},
                {"near_top_distance_pct", num(r.near_top_distance_pct)},
                {"oi_change", "unknown"},
                {"tape_side", "unknown"},
                {"short_interest", "unknown"},
                {"bid", money_text(best->bid)},
                {"ask", money_text(best->ask)}};
  std::uint64_t id = ctx.submit(o);
  const Order *ord = ctx.order(id);
  if(ord && ord->state != OrderState::Rejected) held_[u] = Held{best->contract, 0, id, false};
}

}  // namespace ooa
