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
// Alpaca option snapshots on DataReel's HTTPS client and ThreadPool (see alpaca.h).
// ----------------------------------------------------------- //
#include "gxdlcode.h"

#include "alpaca.h"
#include "key_source.h"

#include <fstream>
#include <unistd.h>
#include <filesystem>
#include <algorithm>

#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <thread>

#include "calendar.h"
#include "contract.h"
#include "gxshttpc.h"
#include "nlohmann/json.hpp"
#include "thrpool.h"

namespace ooa {

namespace {

Price px(const nlohmann::json &o, const char *k) {
  if(!o.is_object() || !o.contains(k) || !o[k].is_number()) return 0;
  double v = o[k].get<double>();
  return v > 0 && std::isfinite(v) ? static_cast<Price>(std::llround(v * 10000.0)) : 0;
}

std::int64_t num(const nlohmann::json &o, const char *k, std::int64_t def = -1) {
  if(!o.is_object() || !o.contains(k) || !o[k].is_number()) return def;
  return static_cast<std::int64_t>(std::llround(o[k].get<double>()));
}

const nlohmann::json &field(const nlohmann::json &o, const char *k) {
  static const nlohmann::json none;
  return o.is_object() && o.contains(k) ? o[k] : none;
}

// An exchange time ("2026-12-17T14:05:12.123456789Z", up to ns) as our Timestamp: 0 when missing or malformed, never
// after the poll's `now` (an exchange clock ahead of ours)
Timestamp quote_time(const nlohmann::json &o, const char *k, Timestamp now) {
  const auto &v = field(o, k);
  if(!v.is_string()) return 0;
  std::string s = v.get<std::string>();
  if(s.size() < 20 || s.back() != 'Z') return 0;
  std::int64_t ns = 0;
  if(s.size() > 20) {   // the fraction: 1 to 9 digits
    if(s[19] != '.' || s.size() < 22 || s.size() > 30) return 0;
    std::string frac = s.substr(20, s.size() - 21);
    for(char c : frac)
      if(c < '0' || c > '9') return 0;
    frac.resize(9, '0');
    ns = std::stoll(frac);
  }
  Timestamp t = 0;
  if(!parse_time(s.substr(0, 19) + "Z", t) || t <= 0) return 0;
  return std::min(t + ns, now);
}

std::string url_part(const std::string &s) {
  std::string out;
  for(unsigned char c : s) {
    if(std::isalnum(c) || c == '-' || c == '_' || c == '.') out += static_cast<char>(c);
    else {
      char buf[4];
      std::snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    }
  }
  return out;
}


}  // namespace

char aggressor_side(Price trade, Price bid, Price ask) {
  if(trade <= 0 || (bid <= 0 && ask <= 0)) return 0;
  if(ask > 0 && trade >= ask) return 'B';
  if(bid > 0 && trade <= bid) return 'S';
  return 'M';
}

HttpGet datareel_https_get(int timeout_sec) {
  return [timeout_sec](const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers,
                       std::string &body, std::string &why) -> int {
    gxsHTTPClient client;
    client.SetTimeout(timeout_sec);
    // The host's CA bundle (RHEL / Fedora, then Debian / Ubuntu)
    for(const char *ca : {"/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/certs/ca-certificates.crt"})
      if(FILE *f = std::fopen(ca, "r")) {
        std::fclose(f);
        client.SetCAFile(ca);
        break;
      }
    for(const auto &h : headers) client.AddHeader(h.first, h.second);
    client.AddHeader("Accept", "application/json");
    gxsHTTPMessage resp;
    if(client.Get(url, resp) != 0) {
      why = client.Error();
      return 0;
    }
    body = resp.body;
    return resp.status;
  };
}

bool parse_option_snapshots_doc(const nlohmann::json &j, Timestamp now, std::vector<MarketRecord> &out,
                            std::string *next_page_token, std::string *error) {
  if(!j.is_object()) {
    if(error) *error = "option snapshots: not a JSON object";
    return false;
  }
  if(next_page_token) {
    const auto &t = field(j, "next_page_token");
    *next_page_token = t.is_string() ? t.get<std::string>() : "";
  }
  const auto &snaps = field(j, "snapshots");
  if(!snaps.is_object()) return true;   // no contracts
  out.reserve(out.size() + snaps.size());
  // nlohmann's object iterates in key order: records come out in OCC order
  for(auto it = snaps.begin(); it != snaps.end(); ++it) {
    auto occ = parse_occ(it.key());
    if(!occ) continue;
    const auto &s = it.value();
    const auto &q = field(s, "latestQuote");
    const auto &t = field(s, "latestTrade");
    const auto &bar = field(s, "dailyBar");
    out.emplace_back();
    MarketRecord &r = out.back();
    r.ts = now;
    r.kind = MarketRecord::Kind::Option;
    r.contract = *occ;
    r.underlying = default_contract(*occ).underlying;
    r.quote_ts = quote_time(q, "t", now);
    r.bid = px(q, "bp");
    r.ask = px(q, "ap");
    if(r.bid > 0 && r.ask > 0 && r.bid > r.ask) std::swap(r.bid, r.ask);   // a crossed snapshot: never fill through it
    r.bid_size = num(q, "bs");
    r.ask_size = num(q, "as");
    r.last = px(t, "p");
    r.last_size = num(t, "s");
    r.volume = num(bar, "v", 0);
    r.aggressor = aggressor_side(r.last, r.bid, r.ask);
  }
  return true;
}

bool parse_option_snapshots(const std::string &body, Timestamp now, std::vector<MarketRecord> &out,
                            std::string *next_page_token, std::string *error) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if(j.is_discarded() || !j.is_object()) {
    if(error) *error = "option snapshots: not a JSON object";
    return false;
  }
  return parse_option_snapshots_doc(j, now, out, next_page_token, error);
}

