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
// Open interest JSON importer (see oi_import.h).
// ----------------------------------------------------------- //
#include "oi_import.h"

#include <algorithm>

#include <cstdlib>

#include <filesystem>

#include <fstream>
#include <sstream>

#include "nlohmann/json.hpp"
#include "occ.h"

namespace ooa {

namespace {
void take(const nlohmann::json &j, std::map<std::string, std::int64_t> &out) {
  if(j.is_array()) {
    for(const auto &e : j) take(e, out);
    return;
  }
  if(!j.is_object()) return;
  bool chain = false;
  for(const char *side : {"calls", "puts"}) {
    if(!j.contains(side) || !j[side].is_array()) continue;
    chain = true;
    for(const auto &c : j[side]) {
      if(!c.is_object() || !c.contains("contractSymbol") || !c["contractSymbol"].is_string()) continue;
      auto occ = parse_occ(c["contractSymbol"].get<std::string>());
      if(occ && c.contains("openInterest") && c["openInterest"].is_number())
        out[occ->to_compact()] = static_cast<std::int64_t>(c["openInterest"].get<double>());
    }
  }
  if(chain) return;
  for(auto it = j.begin(); it != j.end(); ++it) {
    auto occ = parse_occ(it.key());
    if(occ && it.value().is_number()) out[occ->to_compact()] = static_cast<std::int64_t>(it.value().get<double>());
  }
}
}  // namespace

bool parse_open_interest(const std::string &json, std::map<std::string, std::int64_t> &out, std::string *error) {
  auto j = nlohmann::json::parse(json, nullptr, false);
  if(j.is_discarded()) {
    if(error) *error = "open interest: not JSON";
    return false;
  }
  take(j, out);
  return true;
}

bool load_open_interest(const std::string &path, std::map<std::string, std::int64_t> &out, std::string *error) {
  std::ifstream in(path);
  if(!in) {
    if(error) *error = "cannot open " + path;
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  return parse_open_interest(ss.str(), out, error);
}

}  // namespace ooa

namespace ooa {

int load_osa_chain_open_interest(const std::string &osa_data, const std::vector<std::string> &underlyings,
                                 std::map<std::string, std::int64_t> &out) {
  namespace fsx = std::filesystem;
  int found = 0;
  for(const std::string &u : underlyings) {
    fsx::path dir = fsx::path(osa_data) / "all_stocks" / u;
    std::string newest;
    std::error_code ec;
    for(const auto &e : fsx::directory_iterator(dir, ec)) {
      std::string n = e.path().filename().string();
      if(n.rfind(u + "_options_", 0) == 0 && n.size() > 4 && n.substr(n.size() - 4) == ".csv" && n > newest) newest = n;
    }
    if(newest.empty()) continue;
    std::ifstream in((dir / newest).string());
    std::string line;
    if(!std::getline(in, line)) continue;
    std::vector<std::string> head;
    {
      std::stringstream hs(line);
      std::string f;
      while(std::getline(hs, f, ',')) head.push_back(f);
    }
    int sym_col = -1, oi_col = -1;
    for(std::size_t i = 0; i < head.size(); i++) {
      if(head[i] == "contractSymbol") sym_col = static_cast<int>(i);
      if(head[i] == "openInterest") oi_col = static_cast<int>(i);
    }
    if(sym_col < 0 || oi_col < 0) continue;
    found++;
    while(std::getline(in, line)) {
      std::vector<std::string> f;
      std::stringstream ls(line);
      std::string x;
      while(std::getline(ls, x, ',')) f.push_back(x);   // the chain columns have no quoted commas
      if(static_cast<int>(f.size()) <= std::max(sym_col, oi_col)) continue;
      auto occ = parse_occ(f[sym_col]);
      if(!occ) continue;
      out[occ->to_compact()] = static_cast<std::int64_t>(std::atof(f[oi_col].c_str()));
    }
  }
  return found;
}

}  // namespace ooa
