// ----------------------------------------------------------- //
// C++ Header File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/03/2026
// Date Last Modified: 12/03/2026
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
// The website export of the production core (https://ocacore.com/options/), as OSA and OCA publish their
// traders: one JSON file the site's PHP pages read, written by `ooa cores site` and uploaded by
// automate/ooa_site_publish.sh.
//
//   ooa_site.json   generated time, the host state, the production core (what it trades, its limits, its
//                   scoreboard), the account at its last snapshot with the open positions, equity by day,
//                   every fill and lifecycle event (newest first), the latest model runs, and "validation": every
//                   closed round trip (entry, what closed it, net P&L after fees, why) and the AI cost by day, for the
//                   validation and confidence pages
//
// Only the production core is exported; candidates stay private. No local paths (context files), keys, model
// identifiers or prompts are written: the file is public.
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_SITE_EXPORT_H
#define OOA_AGENTS_SITE_EXPORT_H

#include <string>

#include "nlohmann/json.hpp"

namespace ooa {

struct SiteExportOptions {
  int max_trades = 500;     // newest fills and lifecycle events kept
  int max_runs = 40;        // newest model runs kept
  int max_days = 400;       // newest end-of-day rows kept
  int max_round_trips = 2000;   // newest closed round trips kept (validation and confidence)
};

// The export of the production core of a cores root; out["production"] is null when there is none
nlohmann::json site_export(const std::string &root, const SiteExportOptions &opt = {});
// The one public AI trader (personal 12/08/2026): a non-production AI core marked core.json "public_ai": true, in the
// same shape (its core under "production", "core_role": "ai"), always named "AI Trader"; "production" is null when
// no core is marked or the production core is itself AI
// The name of that core ("" when none)
std::string public_ai_core(const std::string &root);
nlohmann::json site_export_ai(const std::string &root, const SiteExportOptions &opt = {});
// Write them to out_dir/ooa_site.json and out_dir/ooa_site_ai.json (temporary file + rename, so the uploader never sends half a file)
bool write_site_export(const std::string &root, const std::string &out_dir, const SiteExportOptions &opt = {},
                       std::string *error = nullptr);

// The private admin export (the site's admin page and User Login, never the public pages): every core with its
// role, settings, model, scoreboard, risk policy and its history, playbook, latest lessons and closed trades, kill
// switch; the host; the process manager's status and the tails of its log and today's host log. Uploaded outside
// the web root ($OOA_DATA/proc/admin on the server) and only read by the logged-in pages.
nlohmann::json admin_export(const std::string &root, const std::string &data_dir);
bool write_admin_export(const std::string &root, const std::string &data_dir, const std::string &out_dir,
                        std::string *error = nullptr);

}  // namespace ooa

#endif  // OOA_AGENTS_SITE_EXPORT_H
