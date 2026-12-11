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
// Event queue ordering and replay determinism; the simulated clock in replay and live modes.
// ----------------------------------------------------------- //
#include <algorithm>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "clock.h"
#include "event_queue.h"
#include "occ.h"
#include "test_main.h"

using namespace ooa;

namespace {

const OccSymbol kAapl = *parse_occ("AAPL  250117C00190000");

std::string describe(const Event &e, Timestamp now) {
  std::ostringstream os;
  os << now << " " << e.ts << " #" << e.seq << " ";
  switch(e.type()) {
  case EventType::Quote: {
    const auto &q = std::get<QuoteUpdate>(e.payload);
    os << "quote " << q.contract.to_compact() << " " << q.bid << "x" << q.ask;
    break;
  }
  case EventType::Order: os << "order " << std::get<OrderSubmit>(e.payload).order_id; break;
  case EventType::Timer: os << "timer " << std::get<Timer>(e.payload).name; break;
  case EventType::Underlying: os << "underlying " << std::get<UnderlyingQuote>(e.payload).symbol; break;
  }
  return os.str();
}

// A session: 200 events at 20 distinct times pushed in a shuffled order (fixed seed); the handler reacts to some
// of them by scheduling more (an order right away, a timer later, one "late" event in the past).
std::vector<std::string> replay_session(unsigned seed) {
  EventQueue q;
  std::vector<int> times;
  for(int i = 0; i < 200; i++) times.push_back(i % 20);
  std::mt19937 rng(seed);
  std::shuffle(times.begin(), times.end(), rng);
  for(std::size_t i = 0; i < times.size(); i++) {
    Timestamp ts = 1000 + times[i] * kNsPerSecond;
    if(i % 3 == 0) q.push(ts, Timer{i, "t" + std::to_string(i)});
    else q.push(ts, QuoteUpdate{kAapl, Price(100 + i), Price(110 + i), 1, 1, 0, -1, -1});
  }
  SimClock clock = SimClock::replay(0);
  std::vector<std::string> trace;
  std::uint64_t next_order = 1;
  run_events(q, clock, [&](const Event &e, Timestamp now, EventQueue &qq) {
    trace.push_back(describe(e, now));
    if(e.type() == EventType::Quote && std::get<QuoteUpdate>(e.payload).bid % 7 == 0)
      qq.push(now, OrderSubmit{next_order++, kAapl, Side::Buy, 1, 0, "BTO", "DAY", "", {}, "", 0, {}, ""});
    if(e.type() == EventType::Timer && e.seq % 5 == 0) qq.push(now + kNsPerSecond / 2, Timer{9000 + e.seq, "later"});
    if(e.type() == EventType::Timer && e.seq == 7) qq.push(now - 5 * kNsPerSecond, Timer{1, "past"});
  });
  return trace;
}

}  // namespace

TEST(pops_in_time_order) {
  EventQueue q;
  q.push(30, Timer{1, "c"});
  q.push(10, Timer{2, "a"});
  q.push(20, Timer{3, "b"});
  CHECK_EQ(q.size(), std::size_t(3));
  CHECK_EQ(q.pop().ts, Timestamp(10));
  CHECK_EQ(q.pop().ts, Timestamp(20));
  CHECK_EQ(q.pop().ts, Timestamp(30));
  CHECK(q.empty());
}

TEST(equal_timestamps_keep_push_order) {
  EventQueue q;
  // Mixed types at one time, and a later event pushed in between
  q.push(5, QuoteUpdate{kAapl, 1, 2, 1, 1, 0, -1, -1});
  q.push(9, Timer{99, "later"});
  q.push(5, OrderSubmit{1, kAapl, Side::Buy, 1, 0, "BTO", "DAY", "", {}, "", 0, {}, ""});
  q.push(5, Timer{3, "x"});
  q.push(5, QuoteUpdate{kAapl, 3, 4, 1, 1, 0, -1, -1});
  std::vector<std::uint64_t> seqs;
  std::vector<EventType> types;
  while(!q.empty()) {
    Event e = q.pop();
    seqs.push_back(e.seq);
    types.push_back(e.type());
  }
  CHECK((seqs == std::vector<std::uint64_t>{1, 3, 4, 5, 2}));
  CHECK((types == std::vector<EventType>{EventType::Quote, EventType::Order, EventType::Timer, EventType::Quote,
                                         EventType::Timer}));
}

