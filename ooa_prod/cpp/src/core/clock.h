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
// SimClock: the one clock every ooa component reads, so the same code runs a replay and a live (virtual) session.
//
//   Replay  time stands still between events; advance_to(t) jumps straight to the next event's time. Never goes
//           backward: an event at or before now() runs at now().
//   Live    now() is the wall clock (UTC); advance_to(t) sleeps until t when t is in the future.
//
// The wall clock and the sleep are injectable, so live mode can be tested without waiting.
// ----------------------------------------------------------- //
#ifndef OOA_CORE_CLOCK_H
#define OOA_CORE_CLOCK_H

#include <functional>

#include "types.h"

namespace ooa {

class SimClock {
public:
  enum class Mode { Replay, Live };
  using WallFn = std::function<Timestamp()>;
  using SleepFn = std::function<void(Timestamp ns)>;   // sleep about this many nanoseconds

  static SimClock replay(Timestamp start);
  static SimClock live(WallFn wall = system_wall, SleepFn sleep = system_sleep);

  Mode mode() const { return mode_; }
  Timestamp now() const;
  // Bring the clock to t (see the header comment) and return the time the event runs at.
  Timestamp advance_to(Timestamp t);

  static Timestamp system_wall();
  static void system_sleep(Timestamp ns);

private:
  SimClock(Mode m, Timestamp start, WallFn w, SleepFn s)
    : mode_(m), now_(start), wall_(std::move(w)), sleep_(std::move(s)) {}
  Mode mode_;
  Timestamp now_;   // replay time
  WallFn wall_;
  SleepFn sleep_;
};

}  // namespace ooa

#endif  // OOA_CORE_CLOCK_H
