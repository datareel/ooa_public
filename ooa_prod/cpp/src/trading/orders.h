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
// Virtual orders, the fee schedule and the fill simulator.
//
// Orders: single leg (intent BTO / STO open, BTC / STC close) or multi-leg combos (filled all or none at the net
// of the legs' ask/bid); market, limit, stop, stop limit; DAY or GTC.
// States: New -> Accepted | Rejected; Accepted -> PartiallyFilled -> Filled; Accepted/PartiallyFilled ->
// Cancelled (by request) or Expired (DAY orders at the 4:00 PM ET close).
//
// Fill simulator (FillConfig), always from the displayed quote, never the mid:
//   buy at the ask + slippage ticks, sell at the bid - slippage ticks; a limit caps the price (no fill past it)
//   the quantity is capped by the displayed size (ask size for a buy, bid size for a sell) when known
//   market orders are rejected with no quote, no ask (buy) or a zero bid (sell)
//   liquidity floor: opening orders are rejected when open interest or today's volume is below the floor
//   (unknown values fail the floor unless unknown_passes); closing orders are never held back by the floor
//
// Fees (FeeSchedule, a gxConfig file "name = value" in dollars):
//   per_contract, min_per_order (commission floor on an order's first fill), regulatory_per_contract (ORF/OCC
//   pass-through), exercise_fee, assignment_fee
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_ORDERS_H
#define OOA_TRADING_ORDERS_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "event_queue.h"
#include "occ.h"
#include "types.h"

namespace ooa {

enum class OrderState { New, Accepted, Rejected, PartiallyFilled, Filled, Cancelled, Expired };
enum class OrderType { Market, Limit, Stop, StopLimit };
enum class Intent { BTO, STO, BTC, STC };

const char *to_string(OrderState s);
const char *to_string(OrderType t);
const char *to_string(Intent i);
bool parse_intent(const std::string &s, Intent &out);
inline bool is_open(Intent i) { return i == Intent::BTO || i == Intent::STO; }
inline Side side_of(Intent i) { return i == Intent::BTO || i == Intent::BTC ? Side::Buy : Side::Sell; }
inline bool working(OrderState s) { return s == OrderState::Accepted || s == OrderState::PartiallyFilled; }

struct OrderLeg {
  OccSymbol contract;
  Intent intent = Intent::BTO;
  int ratio = 1;
};

struct Order {
  std::uint64_t id = 0;
  OccSymbol contract;
  Intent intent = Intent::BTO;
  OrderType type = OrderType::Market;
  Price limit = 0;
  Price stop = 0;
  bool triggered = false;   // a stop that has triggered works as market / limit
  std::vector<OrderLeg> legs;   // multi-leg (combo) orders; empty for a single leg
  std::string stock;            // a stock order: the ticker (contract unused; 12/06/2026)
  std::int64_t quantity = 0;
  std::string tif = "DAY";
  std::string tag;
  std::vector<std::pair<std::string, std::string>> decision;

  OrderState state = OrderState::New;
  std::int64_t filled = 0;
  Price filled_value = 0;   // sum of fill price x contracts (per share), for the average
  Price fees = 0;
  Timestamp created = 0;
  std::string reason;       // why rejected / cancelled / expired
  Price reserved = 0;       // cash held for this order (buying power)

  std::int64_t remaining() const { return quantity - filled; }
  bool combo() const { return !legs.empty(); }
  bool is_stock() const { return !stock.empty(); }
  // The type it works as now (a triggered stop is a market order, a triggered stop limit a limit order)
  OrderType working_type() const {
    if(type == OrderType::Stop) return triggered ? OrderType::Market : OrderType::Stop;
    if(type == OrderType::StopLimit) return triggered ? OrderType::Limit : OrderType::StopLimit;
    return type;
  }
  Price average_price() const { return filled ? filled_value / filled : 0; }
};

struct FeeSchedule {
  Price per_contract = 6500;           // $0.65
  Price min_per_order = 0;
  Price regulatory_per_contract = 0;
  Price exercise_fee = 0;
  Price assignment_fee = 0;
  Price per_share = 0;                 // stock orders (12/06/2026): commission per share (0: commission free)

  // Fees for a fill of n shares of a stock order
  Price stock_fee(std::int64_t n) const { return per_share * n; }
  // Fees for a fill of n contracts; first: the order's first fill (the commission floor applies once)
  Price fill_fee(std::int64_t n, bool first) const;
  // Load from a gxConfig file; false (and why) when the file is missing or a value is malformed
  bool load(const std::string &path, std::string *error = nullptr);
};

struct FillConfig {
  int slippage_ticks = 0;
  Price tick = 100;                      // $0.01
  bool cap_by_displayed_size = true;
  std::int64_t min_open_interest = 0;
  std::int64_t min_volume = 0;
  bool unknown_passes = false;           // unknown OI/volume passes the floor
  // 12/14/2026 (off: legacy): a multi-leg order on one underlying and one expiry whose payoff at expiry is bounded
  // (a vertical, an iron condor, a butterfly) fills at a net inside that payoff range: a market order closing a
  // $5 wide credit spread never pays more than $5, one selling a debit spread never pays to sell it. Each leg still
  // fills at its far side; the difference goes to one leg's price. Real combo books quote inside this range.
  bool combo_payoff_cap = false;
};

// The fill for an order against a quote: qty 0 when nothing fills
struct FillDecision {
  std::int64_t qty = 0;
  Price price = 0;
  std::string why_not;   // when qty == 0
};

FillDecision simulate_fill(const Order &o, const QuoteUpdate &q, const FillConfig &cfg);

// A stop triggers when the quote reaches it: buy stops when the ask >= stop, sell stops when the bid <= stop (and
// the bid is above zero)
bool stop_triggered(const Order &o, const QuoteUpdate &q);

// A combo's fill (all or none): every leg at its own ask (buys) or bid (sells) with slippage; net = sum of buy legs -
// sum of sell legs (per combo, per share). quotes: one per leg, in leg order (nullptr = no quote)
struct ComboFill {
  bool fills = false;
  Price net = 0;
  std::vector<Price> leg_prices;
  std::string why_not;
};
ComboFill simulate_combo(const Order &o, const std::vector<const QuoteUpdate *> &quotes, const FillConfig &cfg);
// The payoff range at expiry (per share, the order's buy side: debit > 0) of a multi-leg order on one root and one
// expiry; false when the legs differ in root or expiry or the payoff is unbounded
bool combo_payoff_range(const Order &o, Price &lo, Price &hi);

// The liquidity floor for an opening order ("" when it passes)
std::string liquidity_floor(const QuoteUpdate &q, const FillConfig &cfg);

}  // namespace ooa

#endif  // OOA_TRADING_ORDERS_H