bool parse_stock_snapshot_doc(const nlohmann::json &j, const std::string &ticker, Timestamp now, MarketRecord &out,
                          std::string *error) {
  if(!j.is_object()) {
    if(error) *error = "stock snapshot: not a JSON object";
    return false;
  }
  MarketRecord r;
  r.ts = now;
  r.kind = MarketRecord::Kind::Underlying;
  r.underlying = ticker;
  const auto &q = field(j, "latestQuote");
  r.bid = px(q, "bp");
  r.ask = px(q, "ap");
  r.last = px(field(j, "latestTrade"), "p");
  // The price is the last trade, checked by the quote: as fresh as the newer of the two
  r.quote_ts = std::max(quote_time(q, "t", now), quote_time(field(j, "latestTrade"), "t", now));
  if(r.last == 0 && r.bid > 0 && r.ask > 0) r.last = (r.bid + r.ask) / 2;
  if(r.last == 0) {
    if(error) *error = "stock snapshot: no price for " + ticker;
    return false;
  }
  out = r;
  return true;
}

bool parse_stock_snapshot(const std::string &body, const std::string &ticker, Timestamp now, MarketRecord &out,
                          std::string *error) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if(j.is_discarded() || !j.is_object()) {
    if(error) *error = "stock snapshot: not a JSON object";
    return false;
  }
  return parse_stock_snapshot_doc(j, ticker, now, out, error);
}

bool alpaca_keys_present(const AlpacaConfig &cfg) {
  return !keys::secret(cfg.key_env).empty() && !keys::secret(cfg.secret_env).empty();
}

struct AlpacaLiveSource::Pool {
  ThreadPool pool{1};
};

AlpacaLiveSource::AlpacaLiveSource(AlpacaConfig cfg, HttpGet get, std::function<Timestamp()> clock)
  : cfg_(std::move(cfg)), get_(std::move(get)), clock_(std::move(clock)) {
  key_ = keys::secret(cfg_.key_env);   // the environment, else OOA's encrypted key store (key_source.h)
  secret_ = keys::secret(cfg_.secret_env);
}

AlpacaLiveSource::~AlpacaLiveSource() {
  stop();
  pool_.reset();   // joins the poller
}

std::string AlpacaLiveSource::redact(std::string s, const std::vector<std::string> &used) const {
  std::vector<std::string> ks = {key_, secret_};
  ks.insert(ks.end(), used.begin(), used.end());   // keys of a request still out when new ones came
  for(const std::string &k : ks) {
    if(k.empty()) continue;
    for(std::size_t p = 0; (p = s.find(k, p)) != std::string::npos; p += 10) s.replace(p, k.size(), "<redacted>");   // past each "<redacted>"
  }
  return s;
}

std::string AlpacaLiveSource::last_error() const {
  std::lock_guard<std::mutex> g(mu_);
  return last_error_;
}

void AlpacaLiveSource::set_poll_settings(const AlpacaConfig &cfg) {
  std::lock_guard<std::mutex> g(mu_);
  pending_cfg_.reset(new AlpacaConfig(cfg));
}

void AlpacaLiveSource::set_keys(const std::string &key, const std::string &secret) {
  std::lock_guard<std::mutex> g(mu_);
  pending_keys_.reset(new std::pair<std::string, std::string>(key, secret));
}

