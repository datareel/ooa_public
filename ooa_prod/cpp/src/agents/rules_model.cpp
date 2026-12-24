// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/09/2026
// Date Last Modified: 12/09/2026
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
// Fixed rules models (see rules_model.h): the public stub. OCA Core's own fixed rules are internal and not part of
// this source distribution. The "rules" backend still works: every style answers a plan with no entries and no
// exits, and says why. Write your own rules here (same context in, same options_plan/1 out).
// ----------------------------------------------------------- //
#include "rules_model.h"

namespace ooa {

using J = nlohmann::json;

J rules_params(const std::string &style, const J &params) {
  (void)style;
  return params.is_object() ? params : J::object();
}

std::string rules_params_error(const std::string &style, const J &filled) {
  (void)style;
  (void)filled;
  return "";
}

J rules_plan(const J &context, const std::string &style, const J &params) {
  (void)context;
  (void)params;
  return {{"schema", "options_plan/1"}, {"entries", J::array()}, {"exits", J::array()},
          {"reason", "rules style " + style + ": the fixed rules are not in the public source; no trades"}};
}

}  // namespace ooa
