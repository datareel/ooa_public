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
// The cores host's own settings, changed while it runs (12/23/2026): <root>/host_settings.json is read again at every
// rescan. The host's command line gives the starting values; a setting in the file replaces it, a setting taken out
// goes back to it. The file is checked whole: a wrong one is refused with the reason and the host runs on as it was.
//
//   {"poll_seconds": 15, "strike_pct": 15, "feed": "opra", "max_quote_age_sec": 60, "fees": "/path/fees.cfg",
//    "prompt": "/path/options_plan.md", "rescan_sec": 5, "snapshot_sec": 300, "request_poll_seconds": 240,
//    "request_strike_pct": 0, "request_ttl_min": 45, "db_keep_days": 90, "db_min_free_gb": 50}
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_HOST_SETTINGS_H
#define OOA_AGENTS_HOST_SETTINGS_H

#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace ooa {

struct HostSettings {
  std::string feed = "opra";
  int poll_seconds = 15;
  double strike_pct = 15;         // 0: every strike
  int max_quote_age_sec = 60;     // 0: off
  std::string fees, prompt;       // files ("": the built-in ones)
  int rescan_sec = 5, snapshot_sec = 300;
  int request_poll_seconds = 240;
  double request_strike_pct = 0;
  int request_ttl_min = 45;
  int db_keep_days = 90;
  double db_min_free_gb = 50;
};

nlohmann::json host_settings_json(const HostSettings &s);

// `start` with the file's settings over it. "" or what is wrong (then out is not changed). Unknown names are wrong.
std::string read_host_settings(const nlohmann::json &file, const HostSettings &start, HostSettings &out);

// The stale quote guard may be loosened only by writing the value: "" or why the change is refused
std::string host_settings_refusal(const HostSettings &now, const HostSettings &next, const nlohmann::json &file);

// <root>/host_settings.json: set settings by name ("null" takes one out); the whole file is checked first.
// allow_looser: a person said yes to an older quote limit
bool host_settings_set(const std::string &root, const std::vector<std::pair<std::string, std::string>> &settings, bool allow_looser,
                       nlohmann::json *done = nullptr, std::string *error = nullptr);
std::string host_settings_path(const std::string &root);

}  // namespace ooa

#endif  // OOA_AGENTS_HOST_SETTINGS_H
