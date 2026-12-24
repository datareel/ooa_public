// ----------------------------------------------------------- //
// C++ Source Code File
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
// The cores host's settings file (see host_settings.h).
// ----------------------------------------------------------- //
#include "host_settings.h"

#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core_manifest.h"
#include "orders.h"

namespace ooa {

using J = nlohmann::json;

namespace {

std::string text(double v) {
  char b[48];
  std::snprintf(b, sizeof(b), "%.10g", v);
  return b;
}

// A number setting in range (whole ones too): "" or what is wrong
template <class T>
std::string number(const J &v, const std::string &k, double lo, double hi, bool whole, T &out) {
  if(!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>() < lo || v.get<double>() > hi ||
     (whole && v.get<double>() != std::floor(v.get<double>())))
    return k + " must be a " + (whole ? "whole " : "") + "number from " + text(lo) + " to " + text(hi) + ", not " + v.dump();
  out = static_cast<T>(v.get<double>());
  return "";
}

std::string file(const J &v, const std::string &k, std::string &out) {
  if(!v.is_string()) return k + " must be a file, not " + v.dump();
  const std::string f = v.get<std::string>();
  if(!f.empty() && !std::ifstream(f).good()) return k + ": cannot read " + f;
  out = f;
  return "";
}

}  // namespace

J host_settings_json(const HostSettings &s) {
  return {{"feed", s.feed}, {"poll_seconds", s.poll_seconds}, {"strike_pct", s.strike_pct}, {"max_quote_age_sec", s.max_quote_age_sec},
          {"fees", s.fees}, {"prompt", s.prompt}, {"rescan_sec", s.rescan_sec}, {"snapshot_sec", s.snapshot_sec},
          {"request_poll_seconds", s.request_poll_seconds}, {"request_strike_pct", s.request_strike_pct}, {"request_ttl_min", s.request_ttl_min},
          {"db_keep_days", s.db_keep_days}, {"db_min_free_gb", s.db_min_free_gb}};
}

std::string read_host_settings(const J &j, const HostSettings &start, HostSettings &out) {
  if(!j.is_object()) return "host_settings.json is not a JSON object";
  HostSettings s = start;
  for(auto it = j.begin(); it != j.end(); ++it) {
    const std::string &k = it.key();
    const J &v = *it;
    std::string bad;
    if(k == "feed") {
      if(!v.is_string() || (v != "opra" && v != "indicative")) bad = "feed must be opra or indicative, not " + v.dump();
      else s.feed = v;
    } else if(k == "poll_seconds") bad = number(v, k, 5, 300, true, s.poll_seconds);
    else if(k == "strike_pct") bad = number(v, k, 0, 100, false, s.strike_pct);
    else if(k == "max_quote_age_sec") bad = number(v, k, 0, 900, true, s.max_quote_age_sec);
    else if(k == "fees") {
      bad = file(v, k, s.fees);
      FeeSchedule f;
      if(bad.empty() && !s.fees.empty()) f.load(s.fees, &bad);
    } else if(k == "prompt") bad = file(v, k, s.prompt);
    else if(k == "rescan_sec") bad = number(v, k, 1, 300, true, s.rescan_sec);
    else if(k == "snapshot_sec") bad = number(v, k, 0, 86400, true, s.snapshot_sec);
    else if(k == "request_poll_seconds") bad = number(v, k, 5, 86400, true, s.request_poll_seconds);
    else if(k == "request_strike_pct") bad = number(v, k, 0, 100, false, s.request_strike_pct);
    else if(k == "request_ttl_min") bad = number(v, k, 1, 1440, true, s.request_ttl_min);
    else if(k == "db_keep_days") bad = number(v, k, 1, 3650, true, s.db_keep_days);
    else if(k == "db_min_free_gb") bad = number(v, k, 0, 1e6, false, s.db_min_free_gb);
    else if(k != "comment") bad = k + " is not a setting of the host";
    if(!bad.empty()) return bad;
  }
  if(s.strike_pct > 0 && s.strike_pct < 3) return "strike_pct must be 0 (every strike) or at least 3";
  // A quote is up to a poll old when the next poll comes: a limit under two polls would call every quote stale
  if(s.max_quote_age_sec > 0 && s.max_quote_age_sec < 2 * s.poll_seconds)
    return "max_quote_age_sec " + std::to_string(s.max_quote_age_sec) + " must be at least 2 polls (poll_seconds " + std::to_string(s.poll_seconds) + "), or 0 for off";
  out = s;
  return "";
}

std::string host_settings_refusal(const HostSettings &now, const HostSettings &next, const J &j) {
  const bool looser = now.max_quote_age_sec > 0 && (next.max_quote_age_sec == 0 || next.max_quote_age_sec > now.max_quote_age_sec);
  if(looser && !j.contains("max_quote_age_sec"))
    return "max_quote_age_sec would go from " + std::to_string(now.max_quote_age_sec) + " to " + std::to_string(next.max_quote_age_sec) +
           " (older quotes trade) because the file no longer sets it: write the value";
  return "";
}

std::string host_settings_path(const std::string &root) { return (std::filesystem::path(root) / "host_settings.json").string(); }

bool host_settings_set(const std::string &root, const std::vector<std::pair<std::string, std::string>> &settings, bool allow_looser, J *done,
                       std::string *error) {
  auto no = [&](const std::string &why) {
    if(error) *error = why;
    return false;
  };
  const std::string path = host_settings_path(root);
  J before = J::object();
  std::ifstream in(path);
  if(in) before = J::parse(in, nullptr, false);
  if(!before.is_object()) return no(path + " is not a JSON object");
  J j = before;
  for(const auto &kv : settings) {
    if(kv.first.find('.') != std::string::npos) return no(kv.first + " is not a setting of the host");
    if(!set_setting(j, kv.first, kv.second, error)) return false;
  }
  HostSettings a, b;
  std::string bad = read_host_settings(j, HostSettings(), b);
  if(!bad.empty()) return no(bad);
  if(!read_host_settings(before, HostSettings(), a).empty()) a = HostSettings();
  const bool looser = a.max_quote_age_sec > 0 && (b.max_quote_age_sec == 0 || b.max_quote_age_sec > a.max_quote_age_sec);
  if(looser && !allow_looser)
    return no("this lets older quotes trade: max_quote_age_sec " + std::to_string(a.max_quote_age_sec) + " -> " + std::to_string(b.max_quote_age_sec) +
              " (0: off); add --allow-looser to do it");
  if(done) *done = manifest_diff(before, j);
  const std::string tmp = path + ".tmp." + std::to_string(::getpid());
  {
    std::ofstream o(tmp, std::ios::trunc);
    if(!(o << j.dump(2) << "\n")) return no("cannot write " + tmp);
  }
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  return ec ? no("cannot write " + path + ": " + ec.message()) : true;
}

}  // namespace ooa
