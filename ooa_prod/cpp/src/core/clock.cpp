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
// SimClock (see clock.h).
// ----------------------------------------------------------- //
#include "clock.h"

#include <chrono>
#include <thread>

namespace ooa {

SimClock SimClock::replay(Timestamp start) { return SimClock(Mode::Replay, start, nullptr, nullptr); }

SimClock SimClock::live(WallFn wall, SleepFn sleep) {
  Timestamp start = wall();
  return SimClock(Mode::Live, start, std::move(wall), std::move(sleep));
}

Timestamp SimClock::now() const { return mode_ == Mode::Replay ? now_ : wall_(); }

Timestamp SimClock::advance_to(Timestamp t) {
  if(mode_ == Mode::Replay) {
    if(t > now_) now_ = t;
    return now_;
  }
  // Live: sleep until t (the sleep may wake early, so loop on the wall clock)
  for(Timestamp w = wall_(); w < t; w = wall_()) sleep_(t - w);
  return wall_();
}

Timestamp SimClock::system_wall() {
  using namespace std::chrono;
  return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}

void SimClock::system_sleep(Timestamp ns) { std::this_thread::sleep_for(std::chrono::nanoseconds(ns)); }

}  // namespace ooa