void AlpacaLiveSource::take_pending() {
  std::lock_guard<std::mutex> g(mu_);
  if(pending_cfg_) {
    cfg_.feed = pending_cfg_->feed;
    cfg_.poll_seconds = pending_cfg_->poll_seconds;
    cfg_.strike_pct = pending_cfg_->strike_pct;
    cfg_.stale_after_sec = pending_cfg_->stale_after_sec;
    cfg_.request_poll_seconds = pending_cfg_->request_poll_seconds;
    cfg_.request_strike_pct = pending_cfg_->request_strike_pct;
    pending_cfg_.reset();
  }
  if(pending_keys_) {
    key_ = pending_keys_->first;
    secret_ = pending_keys_->second;
    pending_keys_.reset();
  }
}

std::string alpaca_key_error(const std::string &key, const std::string &secret, const HttpGet &get) {
  if(key.empty() || secret.empty()) return "no Alpaca key found";
  std::string body, why;
  const int code = get("https://data.alpaca.markets/v2/stocks/SPY/snapshot?feed=sip", {{"APCA-API-KEY-ID", key}, {"APCA-API-SECRET-KEY", secret}}, body, why);
  if(code == 200) return "";
  return code ? "Alpaca answered HTTP " + std::to_string(code) : "no answer from Alpaca";
}

void AlpacaLiveSource::set_underlyings(std::vector<std::string> u) {
  std::lock_guard<std::mutex> g(mu_);
  cfg_.underlyings = std::move(u);
}

std::vector<std::string> AlpacaLiveSource::underlyings() const {
  std::lock_guard<std::mutex> g(mu_);
  return cfg_.underlyings;
}


// The length of the file's bars in seconds; the feed does not say it. steps: how often each step between two bars of one
// symbol was seen, over all symbols of the file. One interval for the file: a symbol that trades seldom has gaps, so by
// its own steps its bars would look longer and its price too new (12/24/2026: 30 of 561 symbols).
// It is the shortest step that is not rare (1 in 20 of the most common one or more): a few days have a stray bar off the
// grid, one step of 1 to 4 minutes, and the shortest step alone would make every price of the rest of that day too old.
// That step itself must have been seen kMinSteps times, else 0 (not known): the first steps of a day can all be gaps
// (11/22 and 11/29/2026), and too long an interval makes a price too new. The shared options collector has the same rule.
std::int64_t osa_bar_interval(const std::map<std::int64_t, std::int64_t> &steps) {
  constexpr std::int64_t kMinSteps = 20, kRare = 20;
  std::int64_t most = 0;
  for(const auto &s : steps) most = std::max(most, s.second);
  for(const auto &s : steps)
    if(s.second * kRare >= most) return s.second >= kMinSteps ? s.first : 0;
  return 0;
}

// When the price of OSA's bar was true, never later than it was seen (12/24/2026: every bar was taken for a one minute
// bar, but OSA V2 writes five minute bars, so a price was stamped up to four minutes too old).
//   a finished bar ("f": 1): the bar's end, its start + the interval of the file's bars
//   a bar still forming ("f": 0, or no "f"): its line was written after the file was last read, so that read is a time
//   the price is surely not older than its writing; at the first read of a file only the bar's start is sure
// An interval not known yet (0) makes the stamp older, never newer. So does a stray bar, one that does not start on the
// interval's grid: its own length is not known.
Timestamp osa_bar_price_time(const OsaBar &b, std::int64_t interval, Timestamp now) {
  if(interval > 0 && b.start % interval != 0) interval = 0;
  const Timestamp start = b.start * kNsPerSecond, end = start + interval * kNsPerSecond;
  Timestamp t = start;
  if(b.final) {
    t = end;
  } else {
    t = std::max(start, b.after);
    if(interval > 0) t = std::min(t, end);
  }
  return std::min({t, b.seen, now});
}

