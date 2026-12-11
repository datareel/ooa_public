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
// EventQueue and the event loop (see event_queue.h).
// ----------------------------------------------------------- //
#include "event_queue.h"

namespace ooa {

Event EventQueue::pop() {
  Event e = heap_.top();
  heap_.pop();
  return e;
}

std::size_t run_events(EventQueue &queue, SimClock &clock, const EventHandler &handler, std::size_t max_events) {
  std::size_t n = 0;
  while(!queue.empty() && (max_events == 0 || n < max_events)) {
    Event e = queue.pop();
    Timestamp now = clock.advance_to(e.ts);
    queue.set_floor(now);   // anything the handler schedules in the past runs at now, after what is queued
    handler(e, now, queue);
    n++;
  }
  return n;
}

}  // namespace ooa
