// ----------------------------------------------------------- //
// C++ Source Code File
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
// Unusual options activity (see options_activity.h).
// ----------------------------------------------------------- //
#include "options_activity.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <vector>

#include "calendar.h"

namespace fs = std::filesystem;
using J = nlohmann::json;

namespace ooa {

void ActivityTracker::observe(const MarketRecord &r) {
  std::lock_guard<std::mutex> g(mu_);
  if(r.ts != day_of_ts_) {   // a poll's records share its time: the day is worked out once a poll
    day_of_ts_ = r.ts;
    day_of_ = date_text(utc_to_eastern_date(r.ts));
  }
  const std::string &day = day_of_;
  if(day != day_) {   // a new trading day: volumes start again
    day_ = day;
    by_ticker_.clear();
    spot_.clear();
  }
  last_record_ = std::max(last_record_, r.ts);
  if(r.kind == MarketRecord::Kind::Underlying) {
    if(r.last > 0) spot_[r.underlying] = r.last / 1e4;
    return;
  }
  Contract &c = by_ticker_[r.underlying][r.contract.to_compact()];
  c.last = r;
  if(r.volume >= 0) {
    c.volume_history.push_back({r.ts, r.volume});
    while(!c.volume_history.empty() && r.ts - c.volume_history.front().first > 600 * kNsPerSecond) c.volume_history.pop_front();
  }
}

J ActivityTracker::snapshot(Timestamp now) {
  std::lock_guard<std::mutex> g(mu_);
  J all = J::object();
  Date today = utc_to_eastern_date(now);
  for(auto &tk : by_ticker_) {
    const std::string &sym = tk.first;
    double spot = spot_.count(sym) ? spot_[sym] : 0;
    std::vector<std::int64_t> vols;
    for(auto &kv : tk.second)
      if(kv.second.last.volume > 0) vols.push_back(kv.second.last.volume);
    std::sort(vols.begin(), vols.end());
    std::int64_t median = vols.empty() ? 0 : vols[vols.size() / 2];
    std::int64_t cv = 0, pv = 0, near_c = 0, near_p = 0, otm_c = 0, otm_p = 0;
    std::int64_t un_call = 0, un_call_ask = 0, un_put = 0, un_put_ask = 0, otm_c_ask = 0, over_oi = 0;
    J unusual = J::array();
    for(auto &kv : tk.second) {
      const MarketRecord &r = kv.second.last;
      std::int64_t v = std::max<std::int64_t>(r.volume, 0);
      bool call = r.contract.right == OptionRight::Call;
      double k = r.contract.strike_milli / 1000.0;
      int days = static_cast<int>(days_from_civil(r.contract.expiry) - days_from_civil(today));
      bool otm = spot > 0 && (call ? k > spot : k < spot);
      (call ? cv : pv) += v;
      if(days <= 7) (call ? near_c : near_p) += v;
      if(otm) (call ? otm_c : otm_p) += v;
      if(call && otm && r.aggressor == 'B') otm_c_ask += v;
      // The volume of the last 5 minutes
      std::int64_t burst = 0;
      for(const auto &h : kv.second.volume_history)
        if(r.ts - h.first <= 300 * kNsPerSecond) {
          burst = v - h.second;
          break;
        }
      std::vector<std::string> why;
      if(v >= 100 && r.open_interest > 0 && v > r.open_interest) why.push_back("volume_over_open_interest");
      if(v >= 500 && median > 0 && v >= 5 * median) why.push_back("heavy_volume");
      if(v >= 100 && burst >= 200) why.push_back("burst");
      if(why.empty()) continue;
      if(std::find(why.begin(), why.end(), "volume_over_open_interest") != why.end()) over_oi++;
      if(call) {
        un_call += v;
        if(r.aggressor == 'B') un_call_ask += v;
      } else {
        un_put += v;
        if(r.aggressor == 'B') un_put_ask += v;
      }
      J u = {{"contract", kv.first}, {"right", call ? "C" : "P"}, {"strike", k}, {"expiry", date_text(r.contract.expiry)},
             {"days", days}, {"volume", v}, {"volume_5m", burst}, {"open_interest", r.open_interest},
             {"last", r.last / 1e4}, {"last_size", r.last_size}, {"bid", r.bid / 1e4}, {"ask", r.ask / 1e4},
             {"side", r.aggressor == 'B' ? "at_ask" : r.aggressor == 'S' ? "at_bid" : r.aggressor == 'M' ? "between" : "unknown"},
             {"why", why}};
      if(spot > 0) u["moneyness_pct"] = std::round((k / spot - 1) * 1000) / 10;
      unusual.push_back(u);
    }
    std::sort(unusual.begin(), unusual.end(), [](const J &a, const J &b) { return a["volume"].get<std::int64_t>() > b["volume"].get<std::int64_t>(); });
    if(unusual.size() > 25) unusual.erase(unusual.begin() + 25, unusual.end());
    J flags = J::array();
    if(cv >= 500 && cv >= 3 * std::max<std::int64_t>(pv, 1)) flags.push_back("heavy_call_volume");
    if(pv >= 500 && pv >= 3 * std::max<std::int64_t>(cv, 1)) flags.push_back("heavy_put_volume");
    if(un_call >= 500 && 2 * un_call_ask > un_call) flags.push_back("call_buying_at_ask");
    if(un_put >= 500 && 2 * un_put_ask > un_put) flags.push_back("put_buying_at_ask");
    if(cv >= 500 && 10 * otm_c >= 6 * cv && 2 * otm_c_ask > otm_c) flags.push_back("otm_call_buying");
    if(near_c >= 300 && near_c >= 3 * std::max<std::int64_t>(near_p, 1)) flags.push_back("near_expiry_calls");
    if(near_p >= 300 && near_p >= 3 * std::max<std::int64_t>(near_c, 1)) flags.push_back("near_expiry_puts");
    if(over_oi > 0) flags.push_back("volume_over_open_interest");
    all[sym] = {{"ticker", sym}, {"spot", spot}, {"call_volume", cv}, {"put_volume", pv},
                {"call_put_ratio", pv > 0 ? std::round(100.0 * cv / pv) / 100 : (cv > 0 ? 99.0 : 0.0)},
                {"near_call_volume", near_c}, {"near_put_volume", near_p}, {"otm_call_volume", otm_c}, {"otm_put_volume", otm_p},
                {"unusual_call_volume", un_call}, {"unusual_call_at_ask", un_call_ask}, {"unusual_put_volume", un_put},
                {"unusual_put_at_ask", un_put_ask}, {"unusual_contracts", unusual.size()}, {"flags", flags}, {"unusual", unusual}};
  }
  return all;
}

bool ActivityTracker::write(const std::string &dir, Timestamp now) {
  {
    std::lock_guard<std::mutex> g(mu_);
    if(last_record_ <= last_written_) return false;
    last_written_ = last_record_;
  }
  J all = snapshot(now);
  std::error_code ec;
  std::string day = date_text(utc_to_eastern_date(now));
  fs::path ddir = fs::path(dir) / "activity" / day;
  fs::create_directories(ddir, ec);
  auto put = [&](const fs::path &dest, const std::string &text) {
    fs::path tmp = dest;
    tmp += ".tmp" + std::to_string(::getpid());
    {
      std::ofstream o(tmp.string());
      o << text;
      if(!o) return;
    }
    fs::rename(tmp, dest, ec);
    if(ec) fs::remove(tmp, ec);
  };
  std::int64_t epoch = now / kNsPerSecond;
  std::vector<std::pair<std::size_t, std::string>> order;
  J latest = {{"schema", "ooa_options_activity_latest/1"}, {"day", day}, {"epoch", epoch}, {"time", eastern_iso(now)},
              {"notice", "Rules based reads of public option quotes, not advice"}, {"tickers", J::array()}};
  for(auto it = all.begin(); it != all.end(); ++it) {
    J doc = it.value();
    doc["schema"] = "ooa_options_activity/1";
    doc["epoch"] = epoch;
    doc["time"] = eastern_iso(now);
    put(ddir / (it.key() + ".json"), doc.dump(1));
    order.push_back({doc["flags"].size() * 1000 + doc["unusual_contracts"].get<std::size_t>(), it.key()});
  }
  std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
  for(const auto &o : order) {
    J s = all[o.second];
    s.erase("unusual");
    latest["tickers"].push_back(s);
  }
  put(fs::path(dir) / "activity_latest.json", latest.dump(1));
  return true;
}

}  // namespace ooa