bool AlpacaLiveSource::osa_price(const std::string &u, Timestamp now, MarketRecord &out) {
  if(cfg_.osa_bars_dir.empty()) return false;
  std::string day = date_text(utc_to_eastern_date(now));
  if(day != bars_day_) {
    bars_day_ = day;
    bars_offset_ = 0;
    bars_checked_at_ = 0;
    bars_steps_.clear();
    bars_.clear();
  }
  // Read what was appended since the last poll (whole lines only): once a poll, not once an underlying
  std::ifstream in;
  if(now != bars_read_at_) {
    bars_read_at_ = now;
    in.open(cfg_.osa_bars_dir + "/" + day + "/bars.jsonl", std::ios::binary);
  }
  if(in.is_open() && in) {   // (a stream never opened tests true)
    in.seekg(0, std::ios::end);
    std::uint64_t size = static_cast<std::uint64_t>(in.tellg());
    if(size < bars_offset_) {   // the file was replaced
      bars_offset_ = 0;
      bars_checked_at_ = 0;
    }
    if(size > bars_offset_) {
      in.seekg(static_cast<std::streamoff>(bars_offset_));
      std::string chunk(size - bars_offset_, '\0');
      in.read(&chunk[0], static_cast<std::streamsize>(chunk.size()));
      std::size_t end = chunk.rfind('\n');
      if(end != std::string::npos) {
        bars_offset_ += end + 1;
        std::size_t pos = 0;
        while(pos <= end) {
          std::size_t nl = chunk.find('\n', pos);
          auto j = nlohmann::json::parse(chunk.substr(pos, nl - pos), nullptr, false);
          pos = nl + 1;
          if(!j.is_object() || j.value("k", "") != "m" || !j.contains("s") || !j.contains("c") || !j["c"].is_number()) continue;
          std::int64_t ts = j.value("ts", 0LL);
          auto &b = bars_[j["s"].get<std::string>()];
          if(ts < b.start) continue;
          // The steps between two bars of one symbol, whole minutes only: osa_bar_interval has the file's interval
          const std::int64_t step = ts - b.start;
          if(b.start > 0 && step > 0 && step % 60 == 0) bars_steps_[step]++;
          b.start = ts;
          b.close = j["c"].get<double>();
          const auto f = j.find("f");
          b.final = f != j.end() && ((f->is_number() && f->get<double>() != 0) || (f->is_boolean() && f->get<bool>()));
          b.after = bars_checked_at_;
          b.seen = now;
        }
      }
    }
    bars_checked_at_ = now;
  }
  auto it = bars_.find(u);
  if(it == bars_.end()) return false;
  const OsaBar &bar = it->second;
  const Timestamp at = osa_bar_price_time(bar, osa_bar_interval(bars_steps_), now);
  if(now - at > static_cast<Timestamp>(cfg_.bar_max_age_sec) * kNsPerSecond || bar.close <= 0) return false;
  out = MarketRecord();
  out.ts = now;
  out.kind = MarketRecord::Kind::Underlying;
  out.quote_ts = at;
  out.underlying = u;
  out.last = static_cast<Price>(std::llround(bar.close * kPriceScale));
  from_osa_++;
  return true;
}


std::pair<double, double> strike_window(double spot, double pct) {
  if(!(spot > 0) || !(pct > 0) || !std::isfinite(spot) || !std::isfinite(pct)) return {0, 0};
  double lo = std::floor(spot * (1.0 - pct / 100.0) * 100.0) / 100.0;
  double hi = std::ceil(spot * (1.0 + pct / 100.0) * 100.0) / 100.0;
  return {lo > 0 ? lo : 0, hi};
}

void AlpacaLiveSource::share(const std::string &u, Timestamp now, nlohmann::json snapshots, int pages, double spot,
                             std::pair<double, double> window, double pct, bool requested) {
  namespace fsx = std::filesystem;
  std::error_code ec;
  Date d = utc_to_eastern_date(now);
  std::string day = date_text(d);
  fsx::path dir = fsx::path(cfg_.shared_dir) / day;
  fsx::create_directories(dir, ec);
  if(day != shared_day_) {   // a new day: remove the old day folders
    shared_day_ = day;
    std::string oldest = date_text(add_days(d, -cfg_.shared_keep_days));
    for(const auto &e : fsx::directory_iterator(cfg_.shared_dir, ec)) {
      std::string n = e.path().filename().string();
      if(e.is_directory() && n.size() == 10 && n[4] == '-' && n < oldest) fsx::remove_all(e.path(), ec);
    }
  }
  std::int64_t epoch = now / kNsPerSecond;
  nlohmann::json doc = {{"schema", "ooa_shared_options/1"}, {"underlying", u}, {"epoch", epoch}, {"time", eastern_iso(now)},
                        {"feed", cfg_.feed}, {"expiration_date_lte", date_text(add_days(d, cfg_.max_days))},
                        {"pages", pages}, {"contracts", snapshots.size()}};
  // The strike window this poll asked for (null bounds: every strike, when there was no underlying price)
  bool windowed = window.second > 0;
  doc["strike_pct"] = windowed ? nlohmann::json(pct) : nlohmann::json(nullptr);
  doc["cycle"] = requested ? "request" : "core";   // request: polled every request_poll_seconds
  doc["underlying_price"] = spot > 0 ? nlohmann::json(spot) : nlohmann::json(nullptr);
  doc["strike_price_gte"] = windowed ? nlohmann::json(window.first) : nlohmann::json(nullptr);
  doc["strike_price_lte"] = windowed ? nlohmann::json(window.second) : nlohmann::json(nullptr);
  doc["snapshots"] = std::move(snapshots);
  auto write = [&](const fsx::path &dest, const std::string &text) {
    fsx::path tmp = dest;
    tmp += ".tmp" + std::to_string(::getpid());
    {
      std::ofstream o(tmp.string());
      o << text;
      if(!o) return;
    }
    fsx::rename(tmp, dest, ec);
    if(ec) fsx::remove(tmp, ec);
  };
  write(dir / (u + ".json"), doc.dump());
  shared_latest_[u] = epoch;
}