TEST(many_equal_timestamps_are_stable) {
  EventQueue q;
  for(std::uint64_t i = 0; i < 1000; i++) q.push(Timestamp(i % 4), Timer{i, ""});
  Timestamp last_ts = -1;
  std::uint64_t last_seq = 0;
  while(!q.empty()) {
    Event e = q.pop();
    CHECK(e.ts >= last_ts);
    if(e.ts == last_ts) CHECK(e.seq > last_seq);
    // within a time, the timer ids come out in the order pushed
    last_ts = e.ts;
    last_seq = e.seq;
  }
}

TEST(replay_is_deterministic) {
  auto a = replay_session(42);
  auto b = replay_session(42);
  CHECK(!a.empty());
  CHECK(a == b);
  CHECK(a.size() > 200);   // the handler's own events ran too
}

TEST(replay_clock_jumps_and_never_goes_back) {
  SimClock c = SimClock::replay(100);
  CHECK(c.mode() == SimClock::Mode::Replay);
  CHECK_EQ(c.now(), Timestamp(100));
  CHECK_EQ(c.advance_to(5 * kNsPerSecond), 5 * kNsPerSecond);   // jumps, no waiting
  CHECK_EQ(c.now(), 5 * kNsPerSecond);
  CHECK_EQ(c.advance_to(10), 5 * kNsPerSecond);                 // the past runs at now
}

TEST(past_events_run_at_now_after_queued_ones) {
  EventQueue q;
  q.push(100, Timer{1, "first"});
  q.push(100, Timer{2, "second"});
  SimClock clock = SimClock::replay(0);
  std::vector<std::string> order;
  run_events(q, clock, [&](const Event &e, Timestamp now, EventQueue &qq) {
    const auto &t = std::get<Timer>(e.payload);
    order.push_back(t.name + "@" + std::to_string(now));
    if(t.name == "first") qq.push(50, Timer{3, "late"});   // in the past: queued at 100, after "second"
  });
  CHECK((order == std::vector<std::string>{"first@100", "second@100", "late@100"}));
}

TEST(run_events_max) {
  EventQueue q;
  for(int i = 0; i < 10; i++) q.push(i, Timer{std::uint64_t(i), ""});
  SimClock clock = SimClock::replay(0);
  int n = 0;
  CHECK_EQ(run_events(q, clock, [&](const Event &, Timestamp, EventQueue &) { n++; }, 4), std::size_t(4));
  CHECK_EQ(n, 4);
  CHECK_EQ(q.size(), std::size_t(6));
}

TEST(live_clock_follows_wall_and_sleeps) {
  Timestamp wall = 1000;
  Timestamp slept = 0;
  SimClock c = SimClock::live([&] { return wall; },
                              [&](Timestamp ns) {
                                slept += ns;
                                wall += ns / 2 + 1;   // wakes early: the clock must sleep again
                              });
  CHECK(c.mode() == SimClock::Mode::Live);
  CHECK_EQ(c.now(), Timestamp(1000));
  wall = 1500;
  CHECK_EQ(c.now(), Timestamp(1500));   // follows the wall clock
  Timestamp t = c.advance_to(2000);
  CHECK(t >= 2000);
  CHECK(slept > 0);
  Timestamp before = slept;
  c.advance_to(10);                     // in the past: no sleep
  CHECK_EQ(slept, before);
}

int main() { return ooa_test::run_all(); }
