// ----------------------------------------------------------- //
// C++ Header File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/23/2026
// Date Last Modified: 12/23/2026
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
// A core's core.json, checked before it is used (12/23/2026). A running host applies an edit only when the whole file is
// right: before, a wrong type ended the host, a file that did not parse stopped its core, and a mistyped value or a
// missing risk limit silently became the default.
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_CORE_MANIFEST_H
#define OOA_AGENTS_CORE_MANIFEST_H

#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace ooa {

// "" when the manifest can be used, else what is wrong with it: every known setting has the right type and range,
// underlyings are tickers, times are HH:MM, and "limits", "model" and a rules core's "params" hold no unknown name (a
// mistyped limit would silently be the default). Never throws.
std::string check_core_manifest(const nlohmann::json &manifest);

// The top level settings nobody reads (a typing mistake?), for a warning
std::vector<std::string> unknown_core_settings(const nlohmann::json &manifest);

// What an edit does to the risk limits ("limits" and max_cost_usd_per_day), a missing one counted at its default:
// loosened: each limit that gets looser, "name: before -> after"; silent: those of them the new manifest does not
// state (a missing name): such an edit is refused, a limit is loosened only by writing the new value.
struct LimitChanges {
  std::vector<std::string> loosened, silent;
};
LimitChanges limit_changes(const nlohmann::json &before, const nlohmann::json &after);

// The settings that differ, nested names dotted: [{"key": "limits.max_open_contracts", "before": 40, "after": 20}]
// (null: not there)
nlohmann::json manifest_diff(const nlohmann::json &before, const nlohmann::json &after);

// Set one setting by its dotted name in place ("limits.max_open_contracts"); value: JSON, else a string; "null"
// deletes it. false + error for a bad name.
bool set_setting(nlohmann::json &manifest, const std::string &key, const std::string &value, std::string *error = nullptr);

}  // namespace ooa

#endif  // OOA_AGENTS_CORE_MANIFEST_H
