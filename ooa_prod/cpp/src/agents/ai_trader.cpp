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
// AI options traders (see ai_trader.h).
// ----------------------------------------------------------- //
#include "ai_trader.h"

#include <algorithm>
#include <map>
#include <ctime>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <deque>
#include <sstream>

#include "bsm.h"
#include "calendar.h"
#include "inputs.h"
#include "iv.h"
#include "osa_signals.h"

namespace fs = std::filesystem;

namespace ooa {

using J = nlohmann::json;

namespace {

std::string read_text(const std::string &p) {
  std::ifstream in(p);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

bool parse_window(const std::string &s, std::pair<int, int> &w) {
  int h1, m1, h2, m2;
  if(std::sscanf(s.c_str(), "%d:%d-%d:%d", &h1, &m1, &h2, &m2) != 4) return false;
  w = {h1 * 60 + m1, h2 * 60 + m2};
  return true;
}

Price money_of(const J &j, const char *k, Price def) {
  if(!j.contains(k) || j[k].is_null()) return def;
  Price p = def;
  parse_money(j[k].is_string() ? j[k].get<std::string>() : j[k].dump(), p);
  return p;
}

std::string method_of(const std::string &reason) {
  if(reason.size() > 2 && reason[0] == '[') {
    auto e = reason.find(']');
    if(e != std::string::npos) return reason.substr(1, e - 1);
  }
  return "unnamed";
}

std::string reverse_intent(const std::string &i) {
  if(i == "BTO") return "STC";
  if(i == "STO") return "BTC";
  if(i == "BTC") return "STO";
  return "BTO";
}

}  // namespace

int parse_hhmm(const std::string &s) {
  int h = 0, m = 0;
  char tail = 0;
  if(std::sscanf(s.c_str(), "%d:%d%c", &h, &m, &tail) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return -1;
  return h * 60 + m;
}

static std::string hhmm_text(int minutes) {
  std::string h = std::to_string(minutes / 60 % 24), m = std::to_string(minutes % 60);
  return (h.size() < 2 ? "0" + h : h) + ":" + (m.size() < 2 ? "0" + m : m);
}

AiTraderConfig trader_config_from_json(const J &j) {
  AiTraderConfig c;
  c.name = j.value("name", std::string("ai_trader"));
  c.enabled = j.value("enabled", true);
  if(j.contains("model")) c.model = model_config_from_json(j["model"]);
  if(j.contains("underlyings"))
    for(const J &u : j["underlyings"]) c.underlyings.push_back(u.get<std::string>());
  if(j.contains("windows") && j["windows"].is_array()) {
    c.windows.clear();
    for(const J &w : j["windows"]) {
      std::pair<int, int> p;
      if(w.is_string() && parse_window(w.get<std::string>(), p)) c.windows.push_back(p);
    }
  }
  c.every_min = j.value("every_min", c.every_min);
  c.max_cost_usd_per_day = j.value("max_cost_usd_per_day", c.max_cost_usd_per_day);
  c.starting_cash = money_of(j, "starting_cash", c.starting_cash);
  c.account_type = j.value("account_type", c.account_type);
  c.chain_strikes = j.value("chain_strikes", c.chain_strikes);
  c.chain_expiries = j.value("chain_expiries", c.chain_expiries);
  c.max_days = j.value("max_days", c.max_days);
  if(j.contains("far_chain") && j["far_chain"].is_object()) {
    const J &f = j["far_chain"];
    c.far.on = true;
    const std::string r = f.value("right", std::string("put"));
    c.far.right = r == "call" ? 'C' : r == "both" ? 'B' : 'P';
    c.far.min_days = f.value("min_days", c.far.min_days);
    c.far.max_days = f.value("max_days", c.far.max_days);
    c.far.min_otm_pct = f.value("min_otm_pct", c.far.min_otm_pct);
    c.far.max_otm_pct = f.value("max_otm_pct", c.far.max_otm_pct);
  }
  c.ai_policy = j.value("ai_policy", c.ai_policy);
  c.technicals = j.value("technicals", c.technicals);
  // Loss fixes (12/14/2026), docs/core_settings.md
  if(j.contains("last_entry") && j["last_entry"].is_string()) c.last_entry_min = parse_hhmm(j["last_entry"].get<std::string>());
  if(j.contains("flat_by") && j["flat_by"].is_string()) c.flat_by_min = parse_hhmm(j["flat_by"].get<std::string>());
  c.tp_sl_basis = j.value("tp_sl_basis", c.tp_sl_basis);
  if(c.tp_sl_basis != "mid") c.tp_sl_basis = "paid";
  c.combo_width_cap = j.value("combo_width_cap", c.combo_width_cap);
  c.exit_style = j.value("exit_style", c.exit_style);
  if(c.exit_style != "mid_walk") c.exit_style = "market";
  c.exit_walk_steps = std::max(1, j.value("exit_walk_steps", c.exit_walk_steps));
  c.exit_walk_sec = std::max(1, j.value("exit_walk_sec", c.exit_walk_sec));
  c.credit_stop_max_ratio = std::max(0.0, j.value("credit_stop_max_ratio", c.credit_stop_max_ratio));
  if(j.contains("prompt_notes")) {
    const J &n = j["prompt_notes"];
    if(n.is_string() && !n.get<std::string>().empty()) c.prompt_notes.push_back(n.get<std::string>());
    if(n.is_array())
      for(const J &x : n)
        if(x.is_string() && !x.get<std::string>().empty()) c.prompt_notes.push_back(x.get<std::string>());
  }
  if(j.contains("limits")) {
    const J &l = j["limits"];
    c.limits.max_contracts_per_order = l.value("max_contracts_per_order", c.limits.max_contracts_per_order);
    c.limits.max_open_contracts = l.value("max_open_contracts", c.limits.max_open_contracts);
    c.limits.max_daily_loss = money_of(l, "max_daily_loss", c.limits.max_daily_loss);
    c.limits.max_margin_pct = l.value("max_margin_pct", c.limits.max_margin_pct);
    c.limits.min_open_interest = l.value("min_open_interest", c.limits.min_open_interest);
    c.limits.min_volume = l.value("min_volume", c.limits.min_volume);
    c.limits.allow_unknown_liquidity = l.value("allow_unknown_liquidity", c.limits.allow_unknown_liquidity);
    c.limits.allow_naked_shorts = l.value("allow_naked_shorts", c.limits.allow_naked_shorts);
    c.limits.max_shares_per_order = l.value("max_shares_per_order", c.limits.max_shares_per_order);
    c.limits.max_stock_pct = l.value("max_stock_pct", c.limits.max_stock_pct);
    c.limits.allow_short_stock = l.value("allow_short_stock", c.limits.allow_short_stock);
    c.limits.max_period_premium = money_of(l, "max_period_premium", c.limits.max_period_premium);
    c.limits.premium_period_months = l.value("premium_period_months", c.limits.premium_period_months);
    c.limits.max_open_premium = money_of(l, "max_open_premium", c.limits.max_open_premium);
    c.limits.long_options_only = l.value("long_options_only", c.limits.long_options_only);
  }
  return c;
}

bool load_trader_configs(const std::string &path, std::vector<AiTraderConfig> &out, std::string *error) {
  J j = J::parse(read_text(path), nullptr, false);
  if(j.is_discarded() || !j.contains("traders") || !j["traders"].is_array()) {
    if(error) *error = path + ": expected {\"traders\": [...]}";
    return false;
  }
  std::set<std::string> names;
  for(const J &t : j["traders"]) {
    AiTraderConfig c = trader_config_from_json(t);
    if(!names.insert(c.name).second) {
      if(error) *error = path + ": two traders named " + c.name;
      return false;
    }
    out.push_back(c);
  }
  return true;
}


// The most underlyings a core may watch: what one live poller can follow every few seconds (each name is one stock
// snapshot plus its option chain pages within max_days), not a trading rule
constexpr std::size_t kMaxWatchedUnderlyings = 40;

bool valid_ticker(const std::string &t) {
  if(t.empty() || t.size() > 6 || !std::isupper(static_cast<unsigned char>(t[0]))) return false;
  for(char ch : t)
    if(!(std::isupper(static_cast<unsigned char>(ch)) || std::isdigit(static_cast<unsigned char>(ch)) || ch == '.')) return false;
  return true;
}

// OOA on a node of its own (OOA_STANDALONE=1, automate/ooa_standalone_feeds.py): its own Alpaca news and ideas, no
// OSA files
bool standalone_mode() {
  const char *s = std::getenv("OOA_STANDALONE");
  return s && std::string(s) == "1";
}

// Ideas for the watch list, read only from OSA's data folder ($OSA_DATA or ~/osa_data): the SIP day trade top 10
// and the biggest gainers, plus the most traded option underlyings
J market_candidates(const std::string &data_dir) {
  J c = J::object();
  if(standalone_mode()) {   // Alpaca's most actives and movers (ooa_standalone_feeds.py ideas)
    c["most_traded_options"] = {"SPY", "QQQ", "IWM", "DIA", "AAPL", "NVDA", "TSLA", "MSFT", "AMZN", "META", "GOOGL", "AMD",
                                "NFLX", "AVGO", "PLTR", "COIN", "MSTR", "SMCI", "BAC", "XLF", "SLV", "GLD", "TLT", "UBER"};
    J a = J::parse(read_text(data_dir + "/ideas/alpaca_ideas.json"), nullptr, false);
    c["most_actives"] = a.is_object() && a.contains("most_actives") ? a["most_actives"] : J::array();
    c["gainers"] = a.is_object() && a.contains("gainers") ? a["gainers"] : J::array();
    c["losers"] = a.is_object() && a.contains("losers") ? a["losers"] : J::array();
    c["note"] = "Ideas only. Many small caps have no listed options or thin ones; your volume floor and the quotes decide.";
    return c;
  }
  c["most_traded_options"] = {"SPY", "QQQ", "IWM", "DIA", "AAPL", "NVDA", "TSLA", "MSFT", "AMZN", "META", "GOOGL", "AMD",
                              "NFLX", "AVGO", "PLTR", "COIN", "MSTR", "SMCI", "BAC", "XLF", "SLV", "GLD", "TLT", "UBER"};
  const char *od = std::getenv("OSA_DATA");
  const char *h = std::getenv("HOME");
  std::string osa = od && *od ? od : std::string(h ? h : "") + "/osa_data";
  // SIP day trade top 10 (CSV: the Ticker column)
  J top = J::array();
  std::ifstream csv(osa + "/screeners/sip/reports/sip_daytrade_top10_regular.csv");
  std::string line;
  int col = -1;
  if(std::getline(csv, line)) {
    std::stringstream hs(line);
    std::string f;
    for(int i = 0; std::getline(hs, f, ','); i++)
      if(f == "Ticker") col = i;
  }
  while(col >= 0 && std::getline(csv, line) && top.size() < 10) {
    std::stringstream ls(line);
    std::string f;
    for(int i = 0; std::getline(ls, f, ','); i++)
      if(i == col) {
        if(valid_ticker(f)) top.push_back(f);
        break;
      }
  }
  c["osa_daytrade_top10"] = top;
  J g = J::parse(read_text(osa + "/screeners/sip/gainers/alpaca_gainers.json"), nullptr, false);
  J gl = J::array();
  if(g.is_object() && g.contains("rows") && g["rows"].is_array())
    for(const J &r : g["rows"]) {
      std::string t = r.value("Ticker", "");
      if(valid_ticker(t) && gl.size() < 15) gl.push_back(J{{"ticker", t}, {"change_pct", r.value("Change", 0.0) * 100}});
    }
  c["osa_gainers"] = gl;
  c["note"] = "Ideas only. Many small caps have no listed options or thin ones; your volume floor and the quotes decide.";
  return c;
}


// OSA's news (automate/ooa_osa_news.sh writes $OOA_DATA/news/osa/items/<UTC day>.jsonl): the most mentioned tickers
// of the last hours with their up / down ratings and latest headline, and the latest headlines of the names watched
J news_context(const std::string &data_dir, const std::vector<std::string> &watched, Timestamp now) {
  J out = {{"hot", J::array()}, {"yours", J::object()}};
  std::time_t t = static_cast<std::time_t>(now / kNsPerSecond);
  struct Hot { int n = 0, up = 0, down = 0; std::string latest_time, latest_title; };
  std::map<std::string, Hot> hot;
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> mine;
  std::set<std::string> want(watched.begin(), watched.end());
  char since[32];
  std::time_t s0 = t - 6 * 3600;
  std::tm tm{};
  gmtime_r(&s0, &tm);
  std::strftime(since, sizeof(since), "%Y-%m-%dT%H:%M:%SZ", &tm);
  // one item counts once, by its last line: an update has the same id, and the reader may give the last days again after
  // OSA moved to the other computer
  std::vector<J> items;
  std::map<std::string, std::size_t> at;   // id -> its place in items
  for(int back = 1; back >= 0; back--) {
    std::time_t d = t - back * 86400;
    gmtime_r(&d, &tm);
    char day[16];
    std::strftime(day, sizeof(day), "%Y-%m-%d", &tm);
    std::ifstream in((fs::path(data_dir) / "news" / (standalone_mode() ? "alpaca" : "osa") / "items" / (std::string(day) + ".jsonl")).string());
    std::string line;
    while(std::getline(in, line)) {
      J j = J::parse(line, nullptr, false);
      if(!j.is_object()) continue;
      std::string id = j.contains("id") && j["id"].is_string() ? j["id"].get<std::string>() : "";
      auto it = id.empty() ? at.end() : at.find(id);
      if(it != at.end()) { items[it->second] = std::move(j); continue; }
      if(!id.empty()) at[id] = items.size();
      items.push_back(std::move(j));
    }
  }
  for(const J &j : items) {
    std::string when = j.value("time", "");
    if(when < since) continue;
    std::string title = j.value("title", "").substr(0, 160);
    std::string rating = j.value("rating", "");
    if(!j.contains("symbols") || !j["symbols"].is_array()) continue;
    for(const J &sy : j["symbols"]) {
      if(!sy.is_string()) continue;
      std::string sym = sy.get<std::string>();
      Hot &h = hot[sym];
      h.n++;
      if(rating.rfind("up", 0) == 0) h.up++;
      if(rating.rfind("down", 0) == 0) h.down++;
      if(when >= h.latest_time) {
        h.latest_time = when;
        h.latest_title = title;
      }
      if(want.count(sym)) mine[sym].push_back({when, title});
    }
  }
  std::vector<std::pair<std::string, Hot>> v(hot.begin(), hot.end());
  std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.n > b.second.n; });
  for(std::size_t i = 0; i < v.size() && i < 20; i++)
    out["hot"].push_back({{"ticker", v[i].first}, {"items_6h", v[i].second.n}, {"rated_up", v[i].second.up},
                          {"rated_down", v[i].second.down}, {"latest", v[i].second.latest_title}});
  for(auto &kv : mine) {
    std::sort(kv.second.begin(), kv.second.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    J l = J::array();
    for(std::size_t i = 0; i < kv.second.size() && i < 4; i++) l.push_back(kv.second[i].first + " " + kv.second[i].second);
    out["yours"][kv.first] = l;
  }
  out["source"] = standalone_mode() ? "Alpaca news, last 6 hours" : "OSA news database, last 6 hours; ratings are OSA's rules, not advice";
  return out;
}

// The ticker's daily price history (12/06/2026, personal: an options trader watching a stock run up for days or weeks
// may start buying puts, or calls after a long slide; PLTR fell from the 160s to the low 100s, then went over 200),
// from OSA's daily bars (<osa_data>/all_stocks/<SYM>/<SYM>_bars_<stamp>.csv, the newest file): the moves over 5, 10,
// 20 and 60 trading days, the up / down streak, where it is in its 20-day range, RSI, the 50 / 200 day averages and
// OSA's trend. Null when OSA has no bars for it (standalone: none).
J price_history(const std::string &sym) {
  if(standalone_mode()) return J();
  const char *od = std::getenv("OSA_DATA");
  const char *h = std::getenv("HOME");
  fs::path dir = fs::path(od && *od ? od : std::string(h ? h : "") + "/osa_data") / "all_stocks" / sym;
  std::string newest;
  std::error_code ec;
  for(const auto &e : fs::directory_iterator(dir, ec)) {
    std::string n = e.path().filename().string();
    if(n.rfind(sym + "_bars_", 0) == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, ".csv") == 0 && n > newest) newest = n;
  }
  if(newest.empty()) return J();
  std::ifstream in((dir / newest).string());
  std::string line;
  if(!std::getline(in, line)) return J();
  std::map<std::string, int> col;
  {
    std::stringstream hs(line);
    std::string f;
    for(int i = 0; std::getline(hs, f, ','); i++) col[f] = i;
  }
  if(!col.count("Date") || !col.count("Close")) return J();
  std::deque<std::vector<std::string>> rows;   // the last 61 days
  while(std::getline(in, line)) {
    std::vector<std::string> f;
    std::stringstream ls(line);
    std::string x;
    while(std::getline(ls, x, ',')) f.push_back(x);
    if(f.size() <= static_cast<std::size_t>(col["Close"])) continue;
    rows.push_back(f);
    if(rows.size() > 61) rows.pop_front();
  }
  if(rows.size() < 2) return J();
  auto get = [&](const std::vector<std::string> &r, const char *k) -> double {
    auto it = col.find(k);
    if(it == col.end() || static_cast<std::size_t>(it->second) >= r.size() || r[it->second].empty()) return std::nan("");
    return std::atof(r[it->second].c_str());
  };
  auto r2 = [](double v) { return std::round(v * 100) / 100; };
  const auto &last = rows.back();
  double close = get(last, "Close");
  J out = {{"date", last[col["Date"]]}, {"close", r2(close)}, {"source", "OSA daily bars"}};
  for(int n : {5, 10, 20, 60}) {
    std::string k = "change_" + std::to_string(n) + "d_pct";
    if(rows.size() > static_cast<std::size_t>(n)) {
      double then = get(rows[rows.size() - 1 - n], "Close");
      out[k] = then > 0 ? J(r2((close / then - 1) * 100)) : J();
    } else {
      out[k] = nullptr;
    }
  }
  int streak = 0;   // + up days in a row, - down days in a row
  for(std::size_t i = rows.size() - 1; i > 0; i--) {
    double c = get(rows[i], "Close"), p = get(rows[i - 1], "Close");
    int d = c > p ? 1 : c < p ? -1 : 0;
    if(d == 0 || (streak != 0 && (d > 0) != (streak > 0))) break;
    streak += d;
  }
  out["streak_days"] = streak;
  double hi = -1e300, lo = 1e300;
  for(std::size_t i = rows.size() > 20 ? rows.size() - 20 : 0; i < rows.size(); i++) {
    double hh = get(rows[i], "High"), ll = get(rows[i], "Low");
    if(!std::isnan(hh)) hi = std::max(hi, hh);
    if(!std::isnan(ll)) lo = std::min(lo, ll);
  }
  if(hi > 0 && lo < 1e300) {
    out["high_20d"] = r2(hi);
    out["low_20d"] = r2(lo);
    out["from_high_20d_pct"] = r2((close / hi - 1) * 100);
    out["from_low_20d_pct"] = r2((close / lo - 1) * 100);
  }
  for(const char *k : {"RSI_14", "SMA_50", "SMA_200"}) {
    double v = get(last, k);
    std::string key = k;
    for(char &ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    out[key] = std::isnan(v) ? J() : J(r2(v));
  }
  if(col.count("Trend") && static_cast<std::size_t>(col["Trend"]) < last.size()) out["trend"] = last[col["Trend"]];
  double age = get(last, "Trend_Age");
  if(!std::isnan(age)) out["trend_age_days"] = static_cast<int>(age);
  return out;
}

// ---- the risk gate ----

namespace {
// A stock order (12/06/2026): size, the daily loss stop, short stock as the policy allows, the position's share of
// equity after the trade, then the engine's own checks and the margin use
std::string risk_check_stock(const RiskLimits &lim, const OrderSubmit &o, const Session &s, const TraderDay &day) {
  if(o.quantity <= 0) return "quantity must be positive";
  if(o.quantity > lim.max_shares_per_order)
    return "max_shares_per_order: " + std::to_string(o.quantity) + " > " + std::to_string(lim.max_shares_per_order);
  bool opening = o.intent == "BTO" || o.intent == "STO";
  AccountSummary a = s.account();
  if(opening && day.start_equity > 0 && a.equity < day.start_equity - lim.max_daily_loss)
    return "max_daily_loss: equity " + money_text(a.equity) + " is down more than " + money_text(lim.max_daily_loss) + " today";
  if(o.intent == "STO" && !lim.allow_short_stock) return "short stock " + o.stock + " (allow_short_stock is off)";
  if(opening) {
    Price spot = 0;
    s.spot(o.stock, spot);
    std::int64_t after = s.ledger().position(Session::stock_instrument(o.stock)) + (o.intent == "BTO" ? o.quantity : -o.quantity);
    if(a.equity > 0 && spot > 0) {
      double pct = 100.0 * static_cast<double>(std::llabs(after) * spot) / static_cast<double>(a.equity);
      if(pct > lim.max_stock_pct) {
        char buf[112];
        std::snprintf(buf, sizeof(buf), "max_stock_pct: %s at %.1f%% of equity after the trade > %.1f%%", o.stock.c_str(), pct, lim.max_stock_pct);
        return buf;
      }
    }
  }
  OrderPreview pv = s.preview(o);
  if(!pv.ok) return "engine: " + pv.reason;
  if(opening && a.equity > 0 && pv.requirement_after > 0) {
    double pct = 100.0 * static_cast<double>(pv.requirement_after) / static_cast<double>(a.equity);
    if(pct > lim.max_margin_pct) {
      char buf[96];
      std::snprintf(buf, sizeof(buf), "max_margin_pct: %.1f%% of equity after the trade > %.1f%%", pct, lim.max_margin_pct);
      return buf;
    }
  }
  return "";
}
}  // namespace

std::string risk_check(const RiskLimits &lim, const OrderSubmit &o, const Session &s, const TraderDay &day) {
  if(!o.stock.empty()) return risk_check_stock(lim, o, s, day);
  std::vector<OrderLegSpec> legs = o.legs.empty() ? std::vector<OrderLegSpec>{OrderLegSpec{o.contract, o.intent, 1}} : o.legs;
  if(o.quantity <= 0) return "quantity must be positive";
  std::int64_t contracts = 0, opening = 0;
  for(const OrderLegSpec &l : legs) {
    contracts += o.quantity * l.ratio;
    if(l.intent == "BTO" || l.intent == "STO") opening += o.quantity * l.ratio;
  }
  if(contracts > lim.max_contracts_per_order)
    return "max_contracts_per_order: " + std::to_string(contracts) + " > " + std::to_string(lim.max_contracts_per_order);
  std::int64_t open_now = 0;
  for(const std::string &i : s.ledger().open_instruments())
    if(i.rfind("O:", 0) == 0) open_now += std::llabs(s.ledger().position(i));
  if(open_now + opening > lim.max_open_contracts)
    return "max_open_contracts: " + std::to_string(open_now + opening) + " > " + std::to_string(lim.max_open_contracts);
  AccountSummary a = s.account();
  if(opening > 0 && day.start_equity > 0 && a.equity < day.start_equity - lim.max_daily_loss)
    return "max_daily_loss: equity " + money_text(a.equity) + " is down more than " + money_text(lim.max_daily_loss) + " today";
  // No naked shorts: per type, the long legs expiring no earlier must cover the short legs
  if(!lim.allow_naked_shorts)
    for(const OrderLegSpec &sl : legs) {
      if(sl.intent != "STO") continue;
      // Counted in contracts: the legs' ratios times the order quantity
      std::int64_t shorts = 0, longs = 0;
      for(const OrderLegSpec &l : legs) {
        if(l.contract.right != sl.contract.right) continue;
        if(l.intent == "STO" && !(l.contract.expiry < sl.contract.expiry) && !(sl.contract.expiry < l.contract.expiry)) shorts += l.ratio * o.quantity;
        if(l.intent == "BTO" && !(l.contract.expiry < sl.contract.expiry)) longs += l.ratio * o.quantity;
      }
      // Shares held cover short calls, 100 a contract (a covered call, 12/06/2026), each share once: short calls
      // already held and not matched by long calls held use up shares first (12/09/2026 release review: a second
      // short call on 100 shares, or STO 2 calls on 100 shares, passed as covered)
      if(sl.contract.right == OptionRight::Call) {
        std::string und = default_contract(sl.contract).underlying;
        std::int64_t held_short = 0, held_long = 0;
        for(const std::string &i : s.ledger().open_instruments()) {
          if(i.rfind("O:", 0) != 0) continue;
          auto h = parse_occ(i.substr(2));
          if(!h || h->right != OptionRight::Call || default_contract(*h).underlying != und) continue;
          std::int64_t q = s.ledger().position(i);
          if(q > 0) held_long += q;
          else held_short -= q;
        }
        std::int64_t cover = std::max<std::int64_t>(0, s.ledger().position(Session::stock_instrument(und))) / 100 -
                             std::max<std::int64_t>(0, held_short - held_long);
        longs += std::max<std::int64_t>(0, cover);
      }
      if(longs < shorts) return "naked short " + sl.contract.to_compact() + " (no covering long leg; allow_naked_shorts is off)";
    }
  // Liquidity floor on every opening leg
  for(const OrderLegSpec &l : legs) {
    if(l.intent != "BTO" && l.intent != "STO") continue;
    const QuoteUpdate *q = s.quote(l.contract);
    if(!q) return "no quote for " + l.contract.to_compact();
    bool unknown = q->open_interest < 0 || q->volume < 0;
    if(unknown && !lim.allow_unknown_liquidity && (lim.min_open_interest > 0 || lim.min_volume > 0))
      return "liquidity unknown for " + l.contract.to_compact();
    if(q->open_interest >= 0 && q->open_interest < lim.min_open_interest)
      return "liquidity: open interest " + std::to_string(q->open_interest) + " < " + std::to_string(lim.min_open_interest) + " on " + l.contract.to_compact();
    if(q->volume >= 0 && q->volume < lim.min_volume)
      return "liquidity: volume " + std::to_string(q->volume) + " < " + std::to_string(lim.min_volume) + " on " + l.contract.to_compact();
  }
  // The engine's own checks and the margin use after the trade
  OrderPreview pv = s.preview(o);
  if(!pv.ok) return "engine: " + pv.reason;
  if(a.equity > 0 && pv.requirement_after > 0) {
    double pct = 100.0 * static_cast<double>(pv.requirement_after) / static_cast<double>(a.equity);
    if(pct > lim.max_margin_pct) {
      char buf[96];
      std::snprintf(buf, sizeof(buf), "max_margin_pct: %.1f%% of equity after the trade > %.1f%%", pct, lim.max_margin_pct);
      return buf;
    }
  }
  return "";
}

// ---- the trader ----

AiTrader::AiTrader(AiTraderConfig cfg, std::string folder, std::string prompt)
  : cfg_(std::move(cfg)), folder_(std::move(folder)), prompt_(std::move(prompt)), model_(make_model(cfg_.model)) {
  std::error_code ec;
  fs::create_directories(fs::path(folder_) / "context", ec);
  playbook_ = read_text((fs::path(folder_) / "playbook.md").string());
  std::ifstream ls((fs::path(folder_) / "lessons.jsonl").string());
  std::string line;
  while(std::getline(ls, line)) {
    J l = J::parse(line, nullptr, false);
    if(l.is_object()) lessons_.push_back(l.value("text", ""));
  }
  std::ifstream os((fs::path(folder_) / "outcomes.jsonl").string());
  while(std::getline(os, line)) {
    J o = J::parse(line, nullptr, false);
    if(o.is_object()) outcomes_.push_back(o);
  }
  load_policy();
  publish_underlyings();
}

bool AiTrader::apply_policy(const J &p, std::string *why) {
  if(!p.is_object()) {
    if(why) *why = "policy is not an object";
    return false;
  }
  RiskLimits l = cfg_.limits;
  auto num = [&](const char *k, double lo, double hi, double &out) {
    if(!p.contains(k)) return true;
    if(!p[k].is_number() || p[k].get<double>() < lo || p[k].get<double>() > hi) {
      if(why) *why = std::string("policy ") + k + " must be a number from " + std::to_string((long long)lo) + " to " + std::to_string((long long)hi);
      return false;
    }
    out = p[k].get<double>();
    return true;
  };
  double v;
  v = (double)l.max_contracts_per_order;
  if(!num("max_contracts_per_order", 1, 1000, v)) return false;
  l.max_contracts_per_order = (std::int64_t)v;
  v = (double)l.max_open_contracts;
  if(!num("max_open_contracts", 1, 5000, v)) return false;
  l.max_open_contracts = (std::int64_t)v;
  v = l.max_daily_loss / 1e4;
  if(!num("max_daily_loss", 1, 1e9, v)) return false;
  l.max_daily_loss = (Price)std::llround(v * kPriceScale);
  if(!num("max_margin_pct", 1, 100, l.max_margin_pct)) return false;
  v = (double)l.min_open_interest;
  if(!num("min_open_interest", 0, 1e9, v)) return false;
  l.min_open_interest = (std::int64_t)v;
  v = (double)l.min_volume;
  if(!num("min_volume", 0, 1e9, v)) return false;
  l.min_volume = (std::int64_t)v;
  if(p.contains("allow_unknown_liquidity") && p["allow_unknown_liquidity"].is_boolean()) l.allow_unknown_liquidity = p["allow_unknown_liquidity"].get<bool>();
  v = (double)l.max_shares_per_order;
  if(!num("max_shares_per_order", 1, 1e6, v)) return false;
  l.max_shares_per_order = (std::int64_t)v;
  if(!num("max_stock_pct", 1, 100, l.max_stock_pct)) return false;
  if(p.contains("allow_short_stock") && p["allow_short_stock"].is_boolean()) l.allow_short_stock = p["allow_short_stock"].get<bool>();
  l.allow_naked_shorts = cfg_.limits.allow_naked_shorts;   // a person's switch, never the policy's
  cfg_.limits = l;
  return true;
}

void AiTrader::load_policy() {
  if(!cfg_.ai_policy) return;
  J p = J::parse(read_text((fs::path(folder_) / "policy.json").string()), nullptr, false);
  if(p.is_object()) apply_policy(p.contains("limits") ? p["limits"] : p, nullptr);
  if(p.is_object() && p.contains("underlyings")) apply_watchlist(p["underlyings"], nullptr);
}

bool AiTrader::apply_watchlist(const J &list, std::string *why) {
  if(!list.is_array() || list.empty()) {
    if(why) *why = "underlyings must be a list of tickers";
    return false;
  }
  std::vector<std::string> out;
  for(const J &t : list) {
    std::string s = t.is_string() ? t.get<std::string>() : "";
    for(char &ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if(!valid_ticker(s)) {
      if(why) *why = "not a ticker: " + (t.is_string() ? t.get<std::string>() : t.dump());
      return false;
    }
    if(std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
  }
  if(out.size() > kMaxWatchedUnderlyings) {
    if(why) *why = "at most " + std::to_string(kMaxWatchedUnderlyings) + " underlyings (what the live quote poller can follow)";
    return false;
  }
  cfg_.underlyings = out;
  publish_underlyings();
  return true;
}

void AiTrader::record_outcome(StrategyContext &ctx, const Entry &en) {
  if(!en.valued || en.entry_net == 0) return;
  double pnl = (en.last_value - en.entry_net) / 1e4 * en.multiplier() * en.qty;
  J o = {{"time", eastern_iso(ctx.now())}, {"method", en.method}, {"entry_order", en.order_id}, {"qty", en.qty},
         {"entry_net", en.entry_net / 1e4}, {"exit_value", en.last_value / 1e4}, {"pnl_est", std::round(pnl * 100) / 100},
         {"result", pnl > 0 ? "win" : pnl < 0 ? "loss" : "flat"}, {"closed", en.closed_why.empty() ? "expired or assigned" : en.closed_why},
         {"held_hours", en.opened ? std::round((ctx.now() - en.opened) / 3.6e12 * 10) / 10 : 0.0}};
  outcomes_.push_back(o);
  if(outcomes_.size() > 200) outcomes_.erase(outcomes_.begin());
  append("outcomes.jsonl", o.dump());
}

void AiTrader::attach(Session &s) {
  session_ = &s;
  s.set_combo_payoff_cap(cfg_.combo_width_cap);
  attach_strategy(s, *this);
}

void AiTrader::update_config(const AiTraderConfig &cfg) {
  std::unique_lock<std::mutex> lk;
  if(session_) lk = std::unique_lock<std::mutex>(session_->mutex());
  AiTraderConfig keep = cfg_;
  cfg_ = cfg;
  cfg_.name = keep.name;
  cfg_.starting_cash = keep.starting_cash;
  cfg_.account_type = keep.account_type;
  model_ = make_model(cfg_.model);
  if(session_) session_->set_combo_payoff_cap(cfg_.combo_width_cap);
  load_policy();   // an AI policy stays the risk gate across manifest edits
  publish_underlyings();
}

void AiTrader::set_draining(bool on) {
  std::unique_lock<std::mutex> lk;
  if(session_) lk = std::unique_lock<std::mutex>(session_->mutex());
  draining_ = on;
  append("runs.log", (session_ ? eastern_iso(session_->now()) : std::string("-")) + (on ? " draining: no new entries, open ones are managed until they are closed" : " no longer draining"));
  if(!on || !session_) return;
  // The entries' orders still waiting: only those (an exit order keeps working)
  std::vector<std::uint64_t> waiting;
  std::set<std::uint64_t> exits;
  for(const Entry &en : entries_)
    if(en.exit_order) exits.insert(en.exit_order);
  for(const auto &kv : session_->orders()) {
    const Order &o = kv.second;
    if(!working(o.state) || exits.count(kv.first)) continue;
    bool opens = o.legs.empty() && (o.intent == Intent::BTO || o.intent == Intent::STO);
    for(const auto &l : o.legs) opens = opens || l.intent == Intent::BTO || l.intent == Intent::STO;
    if(opens) waiting.push_back(kv.first);
  }
  for(std::uint64_t id : waiting) session_->cancel(id, "core draining");
}

void AiTrader::append(const std::string &file, const std::string &line) const {
  std::ofstream((fs::path(folder_) / file).string(), std::ios::app) << line << "\n";
}

bool AiTrader::killed(std::string *why) const {
  std::ifstream k((fs::path(folder_) / "KILL").string());
  if(!k) return false;
  std::string first;
  std::getline(k, first);
  if(why) *why = first.empty() ? "KILL file" : first;
  return true;
}

double AiTrader::cost_today(const std::string &date) const {
  std::ifstream in((fs::path(folder_) / "costs.jsonl").string());
  std::string line;
  double total = 0;
  while(std::getline(in, line)) {
    J c = J::parse(line, nullptr, false);
    if(c.is_object() && c.value("time", "").substr(0, 10) == date) total += c.value("cost_usd", 0.0);
  }
  return total;
}

void AiTrader::on_close(StrategyContext &, const Date &) {}

void AiTrader::on_event(StrategyContext &ctx, const Event &e) {
  if(e.type() != EventType::Underlying) return;
  const UnderlyingQuote &uq = std::get<UnderlyingQuote>(e.payload);
  const std::string &u = uq.symbol;
  // A live poll (12/22/2026): decide once, on its last record, when the option quotes of every name are in. Before, a
  // plan ran on the poll's first stock price, with every option quote still the previous poll's. The last record may
  // carry a name this core does not follow: it closes the poll for all.
  if(uq.poll == UnderlyingQuote::Poll::More) return;
  if(uq.poll == UnderlyingQuote::Poll::None && !cfg_.underlyings.empty() && std::find(cfg_.underlyings.begin(), cfg_.underlyings.end(), u) == cfg_.underlyings.end()) return;
  int sod = 0;
  Date d = utc_to_eastern_date(ctx.now(), &sod);
  if(day_.date != date_text(d)) {
    day_.date = date_text(d);
    day_.start_equity = ctx.account().equity;
  }
  if(!restore_done_) {
    restore_done_ = true;
    restore_entries(ctx);
    load_premium();
  }
  manage(ctx);
  int minute = sod / 60;
  bool in_window = false;
  for(const auto &w : cfg_.windows)
    if(minute >= w.first && minute <= w.second) in_window = true;
  // No new plan after the stock close (4:00 PM, 1:00 PM on an early close): the option quotes stop moving and a
  // virtual fill on them would not be real; the take profit, stop and expiry closes above still run
  if(minute >= market_close_minute(d)) in_window = false;
  if(!in_window || draining_ || !cfg_.enabled) return;
  if(last_run_ != INT64_MIN && ctx.now() - last_run_ < static_cast<Timestamp>(cfg_.every_min) * 60 * kNsPerSecond) return;
  last_run_ = ctx.now();
  run_once(ctx);
}

J AiTrader::build_context(StrategyContext &ctx) {
  AccountSummary a = ctx.account();
  J c;
  c["schema"] = "options_context/1";
  c["trader"] = cfg_.name;
  c["time"] = eastern_iso(ctx.now());
  c["virtual"] = true;
  c["account"] = {{"type", a.type}, {"cash", a.cash / 1e4}, {"equity", a.equity / 1e4}, {"buying_power", a.buying_power / 1e4},
                  {"initial_requirement", a.initial_requirement / 1e4}, {"realized", a.realized / 1e4}, {"unrealized", a.unrealized / 1e4},
                  {"fees", a.fees / 1e4}, {"day_start_equity", day_.start_equity / 1e4}};
  const RiskLimits &l = cfg_.limits;
  c["limits"] = {{"max_contracts_per_order", l.max_contracts_per_order}, {"max_open_contracts", l.max_open_contracts},
                 {"max_daily_loss", l.max_daily_loss / 1e4}, {"max_margin_pct", l.max_margin_pct},
                 {"min_open_interest", l.min_open_interest}, {"min_volume", l.min_volume}, {"allow_naked_shorts", l.allow_naked_shorts},
                 {"max_shares_per_order", l.max_shares_per_order}, {"max_stock_pct", l.max_stock_pct}, {"allow_short_stock", l.allow_short_stock}};
  if(cfg_.ai_policy) {
    c["limits_are_your_policy"] = true;   // you set these with "policy" in your plan
    c["your_underlyings"] = cfg_.underlyings;   // you choose these with "underlyings" in your plan
    c["max_underlyings"] = kMaxWatchedUnderlyings;
    // The data root: $OOA_DATA, else two levels above the core's folder (<data>/cores/<name>)
    const char *od = std::getenv("OOA_DATA");
    std::string data_dir = od && *od ? od : fs::path(folder_).parent_path().parent_path().string();
    c["market_candidates"] = market_candidates(data_dir);
    c["news"] = news_context(data_dir, cfg_.underlyings, ctx.now());
    J pol = J::parse(read_text((fs::path(folder_) / "policy.json").string()), nullptr, false);
    if(pol.is_object() && pol.contains("notes")) c["your_policy_notes"] = pol["notes"];
  }
  if(l.max_period_premium > 0 || l.max_open_premium > 0) {
    const Premium p = premium(ctx);
    c["premium"] = {{"period_paid", p.period / 1e4}, {"period_cap", l.max_period_premium / 1e4}, {"period_months", l.premium_period_months},
                    {"open", p.open / 1e4}, {"open_cap", l.max_open_premium / 1e4}, {"buys", p.buys},
                    {"days_since_buy", p.last_buy ? J(days_from_civil(utc_to_eastern_date(ctx.now())) - days_from_civil(utc_to_eastern_date(p.last_buy))) : J()}};
  }
  c["positions"] = J::array();
  if(session_)
    for(const PositionView &p : session_->positions()) {
      std::string und = p.instrument.substr(2);
      if(p.instrument.rfind("O:", 0) == 0)
        if(auto occ = parse_occ(und)) und = default_contract(*occ).underlying;
      c["positions"].push_back({{"instrument", p.instrument}, {"underlying", und}, {"qty", p.qty}, {"basis", p.basis / 1e4},
                                {"mark", p.mark.price / 1e4}, {"mark_source", p.mark.source}, {"unrealized", p.unrealized / 1e4}});
    }
  c["underlyings"] = J::array();
  Date today = utc_to_eastern_date(ctx.now());
  // OSA's stock data for the names watched (12/06/2026): its market feed once a run, its profile table
  const std::map<std::string, OsaFeedSymbol> osa_feed = read_osa_feed(std::set<std::string>(cfg_.underlyings.begin(), cfg_.underlyings.end()), ctx.now());
  const J osa_in = osa_inputs();
  for(const std::string &u : cfg_.underlyings) {
    Price sp = 0;
    if(!ctx.spot(u, sp)) continue;
    double spot = sp / 1e4;
    std::vector<QuoteUpdate> qs = ctx.quotes_of(u);
    OptionsRead r = options_read(qs, sp, ctx.now());
    J uj = {{"symbol", u}, {"spot", spot}};
    J hist = price_history(u);
    auto of = osa_feed.find(u);
    if(hist.is_null() && of != osa_feed.end()) hist = feed_history(of->second);   // SPY, QQQ: no all_stocks bars
    if(!hist.is_null()) uj["history"] = hist;
    if(of != osa_feed.end()) {   // today's session (OSA's 5 minute bars)
      J intra = feed_intraday(of->second, ctx.now());
      if(!intra.is_null()) uj["intraday"] = intra;
      if(cfg_.technicals) {
        J tech = feed_technicals(of->second, ctx.now());
        if(!tech.is_null()) uj["technicals"] = tech;
      }
    }
    J si = short_interest(osa_in, u);
    if(!si.is_null()) uj["short_interest"] = si;
    uj["flow_side"] = flow_side(qs);
    {   // the stock itself (12/06/2026: the trader may trade the shares)
      Price b = 0, a2 = 0, l2 = 0;
      if(ctx.stock_quote(u, b, a2, l2))
        uj["stock"] = {{"bid", b / 1e4}, {"ask", a2 / 1e4}, {"last", l2 / 1e4}, {"position", ctx.stock_position(u)}};
    }
    uj["read"] = {{"call_volume", r.call_volume}, {"put_volume", r.put_volume}, {"call_put_ratio", r.call_put_ratio}, {"put_share", r.put_share},
                  {"ntm_calls", r.ntm_calls}, {"ntm_puts", r.ntm_puts}, {"tag", r.tag}, {"near_call_volume", r.near_call_volume},
                  {"near_put_volume", r.near_put_volume}, {"near_ratio", r.near_ratio}, {"near_tag", r.near_tag},
                  {"top_call", r.has_top_call ? r.top_call.to_compact() : ""}, {"top_put", r.has_top_put ? r.top_put.to_compact() : ""}};
    // The near-the-money chain of the first expiries
    std::set<std::string> exps;
    for(const QuoteUpdate &q : qs) {
      std::int64_t days = days_from_civil(q.contract.expiry) - days_from_civil(today);
      if(days >= 0 && days <= cfg_.max_days) exps.insert(date_text(q.contract.expiry));
    }
    std::vector<std::string> keep(exps.begin(), exps.end());
    if((int)keep.size() > cfg_.chain_expiries) keep.resize(cfg_.chain_expiries);
    std::set<double> strikes;
    for(const QuoteUpdate &q : qs) strikes.insert(q.contract.strike_milli / 1000.0);
    std::vector<double> ks(strikes.begin(), strikes.end());
    std::size_t atm = 0;
    for(std::size_t i = 0; i < ks.size(); i++)
      if(std::fabs(ks[i] - spot) < std::fabs(ks[atm] - spot)) atm = i;
    double lo = ks.empty() ? 0 : ks[atm >= (std::size_t)cfg_.chain_strikes ? atm - cfg_.chain_strikes : 0];
    double hi = ks.empty() ? 0 : ks[std::min(ks.size() - 1, atm + cfg_.chain_strikes)];
    uj["chain"] = J::array();
    for(const QuoteUpdate &q : qs) {
      double k = q.contract.strike_milli / 1000.0;
      std::string e = date_text(q.contract.expiry);
      if(cfg_.far.on) {   // the far chain of this core, not the strikes near the price
        const std::int64_t away = days_from_civil(q.contract.expiry) - days_from_civil(today);
        const bool put = q.contract.right == OptionRight::Put;
        const double otm = (put ? 1 - k / spot : k / spot - 1) * 100;
        if(away < cfg_.far.min_days || away > cfg_.far.max_days || otm < cfg_.far.min_otm_pct || otm > cfg_.far.max_otm_pct ||
           (cfg_.far.right != 'B' && (cfg_.far.right == 'P') != put)) continue;
      } else if(std::find(keep.begin(), keep.end(), e) == keep.end() || k < lo || k > hi) continue;
      J qj = {{"symbol", q.contract.to_compact()}, {"expiry", e}, {"days", days_from_civil(q.contract.expiry) - days_from_civil(today)},
              {"right", q.contract.right == OptionRight::Call ? "C" : "P"}, {"strike", k}, {"bid", q.bid / 1e4}, {"ask", q.ask / 1e4},
              {"open_interest", q.open_interest}, {"volume", q.volume}};
      if(ctx.quote_age_on()) {   // live: how old the quote is; an entry on a stale one is refused
        qj["quote_age_sec"] = std::round(ctx.quote_age_sec(q));
        if(ctx.stale(q)) qj["stale"] = true;
      }
      if(q.bid > 0 && q.ask > 0) {
        double t = pricing::years_to_expiry(ctx.now(), default_contract(q.contract));
        pricing::IvResult iv = pricing::bsm_implied_vol((q.bid + q.ask) / 2e4, pricing::BsmInputs{spot, k, t, 0.04, 0, 0, q.contract.right});
        if(iv.status == pricing::IvStatus::Ok) {
          qj["iv"] = iv.sigma;
          qj["delta"] = pricing::bsm_greeks(pricing::BsmInputs{spot, k, t, 0.04, 0, iv.sigma, q.contract.right}).delta;
        }
      }
      uj["chain"].push_back(qj);
    }
    c["underlyings"].push_back(uj);
  }
  c["recent_decisions"] = J::array();
  for(const J &d : recent_) c["recent_decisions"].push_back(d);
  c["your_playbook"] = playbook_;
  c["your_lessons"] = J::array();
  for(std::size_t i = lessons_.size() > 20 ? lessons_.size() - 20 : 0; i < lessons_.size(); i++) c["your_lessons"].push_back(lessons_[i]);
  {
    J res = {{"latest", J::array()}, {"by_method", J::object()}};
    for(std::size_t i = outcomes_.size() > 20 ? outcomes_.size() - 20 : 0; i < outcomes_.size(); i++) res["latest"].push_back(outcomes_[i]);
    for(const J &o : outcomes_) {
      J &m = res["by_method"][o.value("method", "?").empty() ? "?" : o.value("method", "?")];
      if(m.is_null()) m = {{"trades", 0}, {"wins", 0}, {"losses", 0}, {"pnl_est", 0.0}};
      m["trades"] = m["trades"].get<int>() + 1;
      if(o.value("result", "") == "win") m["wins"] = m["wins"].get<int>() + 1;
      if(o.value("result", "") == "loss") m["losses"] = m["losses"].get<int>() + 1;
      m["pnl_est"] = std::round((m["pnl_est"].get<double>() + o.value("pnl_est", 0.0)) * 100) / 100;
    }
    c["your_results"] = res;
  }
  c["report_card"] = {{"realized", a.realized / 1e4}, {"unrealized", a.unrealized / 1e4}, {"fees", a.fees / 1e4},
                      {"ai_cost_today", cost_today(date_text(today))}, {"runs", runs_}};
  return c;
}

void AiTrader::close_entry(StrategyContext &ctx, Entry &en, const std::string &why) {
  if(en.closed_why.empty()) en.closed_why = why;
  OrderSubmit o;
  std::string left;
  if(!en.stock.empty()) {   // a stock entry: sell the shares (or buy them back), all that is still held
    std::int64_t held = std::llabs(ctx.stock_position(en.stock));
    if(held == 0) {
      en.closing = true;
      en.exit_order = 0;
      return;
    }
    o.stock = en.stock;
    o.intent = reverse_intent(en.stock_intent);
    o.quantity = std::min(held, en.qty);
    o.type = "market";
    o.tag = "ai:" + cfg_.name;
    o.decision = {{"trader", cfg_.name}, {"exit", why}, {"method", en.method}, {"entry_order", std::to_string(en.order_id)},
                  {"entry_net", money_text(en.entry_net)}};
    en.exit_order = ctx.submit(o);
    const Order *x = ctx.order(en.exit_order);
    en.closing = x && x->state != OrderState::Rejected;
    append("decisions.jsonl", J{{"time", eastern_iso(ctx.now())}, {"trader", cfg_.name}, {"exit", why}, {"entry_order", en.order_id},
                                 {"exit_order", en.exit_order}, {"state", x ? to_string(x->state) : "none"}, {"reason", x ? x->reason : ""}}
                                  .dump());
    return;
  }
  // An entry filled only in part (12/22/2026): the rest is cancelled, nothing more is bought once the exit is decided,
  // and the exit is for what was filled, not for what was ordered ("not enough long contracts to close")
  if(!en.restored)
    if(const Order *in = ctx.order(en.order_id)) {
      if(working(in->state)) ctx.cancel(en.order_id);
      if(in->filled > 0) en.qty = std::min(en.qty, in->filled);
    }
  for(const OrderLegSpec &l : en.legs) {
    if(ctx.position(l.contract) == 0) continue;   // already gone (expired, assigned)
    // A long leg with no bid is worth nothing to sell: leave it to expire (its risk is gone)
    const QuoteUpdate *q = ctx.quote(l.contract);
    if(!q || (q->bid <= 0 && q->ask <= 0)) {
      // No quote yet (the host just started, or a poll failed): nothing is known about this leg, so the close waits
      // for a quote and manage() judges it again on the next cycle (12/14/2026: before this a long leg with no quote
      // was "left to expire" and the entry stayed closing with no order, so its stop never ran again)
      if(!en.deferred_logged)
        append("decisions.jsonl", J{{"time", eastern_iso(ctx.now())}, {"trader", cfg_.name}, {"exit", why}, {"entry_order", en.order_id},
                                     {"state", "deferred"}, {"reason", "no quote for " + l.contract.to_compact() + ": retried next cycle"}}
                                      .dump());
      en.deferred_logged = true;
      en.closed_why.clear();
      return;
    }
    if(l.intent == "BTO" && q->bid <= 0) {   // quoted with no bid: worthless to sell, left to expire
      left += (left.empty() ? "" : " ") + l.contract.to_compact();
      continue;
    }
    o.legs.push_back(OrderLegSpec{l.contract, reverse_intent(l.intent), l.ratio});
  }
  if(o.legs.empty()) {
    en.closing = true;
    en.exit_order = 0;
    return;
  }
  if(o.legs.size() == 1 && o.legs[0].ratio == 1) {
    o.contract = o.legs[0].contract;
    o.intent = o.legs[0].intent;
    o.legs.clear();
  } else {
    o.intent = "COMBO";
    o.contract = o.legs.front().contract;
  }
  o.quantity = en.qty;
  if(cfg_.exit_style == "mid_walk") {
    // What is still held (a walked limit may have filled in part before it was replaced)
    std::int64_t held = en.qty;
    for(const OrderLegSpec &l : (o.legs.empty() ? std::vector<OrderLegSpec>{OrderLegSpec{o.contract, o.intent, 1}} : o.legs))
      held = std::min<std::int64_t>(held, std::llabs(ctx.position(l.contract)) / std::max(1, l.ratio));
    if(held > 0) o.quantity = held;
    // exit_style mid_walk (12/14/2026): step 0 a limit at the mid, each step exit_walk_sec later a limit nearer the
    // far side, after exit_walk_steps a market order; the fill simulator fills a limit only when the far side
    // reaches it (a sale when the bid is at or over it)
    Price lim = 0;
    if(en.walk_step < cfg_.exit_walk_steps && walk_limit(ctx, o, en.walk_step, lim)) {
      o.type = "limit";
      o.limit = lim;
      en.walk_at = ctx.now();
      en.walk_step++;
    } else {
      o.type = "market";
      en.walk_step = cfg_.exit_walk_steps + 1;   // the last step: no more walking
    }
  }
  o.tag = "ai:" + cfg_.name;
  o.decision = {{"trader", cfg_.name}, {"exit", why}, {"method", en.method}, {"entry_order", std::to_string(en.order_id)},
                {"entry_net", money_text(en.entry_net)}, {"left_to_expire", left}};
  if(o.type == "limit") o.decision.push_back({"walk_step", std::to_string(en.walk_step)});
  en.exit_order = ctx.submit(o);
  const Order *x = ctx.order(en.exit_order);
  en.closing = x && x->state != OrderState::Rejected;
  if(!en.closing) en.walk_step = 0;
  J rec = {{"time", eastern_iso(ctx.now())}, {"trader", cfg_.name}, {"exit", why}, {"entry_order", en.order_id},
           {"exit_order", en.exit_order}, {"state", x ? to_string(x->state) : "none"}, {"reason", x ? x->reason : ""}};
  if(o.type == "limit") rec["limit"] = static_cast<double>(o.limit) / kPriceScale, rec["walk_step"] = en.walk_step;
  append("decisions.jsonl", rec.dump());
}

bool AiTrader::walk_limit(StrategyContext &ctx, const OrderSubmit &o, int step, Price &limit) const {
  const int n = std::max(1, cfg_.exit_walk_steps);
  const Price tick = 100;   // $0.01
  auto at = [&](Price mid, Price far) { return mid + (far - mid) * step / n; };
  if(o.legs.empty()) {
    const QuoteUpdate *q = ctx.quote(o.contract);
    if(!q || q->bid <= 0 || q->ask <= 0 || q->ask < q->bid) return false;
    bool buy = o.intent == "BTO" || o.intent == "BTC";
    Price mid = (q->bid + q->ask) / 2;
    Price v = at(mid, buy ? q->ask : q->bid);
    limit = buy ? (v + tick - 1) / tick * tick : v / tick * tick;   // a sale rounds down, a buy up: toward the fill
    return limit > 0;
  }
  Price mid = 0, far = 0;   // net per combo, debit > 0
  for(const OrderLegSpec &l : o.legs) {
    const QuoteUpdate *q = ctx.quote(l.contract);
    if(!q || q->bid <= 0 || q->ask <= 0 || q->ask < q->bid) return false;
    bool buy = l.intent == "BTO" || l.intent == "BTC";
    mid += (buy ? 1 : -1) * (q->bid + q->ask) / 2 * l.ratio;
    far += (buy ? 1 : -1) * (buy ? q->ask : q->bid) * l.ratio;
  }
  Price v = at(mid, far);
  limit = v >= 0 ? (v + tick - 1) / tick * tick : -((-v) / tick * tick);   // up toward the far side
  return limit != 0;
}

std::string AiTrader::prompt_text() const {
  if(cfg_.prompt_notes.empty()) return prompt_;
  std::string p = prompt_ + "\n\n## This core's guidance (set by its owner in core.json)\n\n";
  for(const std::string &n : cfg_.prompt_notes) p += "- " + n + "\n";
  return p;
}

// Seconds after midnight ET from which an entry with a leg that expires today is closed: 30 minutes before the close,
// 15:30 (12:30 on an early close). manage() closes from it and run_once() refuses new entries from it.
namespace {
int expiry_close_sec(const Date &d) { return (market_close_minute(d) - 30) * 60; }
}  // namespace

void AiTrader::manage(StrategyContext &ctx) {
  int sod = 0;
  const Date today = utc_to_eastern_date(ctx.now(), &sod);
  // flat_by (12/14/2026): no entry is held past this time of the day (an early close: 15 minutes before it at the
  // latest); before the open nothing is closed
  const bool flat_close = cfg_.flat_by_min >= 0 && sod >= 9 * 3600 + 30 * 60 &&
                          sod >= std::min(cfg_.flat_by_min, market_close_minute(today) - 15) * 60;
  for(Entry &en : entries_) {
    const Order *o = ctx.order(en.order_id);
    if(en.closing) {
      // An exit order that ended unfilled (a DAY order at the close, a leg with no bid): try again
      const Order *x = en.exit_order ? ctx.order(en.exit_order) : nullptr;
      if(x && working(x->state) && en.walk_step > 0 && en.walk_step <= cfg_.exit_walk_steps &&
         ctx.now() - en.walk_at >= static_cast<Timestamp>(cfg_.exit_walk_sec) * kNsPerSecond) {
        // exit_style mid_walk: the limit did not fill in exit_walk_sec; the next step's limit (the last: a market
        // order). A venue that cancels later leaves it working: the next cycle looks again
        ctx.cancel(en.exit_order);
        x = ctx.order(en.exit_order);
        if(x && !working(x->state) && x->filled < x->quantity) {
          en.closing = false;
          std::string why = en.closed_why;
          close_entry(ctx, en, why);
        }
        continue;
      }
      if(x && !working(x->state) && x->state != OrderState::Filled) en.closing = false, en.walk_step = 0;
      else if(!x && en.stock.empty()) {
        // Closing with no order (every held leg was left to expire for want of a bid): once a held long leg has a
        // bid again it can be sold, so the close is judged again instead of waiting forever
        bool bid_back = false;
        for(const OrderLegSpec &l : en.legs) {
          const QuoteUpdate *q = ctx.quote(l.contract);
          if(ctx.position(l.contract) != 0 && q && q->bid > 0) bid_back = true;
        }
        if(bid_back) en.closing = false;
        else continue;
      } else continue;
    }
    int days_left = 9999;
    for(const OrderLegSpec &l : en.legs)
      days_left = std::min<int>(days_left, (int)(days_from_civil(l.contract.expiry) - days_from_civil(today)));
    const bool expiry_close = days_left < 0 || (days_left == 0 && sod >= expiry_close_sec(today));
    if(!en.restored && (!o || o->filled == 0)) {
      // Still waiting to fill at its close time (12/23/2026): cancelled, or it would be bought only to be closed at once
      if(o && working(o->state) && (expiry_close || flat_close)) ctx.cancel(en.order_id);
      continue;
    }
    if(en.entry_net == 0 && o) {
      // The net per share the entry paid (debit > 0) or received (credit < 0)
      Price avg = o->average_price();
      en.entry_net = o->combo() ? avg : (side_of(o->intent) == Side::Buy ? avg : -avg);
    }
    Price value = 0;
    bool marked = true;
    if(!en.stock.empty()) {   // shares: the stock's price (a short entry's value is the negative)
      Price sp = 0;
      marked = ctx.spot(en.stock, sp) && sp > 0;
      value = en.stock_intent == "STO" ? -sp : sp;
    }
    bool quoted = true;   // every option leg marked at a real, fresh two-sided quote (mid), not the model fallback
    std::string old;      // the legs marked at a stale quote
    for(const OrderLegSpec &l : en.legs) {
      Mark m = ctx.mark(l.contract);
      if(m.source == "none") marked = false;
      if(m.source != "mid") quoted = false;
      if(m.source == "stale") old += (old.empty() ? "" : " ") + l.contract.to_compact();
      bool buy = l.intent == "BTO";
      value += (buy ? 1 : -1) * m.price * l.ratio;
    }
    if(!marked) continue;
    if(!en.stock.empty() && ctx.stock_stale(en.stock)) {
      quoted = false;
      old = en.stock;
    }
    // Shown once each way in decisions.jsonl: a held entry whose quotes went stale has no working stop until they return
    if(!old.empty() && !en.stale_logged)
      append("decisions.jsonl", J{{"time", eastern_iso(ctx.now())}, {"trader", cfg_.name}, {"stale", old}, {"entry_order", en.order_id},
                                   {"state", "waiting"}, {"reason", "stale quote: take profit and stop wait for a fresh one"}}.dump());
    else if(old.empty() && quoted && en.stale_logged)
      append("decisions.jsonl", J{{"time", eastern_iso(ctx.now())}, {"trader", cfg_.name}, {"entry_order", en.order_id},
                                   {"state", "resumed"}, {"reason", "fresh quotes again: take profit and stop judged"}}.dump());
    if(!old.empty()) en.stale_logged = true;
    else if(quoted) en.stale_logged = false;
    // The take profit and the stop are judged only on real quotes: a model price (no quote yet after a restart, or a
    // one sided quote) is a guess, 12/14/2026: a 30% vol model price fired stops at the 09:30 start
    if(!quoted && !expiry_close && !flat_close) continue;
    if(quoted) en.deferred_logged = false;
    en.last_value = value;
    en.valued = true;
    if(!en.opened) en.opened = ctx.now();
    // tp_sl_basis mid (12/14/2026): judged from the entry's mid net, so the half spread paid to enter is not counted
    // as a loss toward the stop (nor as a gain needed toward the take profit)
    Price ref = en.entry_net;
    if(cfg_.tp_sl_basis == "mid" && en.entry_mid != 0 && (en.entry_mid > 0) == (en.entry_net > 0)) ref = en.entry_mid;
    double base = std::fabs(static_cast<double>(ref));
    double pnl = static_cast<double>(value - ref);
    // credit_stop_max_ratio (12/14/2026): a credit entry's stop is at most that many times its take profit, so a
    // credit trade's loss is no bigger than its win
    double sl_pct = en.stop_loss_pct;
    if(cfg_.credit_stop_max_ratio > 0 && en.entry_net < 0) sl_pct = std::min(sl_pct, cfg_.credit_stop_max_ratio * en.take_profit_pct);
    // Expiry day: closed from 30 minutes before the close, 15:30 ET (12:30 on an early close: the take profit and
    // stop work all day), so no entry drifts into expiry, exercise or assignment by accident; a 0 or 1 day trade
    // still gets its last day
    if(expiry_close) close_entry(ctx, en, "expiry day close");
    else if(flat_close) close_entry(ctx, en, "flat by " + hhmm_text(cfg_.flat_by_min));
    else if(base > 0 && pnl >= en.take_profit_pct / 100.0 * base) close_entry(ctx, en, "take profit");
    else if(base > 0 && pnl <= -sl_pct / 100.0 * base) close_entry(ctx, en, "stop loss");
  }
  // Entries whose positions are gone (closed, expired, assigned) are done
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                [&](const Entry &en) {
                                  const Order *o = ctx.order(en.order_id);
                                  if(!en.stock.empty() && ctx.stock_position(en.stock) != 0) {
                                    if(en.restored) return false;
                                    if(o && o->filled > 0) return false;
                                  }
                                  if(en.restored) {
                                    for(const OrderLegSpec &l : en.legs)
                                      if(ctx.position(l.contract) != 0) return false;
                                    record_outcome(ctx, en);
                                    return true;
                                  }
                                  if(!o) return true;
                                  if(!working(o->state) && o->filled == 0) return true;
                                  if(o->filled == 0) return false;
                                  for(const OrderLegSpec &l : en.legs)
                                    if(ctx.position(l.contract) != 0) return false;
                                  record_outcome(ctx, en);
                                  return true;
                                }),
                 entries_.end());
}

void AiTrader::restore_entries(StrategyContext &ctx) {
  // Take profit / stop of each entry from the plan that opened it (decisions.jsonl entries with an order_id)
  std::map<std::uint64_t, std::pair<double, double>> tpsl;
  std::map<std::uint64_t, Price> mids;   // tp_sl_basis mid: the entry's mid net when it was submitted
  std::ifstream dl((fs::path(folder_) / "decisions.jsonl").string());
  std::string line;
  while(std::getline(dl, line)) {
    J d = J::parse(line, nullptr, false);
    if(!d.is_object() || !d.contains("entries") || !d["entries"].is_array()) continue;
    for(const J &e : d["entries"])
      if(e.contains("order_id") && e["order_id"].is_number_unsigned()) {
        bool shares = e.contains("stock") && e["stock"].is_string();   // a stock entry's defaults are 20 / 10
        tpsl[e["order_id"].get<std::uint64_t>()] = {e.value("take_profit_pct", shares ? 20.0 : 50.0), e.value("stop_loss_pct", shares ? 10.0 : 50.0)};
        if(e.contains("entry_mid") && e["entry_mid"].is_number())
          mids[e["order_id"].get<std::uint64_t>()] = static_cast<Price>(std::llround(e["entry_mid"].get<double>() * kPriceScale));
      }
  }
  std::map<std::uint64_t, Entry> open;
  std::ifstream jl((fs::path(folder_) / "journal.jsonl").string());
  while(std::getline(jl, line)) {
    J j = J::parse(line, nullptr, false);
    if(!j.is_object() || j.value("event", "") != "fill") continue;
    J d = j.contains("decision") && j["decision"].is_object() ? j["decision"] : J::object();
    if(d.contains("entry_order")) {   // an exit of one of our entries
      std::string eo = d["entry_order"].is_string() ? d["entry_order"].get<std::string>() : d["entry_order"].dump();
      open.erase(std::strtoull(eo.c_str(), nullptr, 10));
      continue;
    }
    if(d.value("trader", "") != cfg_.name) continue;
    std::uint64_t id = j.value("order_id", 0ULL);
    std::int64_t qty = j.value("qty", 0LL);
    if(!id || qty <= 0) continue;
    Entry en;
    en.order_id = id;
    en.qty = qty;
    en.method = d.value("method", "");
    en.restored = true;
    en.opened = j.value("ts", 0LL);
    if(j.value("stock", false)) {   // a stock entry (12/06/2026)
      std::string intent = j.value("intent", "");
      if(intent != "BTO" && intent != "STO") continue;
      en.stock = j.value("symbol", "");
      en.stock_intent = intent;
      double px = j.contains("price") && j["price"].is_number() ? j["price"].get<double>() : 0;
      en.entry_net = static_cast<Price>(std::llround((intent == "BTO" ? px : -px) * kPriceScale));
      if(tpsl.count(id)) {
        en.take_profit_pct = tpsl[id].first;
        en.stop_loss_pct = tpsl[id].second;
      }
      open[id] = en;
      continue;
    }
    auto add_leg = [&](const std::string &sym, const std::string &intent, std::int64_t leg_qty) {
      auto occ = parse_occ(sym);
      if(!occ) return false;
      en.legs.push_back(OrderLegSpec{*occ, intent, static_cast<int>(std::max<std::int64_t>(1, leg_qty / qty))});
      return true;
    };
    bool ok = true;
    if(j.contains("legs") && j["legs"].is_array()) {
      for(const J &l : j["legs"]) ok = ok && add_leg(l.value("symbol", ""), l.value("intent", ""), l.value("qty", qty));
      if(j.contains("net") && j["net"].is_number()) en.entry_net = static_cast<Price>(std::llround(j["net"].get<double>() * kPriceScale));
    } else {
      std::string intent = j.value("intent", "");
      if(intent != "BTO" && intent != "STO") continue;
      ok = add_leg(j.value("symbol", ""), intent, qty);
      double px = j.contains("price") && j["price"].is_number() ? j["price"].get<double>() : 0;
      en.entry_net = static_cast<Price>(std::llround((intent == "BTO" ? px : -px) * kPriceScale));
    }
    if(!ok || en.legs.empty()) continue;
    if(tpsl.count(id)) {
      en.take_profit_pct = tpsl[id].first;
      en.stop_loss_pct = tpsl[id].second;
    }
    if(mids.count(id)) en.entry_mid = mids[id];
    open[id] = en;
  }
  int n = 0;
  for(auto &kv : open) {
    bool held = !kv.second.stock.empty() && ctx.stock_position(kv.second.stock) != 0;
    for(const OrderLegSpec &l : kv.second.legs)
      if(ctx.position(l.contract) != 0) held = true;
    bool known = false;
    for(const Entry &e : entries_)
      if(e.order_id == kv.first) known = true;
    if(held && !known) {
      entries_.push_back(kv.second);
      n++;
    }
  }
  if(n) append("runs.log", eastern_iso(ctx.now()) + " restored " + std::to_string(n) + " open entries from the journal (take profit / stop management resumes)");
}

// ---- the premium budget (12/23/2026) ----

// Every option purchase in the journal: the budget's memory across restarts
void AiTrader::load_premium() {
  std::ifstream in((fs::path(folder_) / "journal.jsonl").string());
  std::string line;
  while(std::getline(in, line)) {
    if(line.find("\"event\": \"fill\"") == std::string::npos) continue;
    const J j = J::parse(line, nullptr, false);
    if(!j.is_object() || j.value("event", "") != "fill" || j.value("stock", false) || j.value("intent", "") != "BTO") continue;
    if(!j.contains("price") || !j["price"].is_number()) continue;
    auto &p = paid_[j.value("order_id", 0ULL)];
    if(!p.first) p.first = j.value("ts", 0LL);
    p.second += static_cast<Price>(std::llround(j["price"].get<double>() * kPriceScale)) * 100 * j.value("qty", 0LL);
    if(j.contains("fee") && j["fee"].is_number()) p.second += static_cast<Price>(std::llround(j["fee"].get<double>() * kPriceScale));
  }
}

AiTrader::Premium AiTrader::premium(StrategyContext &ctx) {
  Premium out;
  if(!session_) return out;
  for(const auto &kv : session_->orders()) {
    const Order &o = kv.second;
    if(o.is_stock() || o.combo() || o.intent != Intent::BTO) continue;
    if(o.filled > 0) {
      auto &p = paid_[kv.first];
      if(!p.first) p.first = ctx.now();
      p.second = std::max(p.second, o.filled_value * 100 + o.fees);
    }
    if(working(o.state)) {   // not filled yet: its whole cost is spoken for, in this period too
      const QuoteUpdate *q = ctx.quote(o.contract);
      const Price px = o.limit > 0 ? o.limit : q ? q->ask : 0;
      const Price rest = px * 100 * o.remaining() + session_->config().fees.fill_fee(o.remaining(), o.filled == 0);
      out.period += rest;
      out.open += rest;
      out.last_buy = ctx.now();
      if(o.filled == 0) out.buys++;
    }
  }
  const int months = std::max(1, cfg_.limits.premium_period_months);
  auto block = [&](Timestamp t) {
    const Date d = utc_to_eastern_date(t);
    return d.year * 12 + (d.month - 1) / months * months;
  };
  for(const auto &kv : paid_) {
    if(block(kv.second.first) == block(ctx.now())) out.period += kv.second.second;
    out.buys++;
    out.last_buy = std::max(out.last_buy, kv.second.first);
  }
  for(const PositionView &p : session_->positions())
    if(p.qty > 0 && p.instrument.rfind("O:", 0) == 0) out.open += std::max<Price>(0, p.basis);
  return out;
}

std::string AiTrader::premium_refusal(StrategyContext &ctx, const OrderSubmit &o) {
  const RiskLimits &l = cfg_.limits;
  const bool budget = l.max_period_premium > 0 || l.max_open_premium > 0;
  if(!budget && !l.long_options_only) return "";
  if(!o.stock.empty() || !o.legs.empty() || o.intent == "STO" || o.intent == "BTC")
    return std::string("risk: ") + (l.long_options_only ? "long_options_only" : "a premium budget") + ": only single options are bought and sold";
  if(!budget || o.intent != "BTO") return "";
  const QuoteUpdate *q = ctx.quote(o.contract);
  const Price px = o.type == "limit" ? o.limit : q ? q->ask : 0;
  if(px <= 0) return "risk: no price to hold against the premium budget";
  const Price cost = px * 100 * o.quantity + session_->config().fees.fill_fee(o.quantity, true);
  const Premium p = premium(ctx);
  if(l.max_period_premium > 0 && p.period + cost > l.max_period_premium)
    return "risk: max_period_premium: " + money_text(p.period + cost) + " > " + money_text(l.max_period_premium) + " (paid in this period: " + money_text(p.period) + ")";
  if(l.max_open_premium > 0 && p.open + cost > l.max_open_premium)
    return "risk: max_open_premium: " + money_text(p.open + cost) + " > " + money_text(l.max_open_premium);
  return "";
}

void AiTrader::run_once(StrategyContext &ctx) {
  std::string why;
  std::string now = eastern_iso(ctx.now());
  if(killed(&why)) {
    append("runs.log", now + " skipped: killed (" + why + ")");
    return;
  }
  double spent = cost_today(now.substr(0, 10));
  if(cfg_.max_cost_usd_per_day > 0 && spent >= cfg_.max_cost_usd_per_day) {
    append("runs.log", now + " skipped: AI cost today " + std::to_string(spent) + " reached the cap");
    return;
  }
  runs_++;
  std::string ctx_file = (fs::path(folder_) / "context" / ("run_" + std::to_string(runs_) + ".json")).string();
  std::string dec_file = (fs::path(folder_) / "context" / ("run_" + std::to_string(runs_) + "_decision.json")).string();
  J context = build_context(ctx);
  context["decision_file"] = dec_file;
  std::ofstream(ctx_file) << context.dump(1);
  const Timestamp asked = ctx.now();   // the quotes the plan is made on
  ModelReply reply = model_->decide(prompt_text(), ctx_file, dec_file, (fs::path(folder_) / "context").string());
  // A live model run takes seconds to minutes: the clock moves on with it, so the quotes held are as old as they are.
  // An order then waits in the session for the next poll instead of filling on a price from before the run
  ctx.wall_now();
  append("runs.log", now + " run " + std::to_string(runs_) + " " + cfg_.model.backend + ": " + (reply.ok ? "ok" : reply.why) + "\n" + reply.log);
  if(reply.cost_usd > 0 || (cfg_.model.backend != "stub" && cfg_.model.backend != "rules"))
    append("costs.jsonl", J{{"time", now}, {"run", runs_}, {"backend", cfg_.model.backend}, {"model", cfg_.model.model}, {"cost_usd", reply.cost_usd}}.dump());
  J rec = {{"time", now}, {"trader", cfg_.name}, {"run", runs_}, {"backend", cfg_.model.backend}, {"model", cfg_.model.model},
           {"context_file", ctx_file}, {"cost_usd", reply.cost_usd}};
  J plan = reply.ok ? J::parse(reply.decision, nullptr, false) : J();
  if(!reply.ok || !plan.is_object()) {
    rec["ok"] = false;
    rec["why"] = reply.ok ? "the decision is not a JSON object" : reply.why;
    append("decisions.jsonl", rec.dump());
    return;
  }
  rec["ok"] = true;
  rec["plan_reason"] = plan.value("reason", "");
  rec["entries"] = J::array();
  // The trader's own watch list (ai_policy): the underlyings it follows from now on; the live poller follows them
  // within seconds, so entries on a new name can go from the next run
  if(cfg_.ai_policy) {
    J wl = plan.contains("underlyings") ? plan["underlyings"]
           : (plan.contains("policy") && plan["policy"].is_object() && plan["policy"].contains("underlyings") ? plan["policy"]["underlyings"] : J());
    if(!wl.is_null()) {
      std::string bad;
      std::vector<std::string> before = cfg_.underlyings;
      if(apply_watchlist(wl, &bad)) {
        rec["underlyings"] = cfg_.underlyings;
        if(before != cfg_.underlyings && !(plan.contains("policy") && plan["policy"].is_object())) {
          // Saved with the policy, so a restart keeps it
          J pol = J::parse(read_text((fs::path(folder_) / "policy.json").string()), nullptr, false);
          if(!pol.is_object()) pol = J::object();
          pol["underlyings"] = cfg_.underlyings;
          pol["time"] = now;
          std::ofstream((fs::path(folder_) / "policy.json").string()) << pol.dump(1);
        }
      } else {
        rec["underlyings"] = "refused: " + bad;
      }
    }
  }
  // The trader's own risk policy first: it is the gate for this plan's entries
  if(cfg_.ai_policy && plan.contains("policy")) {
    std::string bad;
    J pol = plan["policy"];
    if(apply_policy(pol, &bad)) {
      const RiskLimits &l = cfg_.limits;
      J saved = {{"time", now}, {"run", runs_},
                 {"limits", {{"max_contracts_per_order", l.max_contracts_per_order}, {"max_open_contracts", l.max_open_contracts},
                             {"max_daily_loss", l.max_daily_loss / 1e4}, {"max_margin_pct", l.max_margin_pct},
                             {"min_open_interest", l.min_open_interest}, {"min_volume", l.min_volume},
                             {"allow_unknown_liquidity", l.allow_unknown_liquidity}, {"max_shares_per_order", l.max_shares_per_order},
                             {"max_stock_pct", l.max_stock_pct}, {"allow_short_stock", l.allow_short_stock}}}};
      if(pol.is_object() && pol.contains("notes") && pol["notes"].is_string()) saved["notes"] = pol["notes"].get<std::string>().substr(0, 2000);
      saved["underlyings"] = cfg_.underlyings;
      std::ofstream((fs::path(folder_) / "policy.json").string()) << saved.dump(1);
      append("policy.jsonl", saved.dump());
      rec["policy"] = "updated";
    } else {
      rec["policy"] = "refused: " + bad;
    }
  }
  // The spot and the read of each underlying, for the decision records
  std::map<std::string, J> reads;
  for(const J &u : context["underlyings"]) reads[u.value("symbol", "")] = u;
  // last_entry (12/14/2026): no new entries from this time of the day (exits and the plan's exits still run)
  int sod_now = 0;
  const Date et_now = utc_to_eastern_date(ctx.now(), &sod_now);
  const bool late = cfg_.last_entry_min >= 0 && sod_now >= cfg_.last_entry_min * 60;
  if(plan.contains("entries") && plan["entries"].is_array())
    for(const J &e : plan["entries"]) {
      J out = e;
      OrderSubmit o;
      std::string bad;
      if(e.contains("stock") && e["stock"].is_string()) {   // shares (12/06/2026): {"stock": "NVDA", "intent": "BUY", "qty": 100}
        std::string t = e["stock"].get<std::string>();
        for(char &ch : t) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        std::string in = e.value("intent", "BUY");
        for(char &ch : in) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        in = in == "BUY" ? "BTO" : in == "SELL" ? "STC" : in == "SHORT" ? "STO" : in == "COVER" ? "BTC" : in;
        if(!valid_ticker(t)) bad = "bad stock ticker " + t;
        else if(in != "BTO" && in != "STC" && in != "STO" && in != "BTC") bad = "stock intent must be BUY, SELL, SHORT or COVER";
        o.stock = t;
        o.intent = in;
        o.quantity = e.value("qty", 1LL);
        if(bad.empty()) {
          if(e.contains("limit") && !e["limit"].is_null()) {
            o.type = "limit";
            o.limit = money_of(e, "limit", 0);
          } else {
            o.type = "market";
          }
          o.tag = "ai:" + cfg_.name;
          std::string reason = e.value("reason", "");
          const J &u = reads.count(t) ? reads[t] : J::object();
          o.decision = {{"trader", cfg_.name},
                        {"backend", cfg_.model.backend},
                        {"model", cfg_.model.model},
                        {"run", std::to_string(runs_)},
                        {"method", method_of(reason)},
                        {"reason", reason},
                        {"spot", u.contains("spot") ? u["spot"].dump() : ""},
                        {"context_file", ctx_file}};
          bad = risk_check(cfg_.limits, o, *session_, day_);
          if(bad.empty()) bad = premium_refusal(ctx, o);
          if(!bad.empty()) bad = "risk: " + bad;
          if(bad.empty() && late && (in == "BTO" || in == "STO")) bad = "no new entries from " + hhmm_text(cfg_.last_entry_min) + " (last_entry)";
          if(bad.empty() && (in == "BTO" || in == "STO") && ctx.stock_stale(t)) bad = "stale quote " + t;
          if(bad.empty() && (in == "BTO" || in == "STO") && draining_) bad = "the core is draining: no new entries";
        }
        if(!bad.empty()) {
          out["status"] = "refused";
          out["why"] = bad;
        } else {
          std::uint64_t id = ctx.submit(o);
          const Order *ord = ctx.order(id);
          out["order_id"] = id;
          out["status"] = ord ? to_string(ord->state) : "none";
          if(ord && ord->state == OrderState::Rejected) out["why"] = ord->reason;
          else if(in == "BTO" || in == "STO") {   // an opening order is an entry: take profit / stop managed
            Entry en;
            en.stock = t;
            en.stock_intent = in;
            en.qty = o.quantity;
            en.take_profit_pct = e.value("take_profit_pct", 20.0);
            en.stop_loss_pct = e.value("stop_loss_pct", 10.0);
            en.order_id = id;
            en.method = method_of(e.value("reason", ""));
            entries_.push_back(en);
          }
        }
        rec["entries"].push_back(out);
        continue;
      }
      if(e.contains("legs") && e["legs"].is_array())
        for(const J &l : e["legs"]) {
          auto occ = parse_occ(l.value("symbol", ""));
          if(!occ) {
            bad = "bad leg symbol " + l.value("symbol", "");
            break;
          }
          o.legs.push_back(OrderLegSpec{*occ, l.value("intent", ""), l.value("ratio", 1)});
        }
      if(bad.empty() && o.legs.empty()) bad = "an entry needs legs";
      o.quantity = e.value("qty", 1LL);
      if(bad.empty()) {
        if(o.legs.size() == 1 && o.legs[0].ratio == 1) {
          o.contract = o.legs[0].contract;
          o.intent = o.legs[0].intent;
          o.legs.clear();
        } else {
          o.intent = "COMBO";
          o.contract = o.legs.front().contract;
        }
        if(e.contains("limit") && !e["limit"].is_null()) {
          o.type = "limit";
          o.limit = money_of(e, "limit", 0);
        } else {
          o.type = "market";
        }
        o.tag = "ai:" + cfg_.name;
        std::string reason = e.value("reason", "");
        std::string und = default_contract(o.contract).underlying;
        const J &u = reads.count(und) ? reads[und] : J::object();
        o.decision = {{"trader", cfg_.name},
                      {"backend", cfg_.model.backend},
                      {"model", cfg_.model.model},
                      {"run", std::to_string(runs_)},
                      {"method", method_of(reason)},
                      {"reason", reason},
                      {"spot", u.contains("spot") ? u["spot"].dump() : ""},
                      {"read_tag", u.contains("read") ? u["read"].value("tag", "") : ""},
                      {"call_put_ratio", u.contains("read") ? u["read"]["call_put_ratio"].dump() : ""},
                      {"near_tag", u.contains("read") ? u["read"].value("near_tag", "") : ""},
                      {"context_file", ctx_file}};
        bad = risk_check(cfg_.limits, o, *session_, day_);
        if(bad.empty()) bad = premium_refusal(ctx, o);
        if(!bad.empty()) bad = "risk: " + bad;
        if(bad.empty() && late) bad = "no new entries from " + hhmm_text(cfg_.last_entry_min) + " (last_entry)";
        if(bad.empty() && draining_) bad = "the core is draining: no new entries";
        for(const OrderLegSpec &l : o.legs.empty() ? std::vector<OrderLegSpec>{OrderLegSpec{o.contract, o.intent, 1}} : o.legs) {
          if(!bad.empty() || (l.intent != "BTO" && l.intent != "STO")) continue;
          // manage() would close it at once ("expiry day close"): the spread and two fees for nothing (12/22/2026)
          const auto days = days_from_civil(l.contract.expiry) - days_from_civil(et_now);
          if(days < 0) bad = "expired: " + l.contract.to_compact();
          else if(days == 0 && sod_now >= expiry_close_sec(et_now))
            bad = l.contract.to_compact() + " expires today, after the expiry close time (" + hhmm_text(expiry_close_sec(et_now) / 60) + ")";
          const QuoteUpdate *q = ctx.quote(l.contract);
          if(bad.empty() && q && ctx.stale_at(*q, asked))
            bad = "stale quote " + l.contract.to_compact() + " " + std::to_string(static_cast<long>((asked - q->ts) / kNsPerSecond)) + "s";
        }
      }
      if(!bad.empty()) {
        out["status"] = "refused";
        out["why"] = bad;
      } else {
        std::uint64_t id = ctx.submit(o);
        const Order *ord = ctx.order(id);
        out["order_id"] = id;
        out["status"] = ord ? to_string(ord->state) : "none";
        if(ord && ord->state == OrderState::Rejected) out["why"] = ord->reason;
        else {
          Entry en;
          en.legs = o.legs.empty() ? std::vector<OrderLegSpec>{OrderLegSpec{o.contract, o.intent, 1}} : o.legs;
          // The legs' mid net now (debit > 0), for tp_sl_basis mid; kept in the decision so a restart has it
          Price mid = 0;
          bool two_sided = true;
          for(const OrderLegSpec &l : en.legs) {
            const QuoteUpdate *q = ctx.quote(l.contract);
            if(!q || q->bid <= 0 || q->ask <= 0 || ctx.stale(*q)) two_sided = false;
            else mid += (l.intent == "BTO" || l.intent == "BTC" ? 1 : -1) * (q->bid + q->ask) / 2 * l.ratio;
          }
          if(two_sided && mid != 0) {
            en.entry_mid = mid;
            out["entry_mid"] = static_cast<double>(mid) / kPriceScale;
          }
          en.qty = o.quantity;
          en.take_profit_pct = e.value("take_profit_pct", 50.0);
          en.stop_loss_pct = e.value("stop_loss_pct", 50.0);
          en.order_id = id;
          en.method = method_of(e.value("reason", ""));
          entries_.push_back(en);
        }
      }
      rec["entries"].push_back(out);
    }
  if(plan.contains("exits") && plan["exits"].is_array())
    for(const J &x : plan["exits"]) {
      std::string inst = x.value("instrument", x.value("symbol", ""));
      if(inst.rfind("O:", 0) == 0) inst = inst.substr(2);
      std::string tk = inst.rfind("S:", 0) == 0 ? inst.substr(2) : inst;
      for(Entry &en : entries_)
        if(!en.closing && !en.stock.empty() && en.stock == tk) close_entry(ctx, en, "plan exit: " + x.value("reason", ""));
      for(Entry &en : entries_)
        for(const OrderLegSpec &l : en.legs)
          if(!en.closing && l.contract.to_compact() == inst) close_entry(ctx, en, "plan exit: " + x.value("reason", ""));
    }
  if(plan.contains("playbook") && plan["playbook"].is_string()) {
    playbook_ = plan["playbook"].get<std::string>().substr(0, 4000);
    std::ofstream((fs::path(folder_) / "playbook.md").string()) << playbook_;
  }
  if(plan.contains("lessons") && plan["lessons"].is_array())
    for(const J &l : plan["lessons"]) {
      std::string t = l.is_string() ? l.get<std::string>() : l.value("text", "");
      if(t.empty()) continue;
      lessons_.push_back(t);
      append("lessons.jsonl", J{{"time", now}, {"text", t}}.dump());
    }
  append("decisions.jsonl", rec.dump());
  J brief = {{"time", now}, {"reason", rec["plan_reason"]}, {"entries", J::array()}};
  for(const J &e : rec["entries"]) brief["entries"].push_back({{"reason", e.value("reason", "")}, {"status", e.value("status", "")}, {"why", e.value("why", "")}});
  recent_.push_back(brief);
  if(recent_.size() > 5) recent_.erase(recent_.begin());
}

std::string default_options_prompt() {
  return "You are an AI options trader with a virtual account. Read the context file (JSON) and write one options_plan/1 "
         "JSON decision: {\"schema\": \"options_plan/1\", \"entries\": [{\"legs\": [{\"symbol\": \"OCC\", \"intent\": \"BTO|STO|BTC|STC\", "
         "\"ratio\": 1}], \"qty\": 1, \"limit\": null, \"take_profit_pct\": 50, \"stop_loss_pct\": 50, \"reason\": \"[method] ...\"}], "
         "\"exits\": [], \"playbook\": \"...\", \"lessons\": [], \"reason\": \"...\"}. Short legs must be covered (defined risk).";
}

}  // namespace ooa
