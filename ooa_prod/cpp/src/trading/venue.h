// ----------------------------------------------------------- //
// C++ Header File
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
// venue.h: where a core's orders go when they don't go to the fill simulator. A build may register one venue
// factory (an OrderRouter maker, session.h); a core whose core.json has a "broker" object gets its router from it.
// A build that registers none refuses such a core, so every core of it stays virtual.
// ----------------------------------------------------------- //
#ifndef OOA_TRADING_VENUE_H
#define OOA_TRADING_VENUE_H

#include <functional>
#include <memory>
#include <string>

#include "nlohmann/json.hpp"
#include "session.h"

namespace ooa {

// A venue for one core: its router, plus the check made before the core starts trading through it
class Venue : public OrderRouter {
public:
  // Before the core's trader runs (its session restored from its journal): adopt the working orders, compare the
  // books with the venue's account. "" = go; else why the core must not start.
  virtual std::string start(Session &s) = 0;
};

// core: its name; folder: its records folder (a venue keeps its order id map there); cfg: core.json "broker"
using VenueFactory = std::function<std::unique_ptr<Venue>(const std::string &core, const std::string &folder,
                                                         const nlohmann::json &cfg, std::string &why)>;

void register_venue_factory(VenueFactory f);
bool have_venue_factory();
// The venue a core's "broker" object names; nullptr with why when none can be made
std::unique_ptr<Venue> make_venue(const std::string &core, const std::string &folder, const nlohmann::json &cfg,
                                  std::string &why);

}  // namespace ooa

#endif  // OOA_TRADING_VENUE_H
