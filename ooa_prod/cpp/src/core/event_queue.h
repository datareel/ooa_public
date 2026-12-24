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
// EventQueue: the single time-ordered queue of everything that happens in an ooa session (quote updates, order
// submissions, timers). Events come out by timestamp; events with the same timestamp come out in the order they
// were pushed (each push takes the next sequence number), so a replay of the same inputs always runs the same
// events in the same order.
//
// run_events() is the loop: pop the earliest event, bring the clock to it, hand it to the handler. The handler may
// push more events (a fill, a timer); an event pushed for a time before the clock's now runs at now, after the
// events already queued for now.
// ----------------------------------------------------------- //
#ifndef OOA_CORE_EVENT_QUEUE_H
#define OOA_CORE_EVENT_QUEUE_H

#include <cstdint>
#include <functional>
#include <queue>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "clock.h"
#include "occ.h"
#include "types.h"

namespace ooa {

// One OPRA top-of-book update for a contract (with the day's volume and open interest when the source has them;
// -1 = unknown)
struct QuoteUpdate {
  OccSymbol contract;
  Price bid = 0;
  Price ask = 0;
  std::int64_t bid_size = 0;
  std::int64_t ask_size = 0;
  Price last = 0;
  std::int64_t volume = -1;
  std::int64_t open_interest = -1;
  // When the exchange made this quote (12/22/2026; the poll or record time when the source has no quote time;
  // 0: unknown, never judged stale). SessionConfig::max_quote_age_sec compares it with the session's clock.
  Timestamp ts = 0;
};

enum class Side { Buy, Sell };

// One leg of a multi-leg order: intent BTO/STO/BTC/STC, ratio contracts per combo
struct OrderLegSpec {
  OccSymbol contract;
  std::string intent;
  int ratio = 1;
};

// A virtual order handed to the trading layer. type: market, limit, stop, stop_limit ("" = limit when limit > 0,
// else market); intent: BTO, STO, BTC or STC (single leg) or COMBO (legs; limit = the net price per combo, debit
// > 0, credit < 0); tif: DAY or GTC; decision: the inputs behind the order, recorded with it in the journal.
struct OrderSubmit {
  std::uint64_t order_id = 0;
  OccSymbol contract;
  Side side = Side::Buy;
  std::int64_t quantity = 0;   // contracts (combos: number of combos)
  Price limit = 0;
  std::string intent;
  std::string tif = "DAY";
  std::string tag;
  std::vector<std::pair<std::string, std::string>> decision;
  std::string type;
  Price stop = 0;
  std::vector<OrderLegSpec> legs;
  // A stock order (12/06/2026): the ticker; contract and legs are unused. Intents as for options: BTO buys shares,
  // STC sells them, STO sells short, BTC buys to cover. Market or limit, DAY or GTC.
  std::string stock;
};

struct Timer {
  std::uint64_t timer_id = 0;
  std::string name;
};

// A trade or quote of the underlying (stock, ETF or index level)
struct UnderlyingQuote {
  std::string symbol;
  Price price = 0;
  Price bid = 0, ask = 0;   // the stock's quote when the source has one (0: last price only)
  Timestamp ts = 0;         // when this price was made (0: unknown), as QuoteUpdate::ts
  // Where this record stands in a live poll (12/22/2026). None: a source without polls (a replay, a CSV), traders act
  // on every price. More: the poll's other records (its option quotes) are still to come, traders wait. Complete: the
  // poll's last record, every quote of it is in: traders decide now.
  enum class Poll : char { None = 0, More, Complete };
  Poll poll = Poll::None;
};

// The order of the variant's types is EventType's order
enum class EventType { Quote, Order, Timer, Underlying };

struct Event {
  Timestamp ts = 0;
  std::uint64_t seq = 0;   // set by EventQueue::push
  std::variant<QuoteUpdate, OrderSubmit, Timer, UnderlyingQuote> payload;

  EventType type() const { return static_cast<EventType>(payload.index()); }
};

class EventQueue {
public:
  // Queue an event; returns its sequence number
  std::uint64_t push(Timestamp ts, QuoteUpdate q) { return push_event(ts, std::move(q)); }
  std::uint64_t push(Timestamp ts, OrderSubmit o) { return push_event(ts, std::move(o)); }
  std::uint64_t push(Timestamp ts, Timer t) { return push_event(ts, std::move(t)); }
  std::uint64_t push(Timestamp ts, UnderlyingQuote u) { return push_event(ts, std::move(u)); }

  bool empty() const { return heap_.empty(); }
  std::size_t size() const { return heap_.size(); }
  const Event &top() const { return heap_.top(); }   // requires !empty()
  Event pop();                                        // requires !empty()
  // Events pushed from now on for a time before floor are queued at floor (run_events sets it to the clock's now)
  void set_floor(Timestamp floor) { floor_ = floor; }
  Timestamp floor() const { return floor_; }

private:
  struct Later {
    bool operator()(const Event &a, const Event &b) const {
      return a.ts != b.ts ? a.ts > b.ts : a.seq > b.seq;
    }
  };
  template <class P> std::uint64_t push_event(Timestamp ts, P &&p) {
    Event e;
    e.ts = ts < floor_ ? floor_ : ts;
    e.seq = next_seq_++;
    e.payload = std::forward<P>(p);
    heap_.push(std::move(e));
    return next_seq_ - 1;
  }
  std::priority_queue<Event, std::vector<Event>, Later> heap_;
  std::uint64_t next_seq_ = 1;
  Timestamp floor_ = INT64_MIN;
};

// handler(event, now, queue): now is the clock time the event runs at
using EventHandler = std::function<void(const Event &, Timestamp, EventQueue &)>;

// Run events until the queue is empty or max_events have run (0 = no limit). Returns the number run.
std::size_t run_events(EventQueue &queue, SimClock &clock, const EventHandler &handler, std::size_t max_events = 0);

}  // namespace ooa

#endif  // OOA_CORE_EVENT_QUEUE_H