// latest.json (each underlying's last write) once a poll, after every underlying's file (not once an underlying)
void AlpacaLiveSource::share_latest(Timestamp now) {
  namespace fsx = std::filesystem;
  std::error_code ec;
  nlohmann::json latest = {{"schema", "ooa_shared_options_latest/1"}, {"day", date_text(utc_to_eastern_date(now))},
                           {"poll_seconds", cfg_.poll_seconds}, {"underlyings", shared_latest_}};
  fsx::path dest = fsx::path(cfg_.shared_dir) / "latest.json", tmp = dest;
  tmp += ".tmp" + std::to_string(::getpid());
  {
    std::ofstream o(tmp.string());
    o << latest.dump(1);
    if(!o) return;
  }
  fsx::rename(tmp, dest, ec);
  if(ec) fsx::remove(tmp, ec);
}

// A core's own name whose option pages keep failing: one notice when its quotes pass stale_after_sec, one when they are
// back (the host prints them; before 12/22/2026 the log only had the day's count of poll errors)
void AlpacaLiveSource::feed_health(const std::string &u, Timestamp now, bool ok) {
  if(cfg_.stale_after_sec <= 0) return;
  auto it = options_ok_.find(u);
  if(it == options_ok_.end()) it = options_ok_.emplace(u, std::make_pair(now, false)).first;
  std::string text;
  if(ok) {
    if(it->second.second) text = u + " option quotes are back (none since " + eastern_iso(it->second.first) + ")";
    it->second = {now, false};
  } else if(!it->second.second && now - it->second.first > static_cast<Timestamp>(cfg_.stale_after_sec) * kNsPerSecond) {
    it->second.second = true;
    text = u + " option quotes stale since " + eastern_iso(it->second.first) + ": " + last_error();
  }
  if(text.empty()) return;
  std::lock_guard<std::mutex> g(mu_);
  notices_.push_back(eastern_iso(now) + " " + text);
}

std::vector<std::string> AlpacaLiveSource::take_notices() {
  std::lock_guard<std::mutex> g(mu_);
  std::vector<std::string> n;
  n.swap(notices_);
  return n;
}

