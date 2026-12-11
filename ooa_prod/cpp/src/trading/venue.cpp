// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/10/2026
// Date Last Modified: 12/10/2026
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
// venue.cpp: the venue factory registry (venue.h).
// ----------------------------------------------------------- //
#include "venue.h"

#include <mutex>

namespace ooa {

namespace {
std::mutex &mu() { static std::mutex m; return m; }
VenueFactory &factory() { static VenueFactory f; return f; }
}  // namespace

void register_venue_factory(VenueFactory f) {
  std::lock_guard<std::mutex> g(mu());
  factory() = std::move(f);
}

bool have_venue_factory() {
  std::lock_guard<std::mutex> g(mu());
  return static_cast<bool>(factory());
}

std::unique_ptr<Venue> make_venue(const std::string &core, const std::string &folder, const nlohmann::json &cfg,
                                  std::string &why) {
  VenueFactory f;
  {
    std::lock_guard<std::mutex> g(mu());
    f = factory();
  }
  if(!f) {
    why = "this build sends no orders outside the fill simulator (a core with a \"broker\" setting is not started)";
    return nullptr;
  }
  return f(core, folder, cfg, why);
}

}  // namespace ooa
