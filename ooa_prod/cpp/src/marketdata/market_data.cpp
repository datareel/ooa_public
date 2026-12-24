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
// Market data sources (see market_data.h).
// ----------------------------------------------------------- //
#include "market_data.h"

#include <algorithm>
#include <cmath>
#include <sstream>

#include "bsm.h"
#include "calendar.h"
#include "inputs.h"
#include "json_writer.h"

namespace ooa {

QuoteUpdate MarketRecord::quote() const {
  QuoteUpdate q;
  q.contract = contract;
  q.bid = bid;
  q.ask = ask;
  q.bid_size = bid_size;
  q.ask_size = ask_size;
  q.last = last;
  q.volume = volume;
  q.open_interest = open_interest;
  q.ts = quote_ts > 0 ? quote_ts : ts;
  return q;
}

UnderlyingQuote MarketRecord::underlying_quote() const {
  return UnderlyingQuote{underlying, last, bid, ask, quote_ts > 0 ? quote_ts : ts, poll};
}

const char *csv_header() { return "time,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest"; }

namespace {
std::string opt_int(std::int64_t v) { return v < 0 ? std::string() : std::to_string(v); }

std::vector<std::string> split(const std::string &line) {
  std::vector<std::string> f;
  std::string cur;
  for(char c : line) {
    if(c == ',') {
      f.push_back(cur);
      cur.clear();
    } else if(c != '\r') {
      cur += c;
    }
  }
  f.push_back(cur);
  for(auto &s : f) {
    std::size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    s = a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
  }
  return f;
}

bool parse_int(const std::string &s, std::int64_t &out) {
  if(s.empty()) {
    out = -1;
    return true;
  }
  std::int64_t v = 0;
  for(char c : s) {
    if(c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  out = v;
  return true;
}

bool parse_opt_money(const std::string &s, Price &out) {
  if(s.empty()) {
    out = 0;
    return true;
  }
  return parse_money(s, out);
}
}  // namespace

std::string MarketRecord::csv() const {
  std::string sym = kind == Kind::Option ? contract.to_compact() : underlying;
  std::ostringstream os;
  os << ts << ',' << static_cast<char>(kind) << ',' << sym << ',' << money_text(bid) << ',' << money_text(ask) << ','
     << money_text(last) << ',' << opt_int(bid_size) << ',' << opt_int(ask_size) << ',' << opt_int(volume) << ','
     << opt_int(open_interest);
  return os.str();
}

bool parse_csv_record(const std::string &line, MarketRecord &out, std::string *why) {
  auto f = split(line);
  auto bad = [&](const char *w) {
    if(why) *why = w;
    return false;
  };
  if(f.size() != 10) return bad("expected 10 fields");
  MarketRecord r;
  if(!parse_time(f[0], r.ts)) return bad("bad time");
  if(f[1] == "O") {
    r.kind = MarketRecord::Kind::Option;
    auto o = parse_occ(f[2]);
    if(!o) return bad("bad OCC symbol");
    r.contract = *o;
    r.underlying = default_contract(*o).underlying;
  } else if(f[1] == "U") {
    r.kind = MarketRecord::Kind::Underlying;
    if(f[2].empty()) return bad("empty ticker");
    r.underlying = f[2];
  } else {
    return bad("kind must be O or U");
  }
  if(!parse_opt_money(f[3], r.bid) || !parse_opt_money(f[4], r.ask) || !parse_opt_money(f[5], r.last))
    return bad("bad price");
  if(r.bid < 0 || r.ask < 0 || r.last < 0) return bad("negative price");
  if(r.bid > 0 && r.ask > 0 && r.bid > r.ask) return bad("crossed quote (bid > ask)");
  if(!parse_int(f[6], r.bid_size) || !parse_int(f[7], r.ask_size) || !parse_int(f[8], r.volume) ||
     !parse_int(f[9], r.open_interest))
    return bad("bad size/volume/open interest");
  if(r.kind == MarketRecord::Kind::Underlying && r.last == 0) {
    if(r.bid > 0 && r.ask > 0) r.last = (r.bid + r.ask) / 2;
    else return bad("underlying needs a price");
  }
  out = r;
  return true;
}

CsvReplaySource::CsvReplaySource(const std::string &path) : path_(path), in_(path) {
  if(!in_) error_ = "cannot open " + path;
}

bool CsvReplaySource::next(MarketRecord &out) {
  if(!error_.empty()) return false;
  std::string line;
  while(std::getline(in_, line)) {
    line_no_++;
    if(line.empty() || line[0] == '#') continue;
    if(!header_seen_) {
      header_seen_ = true;
      if(line.rfind("time,", 0) == 0) continue;
    }
    std::string why;
    if(!parse_csv_record(line, out, &why)) {
      error_ = path_ + ":" + std::to_string(line_no_) + ": " + why;
      return false;
    }
    if(out.ts < last_ts_) {
      error_ = path_ + ":" + std::to_string(line_no_) + ": rows out of time order";
      return false;
    }
    last_ts_ = out.ts;
    return true;
  }
  return false;
}

// ---- SplitMix64 ----

std::uint64_t SplitMix64::next() {
  std::uint64_t z = (s_ += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}

double SplitMix64::uniform() { return (static_cast<double>(next() >> 11) + 0.5) * (1.0 / 9007199254740992.0); }

double SplitMix64::normal() {
  if(has_spare_) {
    has_spare_ = false;
    return spare_;
  }
  double u1 = uniform(), u2 = uniform();
  double m = std::sqrt(-2.0 * std::log(u1));
  spare_ = m * std::sin(2 * 3.14159265358979323846 * u2);
  has_spare_ = true;
  return m * std::cos(2 * 3.14159265358979323846 * u2);
}

// ---- SyntheticSource ----

SyntheticSource::SyntheticSource(SyntheticConfig cfg)
  : cfg_(std::move(cfg)), rng_(cfg_.seed), spot_(cfg_.spot), flow_rng_(cfg_.seed ^ 0x5DEECE66DULL) {
  date_ = cfg_.start;
  while(weekday(date_) == 0 || weekday(date_) == 6) date_ = add_days(date_, 1);
  std::sort(cfg_.expiries.begin(), cfg_.expiries.end());
}

std::string SyntheticSource::describe() const {
  return "synthetic:" + cfg_.underlying + " seed " + std::to_string(cfg_.seed);
}

namespace {
Price round_cents(double dollars) { return static_cast<Price>(std::llround(dollars * 100.0)) * 100; }
}  // namespace

void SyntheticSource::fill_step() {
  pending_.clear();
  pos_ = 0;
  if(day_ >= cfg_.days) return;
  int minutes = 9 * 60 + 30 + step_ * 390 / std::max(cfg_.steps_per_day - 1, 1);
  Timestamp ts = eastern_to_utc(date_, minutes / 60, minutes % 60);
  if(step_ > 0 || day_ > 0) {
    double dt = 1.0 / (252.0 * std::max(cfg_.steps_per_day - 1, 1));
    if(step_ == 0) dt = 1.0 / 252.0 * 0.3;   // overnight
    spot_ *= std::exp((cfg_.drift - 0.5 * cfg_.vol * cfg_.vol) * dt + cfg_.vol * std::sqrt(dt) * rng_.normal());
  }
  if(step_ == 0) {
    volume_ = 0;
    call_mult_ = put_mult_ = 1;
    if(cfg_.skew_flow) {
      double u = flow_rng_.uniform();
      if(u < 1.0 / 3) call_mult_ = 4;
      else if(u < 2.0 / 3) put_mult_ = 4;
    }
  }
  volume_ += 10;
  MarketRecord u;
  u.ts = ts;
  u.kind = MarketRecord::Kind::Underlying;
  u.underlying = cfg_.underlying;
  u.last = round_cents(spot_);
  pending_.push_back(u);
  for(const Date &exp : cfg_.expiries) {
    if(exp < date_) continue;
    for(double k : cfg_.strikes)
      for(OptionRight right : {OptionRight::Call, OptionRight::Put}) {
        MarketRecord o;
        o.ts = ts;
        o.kind = MarketRecord::Kind::Option;
        o.contract = OccSymbol{cfg_.underlying, exp, right, static_cast<std::int64_t>(std::llround(k * 1000))};
        o.underlying = cfg_.underlying;
        Contract c = default_contract(o.contract);
        double t = pricing::years_to_expiry(ts, c);
        pricing::BsmInputs in{spot_, k, t, cfg_.r, 0.0, cfg_.vol, right};
        double p = pricing::bsm_price(in);
        double half = std::max(cfg_.half_spread_min / 10000.0, p * cfg_.half_spread_pct);
        double bid = std::max(p - half, 0.0), ask = p + half;
        o.bid = round_cents(bid);
        o.ask = std::max(round_cents(ask), o.bid + 100);
        o.last = round_cents(p);
        o.bid_size = o.bid > 0 ? cfg_.size : 0;
        o.ask_size = cfg_.size;
        o.volume = volume_ * (right == OptionRight::Call ? call_mult_ : put_mult_);
        o.open_interest = cfg_.open_interest;
        pending_.push_back(o);
      }
  }
  if(++step_ >= cfg_.steps_per_day) {
    step_ = 0;
    day_++;
    do date_ = add_days(date_, 1);
    while(weekday(date_) == 0 || weekday(date_) == 6);
  }
}

bool SyntheticSource::next(MarketRecord &out) {
  if(pos_ >= pending_.size()) fill_step();
  if(pos_ >= pending_.size()) return false;
  out = pending_[pos_++];
  return true;
}

VectorSource::VectorSource(std::vector<MarketRecord> rows) : rows_(std::move(rows)) {
  std::stable_sort(rows_.begin(), rows_.end(), [](const MarketRecord &a, const MarketRecord &b) { return a.ts < b.ts; });
}

bool VectorSource::next(MarketRecord &out) {
  if(pos_ >= rows_.size()) return false;
  out = rows_[pos_++];
  return true;
}

std::vector<MarketRecord> read_all(MarketDataSource &src) {
  std::vector<MarketRecord> v;
  MarketRecord r;
  while(src.next(r)) v.push_back(r);
  return v;
}

}  // namespace ooa