std::vector<MarketRecord> AlpacaLiveSource::poll_once() {
  take_pending();
  std::vector<MarketRecord> out;
  std::vector<std::pair<std::string, std::string>> headers = {{"APCA-API-KEY-ID", key_}, {"APCA-API-SECRET-KEY", secret_}};
  Timestamp now = clock_();
  if(now <= last_ts_) now = last_ts_ + 1;   // strictly increasing record times
  last_ts_ = now;
  Date today = utc_to_eastern_date(now);
  std::string lte = date_text(add_days(today, cfg_.max_days));
  auto note = [&](const std::string &why) {
    errors_++;
    std::lock_guard<std::mutex> g(mu_);
    last_error_ = redact(why);
  };
  // The requested names (not a core's own) are due once every request_poll_seconds; the others every poll
  std::vector<std::string> us;
  std::set<std::string> req_now;   // the requested names polled this time
  {
    std::set<std::string> req;
    {
      std::lock_guard<std::mutex> g(oi_mu_);
      req = requested_;
    }
    std::int64_t now_s = now / kNsPerSecond;
    for(const std::string &u : underlyings()) {
      if(req.count(u)) {
        auto it = requested_polled_.find(u);
        if(it != requested_polled_.end() && now_s - it->second < cfg_.request_poll_seconds) {
          skipped_requested_++;
          continue;
        }
        requested_polled_[u] = now_s;
        req_now.insert(u);
      }
      us.push_back(u);
    }
    for(auto it = requested_polled_.begin(); it != requested_polled_.end();)   // names no longer requested
      it = req.count(it->first) ? std::next(it) : requested_polled_.erase(it);
  }
  bool shared_any = false;   // an underlying's shared feed file was written this poll
  // The underlying prices first: OSA's bar feed where it streams the name, else one batched stock snapshot call per
  // stock_batch names (the fallback set only)
  std::map<std::string, MarketRecord> price;
  std::vector<std::string> fallback;
  for(const std::string &u : us) {
    MarketRecord ur;
    if(osa_price(u, now, ur)) price[u] = ur;   // OSA streams it: no second poll of the same price
    else if(std::find(fallback.begin(), fallback.end(), u) == fallback.end()) fallback.push_back(u);
  }
  auto one_stock = [&](const std::string &u) {
    std::string body, why, perr;
    MarketRecord ur;
    stock_calls_++;
    int st = get_("https://data.alpaca.markets/v2/stocks/" + url_part(u) + "/snapshot", headers, body, why);
    if(st == 200 && parse_stock_snapshot(body, u, now, ur, &perr)) price[u] = ur;
    else note(u + " stock snapshot: " + (st ? "HTTP " + std::to_string(st) : why) + (perr.empty() ? "" : " " + perr));
  };
  std::size_t batch = static_cast<std::size_t>(std::max(1, cfg_.stock_batch));
  for(std::size_t i = 0; i < fallback.size(); i += batch) {
    std::vector<std::string> chunk(fallback.begin() + i, fallback.begin() + std::min(fallback.size(), i + batch));
    if(chunk.size() == 1) {
      one_stock(chunk[0]);
      continue;
    }
    std::string syms, body, why;
    for(const auto &s : chunk) syms += (syms.empty() ? "" : ",") + url_part(s);
    stock_calls_++;
    int st = get_("https://data.alpaca.markets/v2/stocks/snapshots?symbols=" + syms, headers, body, why);
    auto doc = st == 200 ? nlohmann::json::parse(body, nullptr, false) : nlohmann::json();
    if(st != 200 || !doc.is_object()) {
      // The batch refused as a whole (an index root such as SPX among stocks, an outage): each name on its own, so
      // one bad name does not cost the others their price
      note("stock snapshots (" + std::to_string(chunk.size()) + " names): " +
           (st ? "HTTP " + std::to_string(st) : why) + "; asking each name");
      for(const auto &s : chunk) one_stock(s);
      continue;
    }
    for(const auto &s : chunk) {
      std::string perr;
      MarketRecord ur;
      const auto &one = field(doc, s.c_str());
      if(one.is_object() && parse_stock_snapshot_doc(one, s, now, ur, &perr)) price[s] = ur;
      else note(s + " stock snapshot: " + (perr.empty() ? std::string("not in the batch answer") : perr));
    }
  }
  for(const std::string &u : us) {
    std::string body, why;
    std::string perr;
    int st = 0;
    auto pit = price.find(u);
    double spot = 0;
    if(pit != price.end()) {
      out.push_back(pit->second);
      out.back().poll = UnderlyingQuote::Poll::More;   // its option quotes follow: no decision yet
      spot = static_cast<double>(pit->second.last) / 10000.0;
      std::lock_guard<std::mutex> g(oi_mu_);
      last_spot_[u] = spot;
    }
    // Near-the-money strikes only, around this poll's price (none known: every strike)
    bool requested = req_now.count(u) > 0;
    double pct = requested ? cfg_.request_strike_pct : cfg_.strike_pct;
    std::pair<double, double> window = strike_window(spot, pct);
    if(window.second > 0) {   // widened to every strike the cores hold, so no open leg loses its quote
      std::lock_guard<std::mutex> g(oi_mu_);
      auto k = keep_strikes_.find(u);
      if(k != keep_strikes_.end()) {
        window.first = std::min(window.first, std::floor(k->second.first * 100.0) / 100.0);
        window.second = std::max(window.second, std::ceil(k->second.second * 100.0) / 100.0);
      }
    }
    std::string strikes;
    if(window.second > 0) {
      char buf[96];
      std::snprintf(buf, sizeof(buf), "&strike_price_gte=%.2f&strike_price_lte=%.2f", window.first, window.second);
      strikes = buf;
    }
    std::string token;
    bool all_pages = false;
    nlohmann::json merged = nlohmann::json::object();
    int pages = 0;
    bool complete = false;
    for(int page = 0; page < cfg_.max_pages; page++) {
      std::string url = "https://data.alpaca.markets/v1beta1/options/snapshots/" + url_part(u) + "?feed=" + url_part(cfg_.feed) +
                        "&limit=1000&expiration_date_lte=" + lte + strikes;
      if(!token.empty()) url += "&page_token=" + url_part(token);
      body.clear();
      option_calls_++;
      st = get_(url, headers, body, why);
      if(st != 200) {
        note(u + " option snapshots: " + (st ? "HTTP " + std::to_string(st) : why));
        break;
      }
      // One parse of the page serves the records and the shared feed (the page's snapshots are moved, not copied,
      // into the merged document)
      std::vector<MarketRecord> page_rows;
      auto doc = nlohmann::json::parse(body, nullptr, false);
      body.clear();
      body.shrink_to_fit();
      if(doc.is_discarded() || !parse_option_snapshots_doc(doc, now, page_rows, &token, &perr)) {
        note(u + " " + (perr.empty() ? std::string("option snapshots: not a JSON object") : perr));
        break;
      }
      if(!cfg_.shared_dir.empty()) {
        if(doc.contains("snapshots") && doc["snapshots"].is_object()) {
          auto &snaps = doc["snapshots"];
          if(merged.empty()) merged = std::move(snaps);
          else
            for(auto it = snaps.begin(); it != snaps.end(); ++it) merged[it.key()] = std::move(it.value());
        }
        pages++;
        if(token.empty()) complete = true;
      }
      {
        std::lock_guard<std::mutex> g(oi_mu_);   // once a page, not once a contract
        if(!oi_.empty())
          for(auto &r : page_rows) {
            auto it = oi_.find(r.contract.to_compact());
            if(it != oi_.end()) r.open_interest = it->second;
          }
      }
      out.insert(out.end(), std::make_move_iterator(page_rows.begin()), std::make_move_iterator(page_rows.end()));
      if(token.empty()) {
        all_pages = true;
        break;
      }
    }
    if(!requested) feed_health(u, now, all_pages);
    if(!cfg_.shared_dir.empty() && complete) {
      share(u, now, std::move(merged), pages, spot, window, pct, requested);
      shared_any = true;
    }
  }
  // The end of the poll: the first priced core name's price again, marked complete. Every quote of this poll is in
  // before it, so the traders decide on this poll's option book, not the one before (12/22/2026)
  for(const std::string &u : us) {
    auto pit = price.find(u);
    if(pit == price.end() || req_now.count(u)) continue;
    out.push_back(pit->second);
    out.back().poll = UnderlyingQuote::Poll::Complete;
    break;
  }
  if(shared_any) share_latest(now);
  polls_++;
  return out;
}

