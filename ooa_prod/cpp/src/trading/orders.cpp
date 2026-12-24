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
// Orders, fees and the fill simulator (see orders.h).
// ----------------------------------------------------------- //
#include "gxdlcode.h"

#include "orders.h"

#include <algorithm>

#include "gxconfig.h"
#include "json_writer.h"

namespace ooa {

const char *to_string(OrderState s) {
  switch(s) {
  case OrderState::New: return "new";
  case OrderState::Accepted: return "accepted";
  case OrderState::Rejected: return "rejected";
  case OrderState::PartiallyFilled: return "partially_filled";
  case OrderState::Filled: return "filled";
  case OrderState::Cancelled: return "cancelled";
  case OrderState::Expired: return "expired";
  }
  return "?";
}

const char *to_string(OrderType t) {
  switch(t) {
  case OrderType::Market: return "market";
  case OrderType::Limit: return "limit";
  case OrderType::Stop: return "stop";
  case OrderType::StopLimit: return "stop_limit";
  }
  return "?";
}

const char *to_string(Intent i) {
  switch(i) {
  case Intent::BTO: return "BTO";
  case Intent::STO: return "STO";
  case Intent::BTC: return "BTC";
  case Intent::STC: return "STC";
  }
  return "?";
}

bool parse_intent(const std::string &s, Intent &out) {
  if(s == "BTO") out = Intent::BTO;
  else if(s == "STO") out = Intent::STO;
  else if(s == "BTC") out = Intent::BTC;
  else if(s == "STC") out = Intent::STC;
  else return false;
  return true;
}

Price FeeSchedule::fill_fee(std::int64_t n, bool first) const {
  Price commission = per_contract * n;
  if(first) commission = std::max(commission, min_per_order);
  return commission + regulatory_per_contract * n;
}

bool FeeSchedule::load(const std::string &path, std::string *error) {
  gxConfig cfg;
  if(!cfg.Load(path)) {
    if(error) *error = "cannot read fee schedule " + path;
    return false;
  }
  FeeSchedule f = *this;
  struct Field {
    const char *name;
    Price *dst;
  } fields[] = {{"per_contract", &f.per_contract},
                {"min_per_order", &f.min_per_order},
                {"regulatory_per_contract", &f.regulatory_per_contract},
                {"exercise_fee", &f.exercise_fee},
                {"assignment_fee", &f.assignment_fee},
                {"per_share", &f.per_share}};
  for(const Field &fl : fields) {
    if(!cfg.HasValue(fl.name)) continue;
    Price v = 0;
    if(!parse_money(cfg.GetString(fl.name), v) || v < 0) {
      if(error) *error = path + ": bad value for " + fl.name;
      return false;
    }
    *fl.dst = v;
  }
  *this = f;
  return true;
}

std::string liquidity_floor(const QuoteUpdate &q, const FillConfig &cfg) {
  if(cfg.min_open_interest > 0) {
    if(q.open_interest < 0 && !cfg.unknown_passes) return "open interest unknown (floor " + std::to_string(cfg.min_open_interest) + ")";
    if(q.open_interest >= 0 && q.open_interest < cfg.min_open_interest)
      return "open interest " + std::to_string(q.open_interest) + " below floor " + std::to_string(cfg.min_open_interest);
  }
  if(cfg.min_volume > 0) {
    if(q.volume < 0 && !cfg.unknown_passes) return "volume unknown (floor " + std::to_string(cfg.min_volume) + ")";
    if(q.volume >= 0 && q.volume < cfg.min_volume)
      return "volume " + std::to_string(q.volume) + " below floor " + std::to_string(cfg.min_volume);
  }
  return "";
}

bool stop_triggered(const Order &o, const QuoteUpdate &q) {
  if(side_of(o.intent) == Side::Buy) return q.ask > 0 && q.ask >= o.stop;
  return q.bid > 0 && q.bid <= o.stop;
}

bool combo_payoff_range(const Order &o, Price &lo, Price &hi) {
  if(o.legs.size() < 2) return false;
  const OccSymbol &f = o.legs.front().contract;
  std::vector<Price> points = {0};
  std::int64_t slope = 0;   // the payoff's slope above the highest strike: the calls bought less the calls sold
  for(const OrderLeg &l : o.legs) {
    if(l.contract.root != f.root || !(l.contract.expiry == f.expiry)) return false;
    points.push_back(l.contract.strike_milli * 10);
    if(l.contract.right == OptionRight::Call) slope += (side_of(l.intent) == Side::Buy ? 1 : -1) * l.ratio;
  }
  if(slope != 0) return false;
  bool first = true;
  for(Price s : points) {
    Price v = 0;
    for(const OrderLeg &l : o.legs) {
      Price k = l.contract.strike_milli * 10;
      Price intrinsic = l.contract.right == OptionRight::Call ? std::max<Price>(s - k, 0) : std::max<Price>(k - s, 0);
      v += (side_of(l.intent) == Side::Buy ? 1 : -1) * intrinsic * l.ratio;
    }
    if(first || v < lo) lo = v;
    if(first || v > hi) hi = v;
    first = false;
  }
  return true;
}

ComboFill simulate_combo(const Order &o, const std::vector<const QuoteUpdate *> &quotes, const FillConfig &cfg) {
  ComboFill f;
  const Price slip = cfg.slippage_ticks * cfg.tick;
  for(std::size_t i = 0; i < o.legs.size(); i++) {
    const OrderLeg &l = o.legs[i];
    const QuoteUpdate *q = i < quotes.size() ? quotes[i] : nullptr;
    if(!q) {
      f.why_not = "no quote for leg " + l.contract.to_compact();
      return f;
    }
    bool buy = side_of(l.intent) == Side::Buy;
    std::int64_t shown = buy ? q->ask_size : q->bid_size;
    if(buy && q->ask <= 0) {
      f.why_not = "no ask for leg " + l.contract.to_compact();
      return f;
    }
    if(!buy && q->bid <= 0) {
      f.why_not = "zero bid for leg " + l.contract.to_compact();
      return f;
    }
    Price px = buy ? q->ask + slip : q->bid - slip;
    if(px <= 0) {
      f.why_not = "leg price after slippage is zero";
      return f;
    }
    if(cfg.cap_by_displayed_size && shown >= 0 && shown < o.remaining() * l.ratio) {
      f.why_not = "all or none: not enough displayed size on " + l.contract.to_compact();
      return f;
    }
    f.leg_prices.push_back(px);
    f.net += (buy ? 1 : -1) * px * l.ratio;
  }
  Price lo = 0, hi = 0;
  if(cfg.combo_payoff_cap && combo_payoff_range(o, lo, hi) && (f.net < lo || f.net > hi)) {
    // Held inside the payoff range: the difference goes to one leg, a sold leg's price up (net lower) or a bought
    // leg's price down (net higher), so every leg price stays above zero
    Price want = std::min(std::max(f.net, lo), hi), d = want - f.net;
    bool done = false;
    for(std::size_t i = 0; i < o.legs.size() && !done; i++) {
      const OrderLeg &l = o.legs[i];
      bool buy = side_of(l.intent) == Side::Buy;
      if(d < 0 && !buy) f.leg_prices[i] += (-d) / l.ratio, done = true;   // receive more for the sold leg
      else if(d > 0 && buy) f.leg_prices[i] += d / l.ratio, done = true;  // a bought leg costs more (net up to lo)
    }
    if(done) {
      f.net = 0;
      for(std::size_t i = 0; i < o.legs.size(); i++) f.net += (side_of(o.legs[i].intent) == Side::Buy ? 1 : -1) * f.leg_prices[i] * o.legs[i].ratio;
    }
  }
  if(o.working_type() == OrderType::Limit && f.net > o.limit) {
    f.why_not = "net " + std::to_string(f.net) + " worse than limit";
    f.leg_prices.clear();
    return f;
  }
  f.fills = true;
  return f;
}

FillDecision simulate_fill(const Order &o, const QuoteUpdate &q, const FillConfig &cfg) {
  FillDecision d;
  if(o.working_type() == OrderType::Stop || o.working_type() == OrderType::StopLimit) {
    d.why_not = "stop not triggered";
    return d;
  }
  const bool buy = side_of(o.intent) == Side::Buy;
  const Price slip = cfg.slippage_ticks * cfg.tick;
  std::int64_t shown = buy ? q.ask_size : q.bid_size;
  if(buy) {
    if(q.ask <= 0) {
      d.why_not = "no ask";
      return d;
    }
    Price px = q.ask + slip;
    if(o.working_type() == OrderType::Limit) {
      if(q.ask > o.limit) {
        d.why_not = "ask above limit";
        return d;
      }
      px = std::min(px, o.limit);
    }
    d.price = px;
  } else {
    if(q.bid <= 0) {
      d.why_not = "zero bid";
      return d;
    }
    Price px = q.bid - slip;
    if(o.working_type() == OrderType::Limit) {
      if(q.bid < o.limit) {
        d.why_not = "bid below limit";
        return d;
      }
      px = std::max(px, o.limit);
    }
    if(px <= 0) {
      d.why_not = "bid less slippage is zero";
      return d;
    }
    d.price = px;
  }
  std::int64_t qty = o.remaining();
  if(cfg.cap_by_displayed_size && shown >= 0) qty = std::min(qty, shown);
  if(qty <= 0) {
    d.why_not = "no displayed size";
    d.price = 0;
    return d;
  }
  d.qty = qty;
  return d;
}

}  // namespace ooa
