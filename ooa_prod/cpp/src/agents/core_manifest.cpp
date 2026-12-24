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
// Checks of a core's core.json (see core_manifest.h).
// ----------------------------------------------------------- //
#include "core_manifest.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <exception>
#include <map>
#include <set>

#include "ai_trader.h"
#include "json_writer.h"
#include "rules_model.h"

namespace ooa {

using J = nlohmann::json;

namespace {

// Each limit: its range and which way is looser (+1: a higher number or true, -1: a lower number)
struct LimitRule {
  double lo, hi;
  int looser;
  bool boolean, money;
};
const std::map<std::string, LimitRule> &limit_rules() {
  static const std::map<std::string, LimitRule> r = {
      {"max_contracts_per_order", {1, 1000, +1, false, false}}, {"max_open_contracts", {1, 5000, +1, false, false}},
      {"max_daily_loss", {0.01, 1e9, +1, false, true}},         {"max_margin_pct", {0.01, 100, +1, false, false}},
      {"min_open_interest", {0, 1e9, -1, false, false}},        {"min_volume", {0, 1e9, -1, false, false}},
      {"allow_unknown_liquidity", {0, 1, +1, true, false}},     {"allow_naked_shorts", {0, 1, +1, true, false}},
      {"max_shares_per_order", {0, 1e6, +1, false, false}},     {"max_stock_pct", {0, 100, +1, false, false}},
      {"allow_short_stock", {0, 1, +1, true, false}},           {"max_period_premium", {0, 1e9, +1, false, true}},
      {"premium_period_months", {1, 12, -1, false, false}},     {"max_open_premium", {0, 1e9, +1, false, true}},
      {"long_options_only", {0, 1, -1, true, false}}};
  return r;
}

const std::set<std::string> kTop = {
    "name", "enabled", "removed", "description", "model", "underlyings", "windows", "every_min", "max_cost_usd_per_day", "starting_cash",
    "account_type", "chain_strikes", "chain_expiries", "max_days", "far_chain", "ai_policy", "technicals", "last_entry", "flat_by", "tp_sl_basis",
    "combo_width_cap", "exit_style", "exit_walk_steps", "exit_walk_sec", "credit_stop_max_ratio", "prompt_notes", "limits", "broker",
    "owner", "public_name", "public_ai", "public_description", "comment", "preset"};
const std::set<std::string> kModel = {"backend", "model", "style", "params", "command", "auth", "key_env", "key_file", "claude",
                                      "timeout_sec", "max_tokens", "price_in", "price_out", "comment"};

std::string text(double v) {
  char b[48];
  std::snprintf(b, sizeof(b), "%.10g", v);
  return b;
}

bool money(const J &v, double &out) {
  if(v.is_number()) {
    out = v.get<double>();
    return true;
  }
  Price p = 0;
  if(!v.is_string() || !parse_money(v.get<std::string>(), p)) return false;
  out = static_cast<double>(p) / kPriceScale;
  return true;
}

class Checker {
public:
  std::string bad;
  void number(const J &j, const char *k, double lo, double hi, bool whole, const std::string &in = "") {
    if(!bad.empty() || !j.contains(k)) return;
    const J &v = j[k];
    if(!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>() < lo || v.get<double>() > hi ||
       (whole && v.get<double>() != std::floor(v.get<double>())))
      bad = in + k + " must be a " + (whole ? "whole " : "") + "number from " + text(lo) + " to " + text(hi) + ", not " + v.dump();
  }
  void boolean(const J &j, const char *k, const std::string &in = "") {
    if(bad.empty() && j.contains(k) && !j[k].is_boolean()) bad = in + k + " must be true or false, not " + j[k].dump();
  }
  void string(const J &j, const char *k, const std::string &in = "") {
    if(bad.empty() && j.contains(k) && !j[k].is_string()) bad = in + k + " must be text, not " + j[k].dump();
  }
  void one_of(const J &j, const char *k, const std::set<std::string> &ok, const std::string &in = "") {
    string(j, k, in);
    if(!bad.empty() || !j.contains(k) || ok.count(j[k].get<std::string>())) return;
    std::string names;
    for(const auto &s : ok) names += (names.empty() ? "" : ", ") + s;
    bad = in + k + " must be one of " + names + ", not " + j[k].dump();
  }
  void cash(const J &j, const char *k, double lo, double hi, const std::string &in = "") {
    if(!bad.empty() || !j.contains(k)) return;
    double v = 0;
    if(!money(j[k], v) || !(v >= lo && v <= hi)) bad = in + k + " must be an amount from " + text(lo) + " to " + text(hi) + ", not " + j[k].dump();
  }
  void time(const J &j, const char *k) {
    string(j, k);
    if(bad.empty() && j.contains(k) && !j[k].get<std::string>().empty() && parse_hhmm(j[k].get<std::string>()) < 0)
      bad = std::string(k) + " must be a time HH:MM (or empty), not " + j[k].dump();
  }
};

bool ticker(const J &v) {
  if(!v.is_string()) return false;
  const std::string t = v.get<std::string>();
  if(t.empty() || t.size() > 6 || !std::isupper(static_cast<unsigned char>(t[0]))) return false;
  for(char c : t)
    if(!std::isupper(static_cast<unsigned char>(c)) && !std::isdigit(static_cast<unsigned char>(c)) && c != '.') return false;
  return true;
}

std::string check_model(const J &m) {
  if(!m.is_object()) return "model must be an object";
  for(auto it = m.begin(); it != m.end(); ++it)
    if(!kModel.count(it.key())) return "model." + it.key() + " is not a setting";
  Checker c;
  c.one_of(m, "backend", {"stub", "rules", "claude_code", "command", "api"}, "model.");
  for(const char *k : {"model", "style", "auth", "key_env", "claude"}) c.string(m, k, "model.");
  c.number(m, "timeout_sec", 1, 3600, true, "model.");
  c.number(m, "max_tokens", 1, 1e6, true, "model.");
  c.number(m, "price_in", 0, 1e4, false, "model.");
  c.number(m, "price_out", 0, 1e4, false, "model.");
  if(!c.bad.empty()) return c.bad;
  if(m.contains("command")) {
    if(!m["command"].is_array()) return "model.command must be a list of texts";
    for(const J &a : m["command"])
      if(!a.is_string()) return "model.command must be a list of texts";
  }
  if(m.contains("params") && !m["params"].is_object()) return "model.params must be an object";
  if(m.value("backend", std::string("stub")) != "rules") return "";
  const std::string style = m.value("style", std::string("directional"));
  const J p = rules_params(style, J::object());
  if(!p.is_object() || p.empty()) return "";   // a style this program does not have trades nothing (rules_plan says so)
  if(m.contains("params"))
    for(auto it = m["params"].begin(); it != m["params"].end(); ++it) {
      if(!p.contains(it.key())) return "model.params." + it.key() + " is not a setting of the " + style + " rules";
      const J &d = p[it.key()];
      if(!(it->type() == d.type() || (it->is_number() && d.is_number())))
        return "model.params." + it.key() + " must be like " + d.dump() + ", not " + it->dump();
      if(d.is_array())
        for(const J &x : *it)
          if(!d.empty() && !(x.type() == d[0].type() || (x.is_number() && d[0].is_number())))
            return "model.params." + it.key() + " must be like " + d.dump() + ", not " + it->dump();
    }
  return rules_params_error(style, rules_params(style, m.contains("params") ? m["params"] : J::object()));
}

std::string check(const J &j) {
  if(!j.is_object()) return "core.json is not a JSON object";
  Checker c;
  for(const char *k : {"enabled", "removed", "ai_policy", "technicals", "combo_width_cap", "public_ai"}) c.boolean(j, k);
  for(const char *k : {"name", "description", "public_name", "public_description"}) c.string(j, k);
  c.number(j, "every_min", 1, 1440, true);
  c.number(j, "max_cost_usd_per_day", 0, 1e4, false);
  c.number(j, "chain_strikes", 1, 500, true);
  c.number(j, "chain_expiries", 1, 100, true);
  c.number(j, "max_days", 0, 1500, true);
  c.number(j, "exit_walk_steps", 1, 100, true);
  c.number(j, "exit_walk_sec", 1, 3600, true);
  c.number(j, "credit_stop_max_ratio", 0, 1000, false);
  c.cash(j, "starting_cash", 1, 1e9);
  c.one_of(j, "account_type", {"cash", "margin"});
  c.one_of(j, "tp_sl_basis", {"paid", "mid"});
  c.one_of(j, "exit_style", {"market", "mid_walk"});
  c.time(j, "last_entry");
  c.time(j, "flat_by");
  if(!c.bad.empty()) return c.bad;
  if(!j.contains("underlyings") || (j["underlyings"].is_array() && j["underlyings"].empty())) return "core.json has no underlyings";
  if(!j["underlyings"].is_array()) return "underlyings must be a list of tickers";
  if(j["underlyings"].size() > 40) return "at most 40 underlyings (what the live quote poller can follow)";
  for(const J &u : j["underlyings"])
    if(!ticker(u)) return "underlyings: not a ticker: " + u.dump();
  if(j.contains("windows")) {
    if(!j["windows"].is_array()) return "windows must be a list of \"HH:MM-HH:MM\"";
    for(const J &w : j["windows"]) {
      const std::string s = w.is_string() ? w.get<std::string>() : "";
      const auto dash = s.find('-');
      const int a = dash == std::string::npos ? -1 : parse_hhmm(s.substr(0, dash)), b = dash == std::string::npos ? -1 : parse_hhmm(s.substr(dash + 1));
      if(a < 0 || b < 0 || a > b) return "windows: not \"HH:MM-HH:MM\": " + w.dump();
    }
  }
  if(j.contains("prompt_notes")) {
    const J &n = j["prompt_notes"];
    bool ok = n.is_string() || n.is_array();
    if(n.is_array())
      for(const J &x : n) ok = ok && x.is_string();
    if(!ok) return "prompt_notes must be a text or a list of texts";
  }
  if(j.contains("far_chain")) {
    const J &f = j["far_chain"];
    if(!f.is_object()) return "far_chain must be an object";
    for(auto it = f.begin(); it != f.end(); ++it)
      if(!std::set<std::string>{"right", "min_days", "max_days", "min_otm_pct", "max_otm_pct", "comment"}.count(it.key())) return "far_chain." + it.key() + " is not a setting";
    c.one_of(f, "right", {"put", "call", "both"}, "far_chain.");
    c.number(f, "min_days", 1, 1100, true, "far_chain.");
    c.number(f, "max_days", 1, 1100, true, "far_chain.");
    c.number(f, "min_otm_pct", 0, 90, false, "far_chain.");
    c.number(f, "max_otm_pct", 1, 95, false, "far_chain.");
    if(!c.bad.empty()) return c.bad;
    const FarChain x = trader_config_from_json(j).far;
    if(x.min_days >= x.max_days || x.min_otm_pct >= x.max_otm_pct) return "far_chain: a minimum is not under its maximum";
    if(j["underlyings"].size() > 5) return "far_chain: at most 5 underlyings (each is one more request)";
  }
  if(j.contains("broker") && !j["broker"].is_null() && !j["broker"].is_object()) return "core.json \"broker\" must be an object";
  if(j.contains("limits")) {
    const J &l = j["limits"];
    if(!l.is_object()) return "limits must be an object";
    for(auto it = l.begin(); it != l.end(); ++it) {
      auto r = limit_rules().find(it.key());
      if(r == limit_rules().end()) {
        if(it.key() == "comment") continue;
        return "limits." + it.key() + " is not a limit";
      }
      const char *k = it.key().c_str();
      if(r->second.boolean) c.boolean(l, k, "limits.");
      else if(r->second.money) c.cash(l, k, r->second.lo, r->second.hi, "limits.");
      else c.number(l, k, r->second.lo, r->second.hi, r->first != "max_margin_pct" && r->first != "max_stock_pct", "limits.");
      if(!c.bad.empty()) return c.bad;
    }
  }
  if(j.contains("model")) {
    std::string m = check_model(j["model"]);
    if(!m.empty()) return m;
  }
  trader_config_from_json(j);   // what is left would throw here, not in the running host
  return "";
}

double limit_value(const RiskLimits &l, const std::string &k) {
  if(k == "max_contracts_per_order") return static_cast<double>(l.max_contracts_per_order);
  if(k == "max_open_contracts") return static_cast<double>(l.max_open_contracts);
  if(k == "max_daily_loss") return static_cast<double>(l.max_daily_loss) / kPriceScale;
  if(k == "max_margin_pct") return l.max_margin_pct;
  if(k == "min_open_interest") return static_cast<double>(l.min_open_interest);
  if(k == "min_volume") return static_cast<double>(l.min_volume);
  if(k == "allow_unknown_liquidity") return l.allow_unknown_liquidity;
  if(k == "allow_naked_shorts") return l.allow_naked_shorts;
  if(k == "max_shares_per_order") return static_cast<double>(l.max_shares_per_order);
  if(k == "max_stock_pct") return l.max_stock_pct;
  // 0 is no cap: looser than any amount
  if(k == "max_period_premium") return l.max_period_premium > 0 ? static_cast<double>(l.max_period_premium) / kPriceScale : 1e18;
  if(k == "max_open_premium") return l.max_open_premium > 0 ? static_cast<double>(l.max_open_premium) / kPriceScale : 1e18;
  if(k == "premium_period_months") return l.premium_period_months;
  if(k == "long_options_only") return l.long_options_only;
  return l.allow_short_stock;
}

void diff_into(const std::string &at, const J &a, const J &b, J &out) {
  if(a.is_object() && b.is_object()) {
    std::set<std::string> keys;
    for(auto it = a.begin(); it != a.end(); ++it) keys.insert(it.key());
    for(auto it = b.begin(); it != b.end(); ++it) keys.insert(it.key());
    for(const auto &k : keys) diff_into(at.empty() ? k : at + "." + k, a.contains(k) ? a[k] : J(), b.contains(k) ? b[k] : J(), out);
    return;
  }
  if(a != b) out.push_back({{"key", at}, {"before", a}, {"after", b}});
}

}  // namespace

std::string check_core_manifest(const J &manifest) {
  try {
    return check(manifest);
  } catch(const std::exception &e) {
    return std::string("core.json: ") + e.what();
  }
}

std::vector<std::string> unknown_core_settings(const J &manifest) {
  std::vector<std::string> out;
  if(manifest.is_object())
    for(auto it = manifest.begin(); it != manifest.end(); ++it)
      if(!kTop.count(it.key()) && it.key()[0] != '_') out.push_back(it.key());
  const J m = manifest.is_object() && manifest.contains("model") && manifest["model"].is_object() ? manifest["model"] : J::object();
  if(m.contains("backend") && m["backend"] == "rules" && m.contains("style") && m["style"].is_string() && rules_params(m["style"], J::object()).empty())
    out.push_back("model.style " + m["style"].get<std::string>() + " (this program has no such rules: it trades nothing)");
  return out;
}

LimitChanges limit_changes(const J &before, const J &after) {
  LimitChanges out;
  const AiTraderConfig a = trader_config_from_json(before), b = trader_config_from_json(after);
  const J stated = after.contains("limits") && after["limits"].is_object() ? after["limits"] : J::object();
  auto note = [&](const std::string &name, double x, double y, bool is_stated, bool boolean) {
    const std::string t = name + ": " + (boolean ? (x != 0 ? "true" : "false") : text(x)) + " -> " + (boolean ? (y != 0 ? "true" : "false") : text(y));
    out.loosened.push_back(t);
    if(!is_stated) out.silent.push_back(t);
  };
  for(const auto &kv : limit_rules()) {
    const double x = limit_value(a.limits, kv.first), y = limit_value(b.limits, kv.first);
    if((y - x) * kv.second.looser > 0) note("limits." + kv.first, x, y, stated.contains(kv.first), kv.second.boolean);
  }
  // The AI cost cap: 0 is none
  const double x = a.max_cost_usd_per_day, y = b.max_cost_usd_per_day;
  if(x != y && x > 0 && (y == 0 || y > x)) note("max_cost_usd_per_day", x, y, after.contains("max_cost_usd_per_day"), false);
  return out;
}

J manifest_diff(const J &before, const J &after) {
  J out = J::array();
  diff_into("", before, after, out);
  return out;
}

bool set_setting(J &manifest, const std::string &key, const std::string &value, std::string *error) {
  if(!manifest.is_object()) manifest = J::object();
  J *at = &manifest;
  std::size_t from = 0;
  while(true) {
    const std::size_t dot = key.find('.', from);
    const std::string part = key.substr(from, dot == std::string::npos ? std::string::npos : dot - from);
    if(part.empty()) {
      if(error) *error = "bad setting name '" + key + "'";
      return false;
    }
    if(dot == std::string::npos) {
      J v = J::parse(value, nullptr, false);
      if(v.is_discarded()) v = value;
      if(v.is_null()) at->erase(part);
      else (*at)[part] = v;
      return true;
    }
    if(!at->contains(part)) (*at)[part] = J::object();
    at = &(*at)[part];
    if(!at->is_object()) {
      if(error) *error = key.substr(0, dot) + " holds no settings";
      return false;
    }
    from = dot + 1;
  }
}

}  // namespace ooa