void FarRange::add(const FarRange &o) {
  if(right != o.right) right = 'B';
  min_days = std::min(min_days, o.min_days);
  max_days = std::max(max_days, o.max_days);
  min_otm_pct = std::min(min_otm_pct, o.min_otm_pct);
  max_otm_pct = std::max(max_otm_pct, o.max_otm_pct);
  if(o.keep_lo > 0) keep_lo = keep_lo > 0 ? std::min(keep_lo, o.keep_lo) : o.keep_lo;
  keep_hi = std::max(keep_hi, o.keep_hi);
}

std::vector<MarketRecord> AlpacaLiveSource::far_once() {
  std::vector<MarketRecord> out;
  std::map<std::string, FarRange> far;
  std::map<std::string, double> spot;
  {
    std::lock_guard<std::mutex> g(oi_mu_);
    far = far_;
    if(!far.empty()) spot = last_spot_;
  }
  if(far.empty()) return out;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string feed;
  {
    std::lock_guard<std::mutex> g(mu_);   // the poller changes them at the start of a poll (take_pending)
    headers = {{"APCA-API-KEY-ID", key_}, {"APCA-API-SECRET-KEY", secret_}};
    feed = cfg_.feed;
  }
  for(const auto &kv : far) {
    if(stopping_) break;
    const std::string &u = kv.first;
    const FarRange &f = kv.second;
    auto sp = spot.find(u);
    if(sp == spot.end() || !(sp->second > 0)) continue;   // no price yet: the next round
    for(char right : {'P', 'C'}) {
      if(f.right != 'B' && f.right != right) continue;
      double lo = sp->second * (right == 'P' ? 1 - f.max_otm_pct / 100 : 1 + f.min_otm_pct / 100);
      double hi = sp->second * (right == 'P' ? 1 - f.min_otm_pct / 100 : 1 + f.max_otm_pct / 100);
      if(f.keep_lo > 0) lo = std::min(lo, f.keep_lo);
      hi = std::max(hi, f.keep_hi);
      std::string token;
      for(int page = 0; page < cfg_.max_pages && !stopping_; page++) {
        const Timestamp now = clock_();
        const Date today = utc_to_eastern_date(now);
        char strikes[96];
        std::snprintf(strikes, sizeof(strikes), "&strike_price_gte=%.2f&strike_price_lte=%.2f", std::max(0.0, std::floor(lo * 100) / 100), std::ceil(hi * 100) / 100);
        std::string url = "https://data.alpaca.markets/v1beta1/options/snapshots/" + url_part(u) + "?feed=" + url_part(feed) + "&limit=1000&type=" +
                          (right == 'P' ? "put" : "call") + "&expiration_date_gte=" + date_text(add_days(today, f.min_days)) +
                          "&expiration_date_lte=" + date_text(add_days(today, f.max_days)) + strikes;
        if(!token.empty()) url += "&page_token=" + url_part(token);
        std::string body, why, perr;
        far_calls_++;
        const int st = get_(url, headers, body, why);
        std::vector<MarketRecord> rows;
        if(st != 200 || !parse_option_snapshots(body, now, rows, &token, &perr)) {
          errors_++;
          std::lock_guard<std::mutex> g(mu_);
          last_error_ = redact(u + " far chain: " + (st == 200 ? perr : st ? "HTTP " + std::to_string(st) : why), {headers[0].second, headers[1].second});
          break;
        }
        std::lock_guard<std::mutex> g(oi_mu_);
        for(MarketRecord &r : rows) {
          r.far = true;
          auto it = oi_.find(r.contract.to_compact());
          if(it != oi_.end()) r.open_interest = it->second;
          out.push_back(std::move(r));
        }
        if(token.empty()) break;
      }
    }
  }
  return out;
}

