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
// The live quote recorder (see quote_recorder.h).
// ----------------------------------------------------------- //
#include "quote_recorder.h"

#include <sys/statvfs.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

#include "calendar.h"

namespace fs = std::filesystem;

namespace ooa {

QuoteRecorder::QuoteRecorder(RecorderConfig cfg) : cfg_(std::move(cfg)) {}
QuoteRecorder::~QuoteRecorder() {
  if(store_) store_->close();
}

void QuoteRecorder::observe(const MarketRecord &r) {
  std::lock_guard<std::mutex> g(mu_);
  last_seen_ = std::max(last_seen_, r.ts);
  if(r.kind == MarketRecord::Kind::Underlying) {
    latest_["=" + r.underlying] = r;
    if(r.last > 0) spot_[r.underlying] = r.last / 1e4;
  } else {
    latest_[r.contract.to_compact()] = r;
  }
}

bool QuoteRecorder::open_day(const std::string &day) {
  // Opened for each sample and closed after it, so the day's files are complete on disk between samples (a replay
  // or a backup can read them at any time)
  if(store_) store_->close();
  store_.reset(new ChainStore());
  std::string err;
  if(!store_->open((fs::path(cfg_.dir) / day).string(), true, &err)) {
    note_ = "cannot open the day store: " + err;
    store_.reset();
    return false;
  }
  if(day != day_) {
    day_ = day;
    prune(day);
  }
  return true;
}

void QuoteRecorder::prune(const std::string &today) {
  Date d;
  if(!parse_date(today, d)) return;
  std::string oldest = date_text(add_days(d, -cfg_.keep_days));
  std::error_code ec;
  for(const auto &e : fs::directory_iterator(cfg_.dir, ec)) {
    std::string n = e.path().filename().string();
    if(e.is_directory() && n.size() == 10 && n[4] == '-' && n[7] == '-' && n < oldest) fs::remove_all(e.path(), ec);
  }
}

int QuoteRecorder::flush(Timestamp now, const std::set<std::string> &held) {
  std::vector<MarketRecord> rows;
  {
    std::lock_guard<std::mutex> g(mu_);
    if(last_flush_ && now - last_flush_ < static_cast<Timestamp>(cfg_.every_sec) * kNsPerSecond) return 0;
    if(last_seen_ <= flushed_seen_) return 0;   // nothing new since the last sample
    last_flush_ = now;
    flushed_seen_ = last_seen_;
    Date today = utc_to_eastern_date(now);
    // Per underlying: its expirations in order and its strikes, to keep the near-the-money window
    std::map<std::string, std::set<std::string>> expiries;   // ticker -> expiry dates (YYYY-MM-DD)
    std::map<std::string, std::set<double>> strikes;
    for(const auto &kv : latest_) {
      const MarketRecord &r = kv.second;
      if(r.kind != MarketRecord::Kind::Option) continue;
      int days = static_cast<int>(days_from_civil(r.contract.expiry) - days_from_civil(today));
      if(days < 0 || days > cfg_.max_days) continue;
      expiries[r.underlying].insert(date_text(r.contract.expiry));
      strikes[r.underlying].insert(r.contract.strike_milli / 1000.0);
    }
    std::map<std::string, std::set<std::string>> keep_exp;
    std::map<std::string, std::pair<double, double>> keep_k;
    for(auto &e : expiries) {
      int n = 0;
      for(const auto &x : e.second)
        if(n++ < cfg_.expiries) keep_exp[e.first].insert(x);
      double spot = spot_.count(e.first) ? spot_[e.first] : 0;
      std::vector<double> ks(strikes[e.first].begin(), strikes[e.first].end());
      if(ks.empty() || spot <= 0) continue;
      std::size_t atm = 0;
      for(std::size_t i = 0; i < ks.size(); i++)
        if(std::fabs(ks[i] - spot) < std::fabs(ks[atm] - spot)) atm = i;
      std::size_t lo = atm >= static_cast<std::size_t>(cfg_.strikes_each_side) ? atm - cfg_.strikes_each_side : 0;
      std::size_t hi = std::min(ks.size() - 1, atm + cfg_.strikes_each_side);
      keep_k[e.first] = {ks[lo], ks[hi]};
    }
    Timestamp minute = (now / (60 * kNsPerSecond)) * 60 * kNsPerSecond;   // the sample's time: the minute
    for(const auto &kv : latest_) {
      MarketRecord r = kv.second;
      bool keep = false;
      if(r.kind == MarketRecord::Kind::Underlying) {
        keep = true;
      } else if(held.count(kv.first)) {
        keep = true;
      } else {
        auto ke = keep_exp.find(r.underlying);
        auto kk = keep_k.find(r.underlying);
        double k = r.contract.strike_milli / 1000.0;
        keep = ke != keep_exp.end() && kk != keep_k.end() && ke->second.count(date_text(r.contract.expiry)) &&
               k >= kk->second.first && k <= kk->second.second;
      }
      if(!keep) continue;
      r.ts = minute;
      rows.push_back(r);
    }
  }
  if(rows.empty()) return 0;
  // The disk guard
  struct statvfs sv{};
  std::error_code ec;
  fs::create_directories(cfg_.dir, ec);
  if(::statvfs(cfg_.dir.c_str(), &sv) == 0) {
    double free_gb = static_cast<double>(sv.f_bavail) * sv.f_frsize / 1e9;
    if(free_gb < cfg_.min_free_gb) {
      note_ = "disk guard: " + std::to_string(static_cast<int>(free_gb)) + " GB free, under " +
              std::to_string(static_cast<int>(cfg_.min_free_gb)) + " GB: not recording";
      return 0;
    }
  }
  if(!open_day(date_text(utc_to_eastern_date(now)))) return 0;
  int n = 0;
  for(const MarketRecord &r : rows)
    if(store_->put(r)) n++;
  store_->close();
  store_.reset();
  rows_ += n;
  note_.clear();
  return n;
}

}  // namespace ooa
