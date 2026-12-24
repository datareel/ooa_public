// ----------------------------------------------------------- //
// C++ Header File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/08/2026
// Date Last Modified: 12/08/2026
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
// Fixed rules models: the "rules" backend (model {"backend": "rules", "style": "personal", "params": {...}}). It reads
// the same context as an AI and writes the same plan JSON, with no AI and no cost. The rules never change by
// themselves: a person changes them in core.json (docs/personal_core.md).
//
// Style "personal" (12/08/2026): OSA's personal core for options. Its rules are in rules_model.cpp and docs/personal_core.md,
// its test in tests/test_rules_core.cpp. The rules are internal to ocacore (personal 12/09): the public ooa_prod copy
// carries stubs of those three files (ooa_public automate/public_copy/).
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_RULES_MODEL_H
#define OOA_AGENTS_RULES_MODEL_H

#include <string>

#include "nlohmann/json.hpp"

namespace ooa {

// The rules' settings with every default filled in (what docs/personal_core.md lists)
nlohmann::json rules_params(const std::string &style, const nlohmann::json &params);

// "" when the filled in settings can work together, else why not (core_manifest.h checks a core.json with it)
std::string rules_params_error(const std::string &style, const nlohmann::json &filled);

// The plan of a fixed rules style for a context ("options_plan/1"; its "reason" says why each name was or was not
// traded)
nlohmann::json rules_plan(const nlohmann::json &context, const std::string &style, const nlohmann::json &params);

}  // namespace ooa

#endif  // OOA_AGENTS_RULES_MODEL_H