// Records to next(), in one piece. A far chain's answer can come back while a newer common poll is already out: its
// records take the time of the last records handed out, so record times never go back. How old a quote is comes from
// its own Alpaca time (quote_ts), which stays.
void AlpacaLiveSource::hand_out(std::vector<MarketRecord> rows, bool far) {
  {
    std::lock_guard<std::mutex> g(mu_);
    for(auto &r : rows) {
      if(far) r.ts = handed_ts_;
      else handed_ts_ = std::max(handed_ts_, r.ts);
      if(recorder_) recorder_(r);
      inbox_.push_back(std::move(r));
    }
  }
  cv_.notify_all();
}

// The far chains on their own thread (12/23/2026): asked once after every common poll. A slow or failed answer costs
// the far quotes only: the common poll never waits for it. One round at a time; a poll that ends during a round asks
// for one more round after it, not for one each.
void AlpacaLiveSource::far_loop() {
  while(true) {
    {
      std::unique_lock<std::mutex> lk(mu_);
      far_cv_.wait(lk, [&] { return far_due_ || far_stop_; });
      if(far_stop_) return;
      far_due_ = false;
    }
    hand_out(far_once(), true);
  }
}

void AlpacaLiveSource::loop() {
  std::thread far([this] { far_loop(); });
  while(!stopping_) {
    hand_out(poll_once(), false);
    if(cfg_.max_polls > 0 && polls_ >= cfg_.max_polls) break;
    const auto next_poll = std::chrono::steady_clock::now() + std::chrono::seconds(cfg_.poll_seconds);
    std::unique_lock<std::mutex> lk(mu_);
    far_due_ = true;   // the common poll is out: its prices place the far strikes
    far_cv_.notify_one();
    cv_.wait_until(lk, next_poll, [&] { return stopping_.load(); });
  }
  {
    std::lock_guard<std::mutex> g(mu_);
    far_stop_ = true;
  }
  far_cv_.notify_one();
  far.join();   // a request still out ends at the HTTP time limit
  done_ = true;
  cv_.notify_all();
}

void AlpacaLiveSource::start() {
  if(key_.empty() || secret_.empty()) {
    error_ = "Alpaca keys not set (" + cfg_.key_env + " / " + cfg_.secret_env + ")";
    done_ = true;
    return;
  }
  pool_.reset(new Pool);
  pool_->pool.Submit([this] { loop(); });
}

void AlpacaLiveSource::stop() {
  stopping_ = true;
  cv_.notify_all();
}

bool AlpacaLiveSource::next(MarketRecord &out) {
  std::unique_lock<std::mutex> lk(mu_);
  cv_.wait(lk, [&] { return !inbox_.empty() || done_.load() || (stopping_.load() && !pool_); });
  if(inbox_.empty()) return false;
  out = inbox_.front();
  inbox_.pop_front();
  return true;
}

}  // namespace ooa
