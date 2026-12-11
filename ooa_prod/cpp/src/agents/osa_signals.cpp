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
// osa_signals.cpp - OSA's stock data for the AI trader (see osa_signals.h)
#include "osa_signals.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "calendar.h"

namespace fs = std::filesystem;

namespace ooa {

using J = nlohmann::json;

namespace {
bool standalone() {
  const char *s = std::getenv("OOA_STANDALONE");
  return s && std::string(s) == "1";
}

double r2(double v) { return std::round(v * 100) / 100; }
double r1(double v) { return std::round(v * 10) / 10; }

bool number(const J &j, const char *k, double &out) {
  auto it = j.find(k);
  if(it == j.end() || !it->is_number()) return false;
  out = it->get<double>();
  return true;
}

// The symbol of a feed line ({"k": "m", "s": "XRN", ...}) without parsing the line ("" when not found)
std::string line_symbol(const std::string &line) {
  static const std::string key = "\"s\": \"";
  std::size_t p = line.find(key);
  if(p == std::string::npos) return "";
  p += key.size();
  std::size_t e = line.find('"', p);
  return e == std::string::npos ? "" : line.substr(p, e - p);
}

// The daily history fields from closes / highs / lows (oldest first), as price_history writes them
J history_of(const std::vector<std::string> &dates, const std::vector<OsaFeedBar> &bars) {
  const std::size_t n = bars.size();
  double close = bars.back().c;
  J out = {{"date", dates.back()}, {"close", r2(close)}, {"source", "OSA market feed daily bars"}};
  for(int k : {5, 10, 20, 60}) {
    std::string key = "change_" + std::to_string(k) + "d_pct";
    if(n > static_cast<std::size_t>(k)) {
      double then = bars[n - 1 - k].c;
      out[key] = then > 0 ? J(r2((close / then - 1) * 100)) : J();
    } else {
      out[key] = nullptr;
    }
  }
  int streak = 0;
  for(std::size_t i = n - 1; i > 0; i--) {
    double c = bars[i].c, p = bars[i - 1].c;
    int d = c > p ? 1 : c < p ? -1 : 0;
    if(d == 0 || (streak != 0 && (d > 0) != (streak > 0))) break;
    streak += d;
  }
  out["streak_days"] = streak;
  double hi = -1e300, lo = 1e300;
  for(std::size_t i = n > 20 ? n - 20 : 0; i < n; i++) {
    hi = std::max(hi, bars[i].h);
    lo = std::min(lo, bars[i].l);
  }
  if(hi > 0 && lo < 1e300 && lo > 0) {
    out["high_20d"] = r2(hi);
    out["low_20d"] = r2(lo);
    out["from_high_20d_pct"] = r2((close / hi - 1) * 100);
    out["from_low_20d_pct"] = r2((close / lo - 1) * 100);
  }
  // RSI 14 (Wilder's smoothing over every day there is)
  if(n >= 15) {
    double gain = 0, loss = 0;
    for(std::size_t i = 1; i <= 14; i++) {
      double d = bars[i].c - bars[i - 1].c;
      if(d > 0) gain += d;
      else loss -= d;
    }
    gain /= 14;
    loss /= 14;
    for(std::size_t i = 15; i < n; i++) {
      double d = bars[i].c - bars[i - 1].c;
      gain = (gain * 13 + (d > 0 ? d : 0)) / 14;
      loss = (loss * 13 + (d < 0 ? -d : 0)) / 14;
    }
    out["rsi_14"] = loss == 0 ? 100.0 : r2(100 - 100 / (1 + gain / loss));
  } else {
    out["rsi_14"] = nullptr;
  }
  for(int k : {50, 200}) {
    std::string key = "sma_" + std::to_string(k);
    if(n >= static_cast<std::size_t>(k)) {
      double s = 0;
      for(std::size_t i = n - k; i < n; i++) s += bars[i].c;
      out[key] = r2(s / k);
    } else {
      out[key] = nullptr;
    }
  }
  return out;
}
}  // namespace

std::string osa_data_dir() {
  const char *od = std::getenv("OSA_DATA");
  const char *h = std::getenv("HOME");
  return od && *od ? std::string(od) : std::string(h ? h : "") + "/osa_data";
}

std::map<std::string, OsaFeedSymbol> read_osa_feed(const std::set<std::string> &symbols, Timestamp now) {
  std::map<std::string, OsaFeedSymbol> out;
  if(standalone() || symbols.empty()) return out;
  const std::string today = date_text(utc_to_eastern_date(now));
  fs::path feed = fs::path(osa_data_dir()) / "market" / "feed";
  std::string day;   // the newest day folder up to today with bars
  std::error_code ec;
  for(const auto &e : fs::directory_iterator(feed, ec)) {
    std::string n = e.path().filename().string();
    if(n.size() == 10 && n[4] == '-' && n <= today && n > day && fs::exists(e.path() / "bars.jsonl")) day = n;
  }
  if(day.empty()) return out;
  std::ifstream in((feed / day / "bars.jsonl").string());
  std::string line;
  while(std::getline(in, line)) {
    std::string s = line_symbol(line);
    if(s.empty() || !symbols.count(s)) continue;
    J j = J::parse(line, nullptr, false);
    if(!j.is_object() || !j.contains("k") || !j["k"].is_string()) continue;
    OsaFeedBar b;
    if(!number(j, "o", b.o) || !number(j, "h", b.h) || !number(j, "l", b.l) || !number(j, "c", b.c) || !number(j, "v", b.v)) continue;
    const std::string k = j["k"].get<std::string>();
    if(k == "d") {
      if(!j.contains("d") || !j["d"].is_string()) continue;
      std::string d = j["d"].get<std::string>();
      if(d < today) out[s].daily[d] = b;
    } else if(k == "m") {
      if(!j.contains("ts") || !j["ts"].is_number_integer()) continue;
      std::int64_t ts = j["ts"].get<std::int64_t>();
      if(ts * kNsPerSecond <= now) out[s].minutes[ts] = b;
    }
  }
  return out;
}

J feed_history(const OsaFeedSymbol &s) {
  if(s.daily.size() < 2) return J();
  std::vector<std::string> dates;
  std::vector<OsaFeedBar> bars;
  std::size_t skip = s.daily.size() > 260 ? s.daily.size() - 260 : 0;   // about a year
  for(const auto &kv : s.daily) {
    if(skip > 0) {
      skip--;
      continue;
    }
    dates.push_back(kv.first);
    bars.push_back(kv.second);
  }
  return history_of(dates, bars);
}

J feed_intraday(const OsaFeedSymbol &s, Timestamp now) {
  const Date today = utc_to_eastern_date(now);
  std::vector<std::pair<std::int64_t, OsaFeedBar>> bars;   // today's, oldest first
  std::vector<int> sods;
  for(const auto &kv : s.minutes) {
    int sod = 0;
    if(utc_to_eastern_date(kv.first * kNsPerSecond, &sod) == today) {
      bars.push_back(kv);
      sods.push_back(sod);
    }
  }
  if(bars.empty()) return J();
  const OsaFeedBar &lastb = bars.back().second;
  const std::int64_t last_ts = bars.back().first;
  const int last_sod = sods.back();
  double last = lastb.c;
  J out = {{"last_bar", eastern_iso(last_ts * kNsPerSecond)}, {"last", r2(last)},
           {"session", last_sod < 9 * 3600 + 30 * 60 ? "pre" : last_sod < 16 * 3600 ? "regular" : "post"},
           {"source", "OSA market feed 5 minute bars"}};
  if(!s.daily.empty()) {
    double prev = s.daily.rbegin()->second.c;
    out["prev_close"] = r2(prev);
    out["change_today_pct"] = prev > 0 ? J(r2((last / prev - 1) * 100)) : J();
  }
  for(int mins : {30, 60}) {
    std::string key = "change_" + std::to_string(mins) + "m_pct";
    out[key] = nullptr;
    for(std::size_t i = bars.size(); i-- > 0;)
      if(bars[i].first <= last_ts - mins * 60) {
        double then = bars[i].second.c;
        if(then > 0) out[key] = r2((last / then - 1) * 100);
        break;
      }
  }
  double open = 0, hi = -1e300, lo = 1e300, pv = 0, vol = 0;
  for(std::size_t i = 0; i < bars.size(); i++) {
    if(sods[i] < 9 * 3600 + 30 * 60 || sods[i] >= 16 * 3600) continue;
    const OsaFeedBar &b = bars[i].second;
    if(open == 0) open = b.o;
    hi = std::max(hi, b.h);
    lo = std::min(lo, b.l);
    pv += (b.h + b.l + b.c) / 3 * b.v;
    vol += b.v;
  }
  if(open > 0) {
    out["open"] = r2(open);
    out["from_open_pct"] = r2((last / open - 1) * 100);
    out["high"] = r2(hi);
    out["low"] = r2(lo);
    out["range_position_pct"] = hi > lo ? J(r1((last - lo) / (hi - lo) * 100)) : J();
    out["volume"] = static_cast<std::int64_t>(std::llround(vol));
    if(vol > 0) {
      double vwap = pv / vol;
      out["vwap"] = r2(vwap);
      out["vs_vwap_pct"] = r2((last / vwap - 1) * 100);
    }
  }
  return out;
}

J osa_inputs() {
  if(standalone()) return J();
  std::ifstream in((fs::path(osa_data_dir()) / "market" / "inputs" / "inputs.json").string());
  if(!in) return J();
  std::stringstream ss;
  ss << in.rdbuf();
  J j = J::parse(ss.str(), nullptr, false);
  return j.is_object() ? j : J();
}

J short_interest(const J &inputs, const std::string &sym) {
  if(!inputs.is_object() || !inputs.contains("symbols") || !inputs["symbols"].is_object()) return J();
  const J &all = inputs["symbols"];
  auto it = all.find(sym);
  if(it == all.end() || !it->is_object()) return J();
  double pct = 0, ratio = 0, fl = 0;
  bool has_pct = number(*it, "shortPercentOfFloat", pct), has_ratio = number(*it, "shortRatio", ratio);
  if(!has_pct && !has_ratio) return J();
  J out = {{"short_pct_of_float", has_pct ? J(r2(pct * 100)) : J()}, {"days_to_cover", has_ratio ? J(r2(ratio)) : J()},
           {"source", "OSA inputs: Yahoo's short interest (reported twice a month)"}};
  if(number(*it, "floatShares", fl)) out["float_shares"] = static_cast<std::int64_t>(std::llround(fl));
  if(inputs.contains("updated") && inputs["updated"].is_string()) out["as_of"] = inputs["updated"];
  return out;
}

J flow_side(const std::vector<QuoteUpdate> &qs) {
  std::int64_t v[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};   // [call, put][at_ask, at_bid, between, unknown]
  for(const QuoteUpdate &q : qs) {
    if(q.volume <= 0) continue;
    int side = 3;
    if(q.last > 0 && (q.bid > 0 || q.ask > 0)) side = q.ask > 0 && q.last >= q.ask ? 0 : q.bid > 0 && q.last <= q.bid ? 1 : 2;
    v[q.contract.right == OptionRight::Call ? 0 : 1][side] += q.volume;
  }
  J out;
  J tags = J::array();
  const char *names[2] = {"call", "put"};
  for(int r = 0; r < 2; r++) {
    std::string n = names[r];
    out[n + "_volume_at_ask"] = v[r][0];
    out[n + "_volume_at_bid"] = v[r][1];
    out[n + "_volume_between"] = v[r][2];
    out[n + "_volume_unknown"] = v[r][3];
    std::int64_t sided = v[r][0] + v[r][1];
    out[n + "s_bought_pct"] = sided > 0 ? J(r1(100.0 * static_cast<double>(v[r][0]) / static_cast<double>(sided))) : J();
    if(v[r][0] >= 200 && v[r][0] >= 2 * v[r][1]) tags.push_back(n + "_buying");
    if(v[r][1] >= 200 && v[r][1] >= 2 * v[r][0]) tags.push_back(n + "_selling");
  }
  out["tags"] = tags;
  out["method"] = "each contract's volume today by its last trade against its quote: at or over the ask bought, at or "
                  "under the bid sold (covered calls and other premium selling); a proxy";
  return out;
}

bool publish_osa_watch(const std::vector<std::string> &underlyings) {
  if(standalone()) return false;
  fs::path dir = fs::path(osa_data_dir()) / "market" / "inputs";
  std::error_code ec;
  if(!fs::is_directory(dir, ec)) return false;
  std::vector<std::string> u = underlyings;
  std::sort(u.begin(), u.end());
  u.erase(std::unique(u.begin(), u.end()), u.end());
  std::string text = "# OOA's watch list (the model cores' underlyings), written by the OOA cores host; OSA's market feed\n"
                     "# follows these too (bars, profile, short interest) for the AI options traders\n";
  for(const std::string &s : u) text += s + "\n";
  fs::path f = dir / "extra_symbols.txt";
  {
    std::ifstream in(f.string());
    std::stringstream ss;
    if(in) ss << in.rdbuf();
    if(in && ss.str() == text) return false;
  }
  fs::path tmp = dir / "extra_symbols.txt.ooa_tmp";
  {
    std::ofstream o(tmp.string(), std::ios::trunc);
    o << text;
    if(!o) return false;
  }
  fs::rename(tmp, f, ec);
  return !ec;
}

// ---- the personal checklist (feed_technicals) ----

namespace {
struct TfBar {
  std::int64_t t = 0;
  double o = 0, h = 0, l = 0, c = 0, v = 0;
};

// An EMA seeded with the simple average of the first n values (NaN before)
std::vector<double> ema_of(const std::vector<double> &x, std::size_t n) {
  std::vector<double> out(x.size(), std::nan(""));
  if(n == 0 || x.size() < n) return out;
  double s = 0;
  for(std::size_t i = 0; i < n; i++) s += x[i];
  double e = s / static_cast<double>(n), k = 2.0 / (static_cast<double>(n) + 1);
  out[n - 1] = e;
  for(std::size_t i = n; i < x.size(); i++) out[i] = e = x[i] * k + e * (1 - k);
  return out;
}

// Wilder's parabolic SAR (0.02 step, 0.2 most) at the last bar; NaN under 5 bars
double sar_of(const std::vector<TfBar> &b) {
  if(b.size() < 5) return std::nan("");
  bool up = b[1].c >= b[0].c;
  double sar = up ? std::min(b[0].l, b[1].l) : std::max(b[0].h, b[1].h);
  double ep = up ? std::max(b[0].h, b[1].h) : std::min(b[0].l, b[1].l), af = 0.02;
  for(std::size_t i = 2; i < b.size(); i++) {
    sar += af * (ep - sar);
    if(up) {
      sar = std::min({sar, b[i - 1].l, b[i - 2].l});
      if(b[i].l < sar) {
        up = false;
        sar = ep;
        ep = b[i].l;
        af = 0.02;
      } else if(b[i].h > ep) {
        ep = b[i].h;
        af = std::min(0.2, af + 0.02);
      }
    } else {
      sar = std::max({sar, b[i - 1].h, b[i - 2].h});
      if(b[i].h > sar) {
        up = true;
        sar = ep;
        ep = b[i].h;
        af = 0.02;
      } else if(b[i].l < ep) {
        ep = b[i].l;
        af = std::min(0.2, af + 0.02);
      }
    }
  }
  return sar;
}

J tf_checklist(const std::vector<TfBar> &b, double vwap) {
  J out = {{"bars", b.size()}};
  if(b.empty()) {
    out["state"] = "no_data";
    out["bull"] = 0;
    out["of"] = 0;
    return out;
  }
  std::vector<double> c;
  for(const TfBar &x : b) c.push_back(x.c);
  const double last = c.back();
  out["close"] = r2(last);
  J checks = J::object();
  auto put = [&](const char *name, double v, bool bull_if_over) {
    if(std::isnan(v)) return;
    out[name] = r2(v);
    checks[name] = bull_if_over ? last > v : last >= v;
  };
  put("ema9", ema_of(c, 9).back(), true);
  put("ema20", ema_of(c, 20).back(), true);
  auto sma = [&](std::size_t n) {
    if(c.size() < n) return std::nan("");
    double s = 0;
    for(std::size_t i = c.size() - n; i < c.size(); i++) s += c[i];
    return s / static_cast<double>(n);
  };
  put("sma50", sma(50), true);
  put("sma200", sma(200), true);
  if(vwap > 0) put("vwap", vwap, true);
  double sar = sar_of(b);
  if(!std::isnan(sar)) {
    out["sar"] = r2(sar);
    checks["sar"] = sar < last;
  }
  if(c.size() >= 34) {   // MACD 12 / 26 / 9
    std::vector<double> e12 = ema_of(c, 12), e26 = ema_of(c, 26), m;
    for(std::size_t i = 25; i < c.size(); i++) m.push_back(e12[i] - e26[i]);
    double sig = ema_of(m, 9).back(), hist = m.back() - sig;
    out["macd"] = std::round(m.back() * 1e4) / 1e4;
    out["macd_hist"] = std::round(hist * 1e4) / 1e4;
    checks["macd"] = hist > 0;
  }
  int bull = 0, of = 0;
  for(auto it = checks.begin(); it != checks.end(); ++it) {
    of++;
    if(it->get<bool>()) bull++;
  }
  out["checks"] = checks;
  out["bull"] = bull;
  out["of"] = of;
  out["state"] = of < 3 ? "no_data" : bull * 3 >= of * 2 ? "bull" : bull * 3 <= of ? "bear" : "mixed";
  return out;
}

std::vector<TfBar> group_bars(const std::vector<TfBar> &b, std::int64_t secs) {
  std::vector<TfBar> out;
  for(const TfBar &x : b) {
    std::int64_t k = x.t / secs * secs;
    if(out.empty() || out.back().t != k) {
      TfBar n = x;
      n.t = k;
      out.push_back(n);
    } else {
      TfBar &o = out.back();
      o.h = std::max(o.h, x.h);
      o.l = std::min(o.l, x.l);
      o.c = x.c;
      o.v += x.v;
    }
  }
  return out;
}
}  // namespace

J feed_technicals(const OsaFeedSymbol &s, Timestamp now) {
  const Date today = utc_to_eastern_date(now);
  std::vector<TfBar> m5;
  double pv = 0, vol = 0, rh = -1e300, rl = 1e300, ro = 0;
  for(const auto &kv : s.minutes) {
    int sod = 0;
    if(!(utc_to_eastern_date(kv.first * kNsPerSecond, &sod) == today)) continue;
    const OsaFeedBar &x = kv.second;
    m5.push_back(TfBar{kv.first, x.o, x.h, x.l, x.c, x.v});
    if(sod >= 9 * 3600 + 30 * 60 && sod < 16 * 3600) {
      if(ro == 0) ro = x.o;
      rh = std::max(rh, x.h);
      rl = std::min(rl, x.l);
      pv += (x.h + x.l + x.c) / 3 * x.v;
      vol += x.v;
    }
  }
  if(m5.empty() && s.daily.empty()) return J();
  double vwap = vol > 0 ? pv / vol : 0;
  J out = {{"source", "OSA market feed bars: the personal checklist (EMA9, EMA20, SMA50, SMA200, VWAP, SAR, MACD)"}};
  J f5 = tf_checklist(m5, vwap);
  if(m5.size() >= 2) {
    f5["last_low"] = r2(m5.back().l);
    f5["prev_low"] = r2(m5[m5.size() - 2].l);
    f5["last_high"] = r2(m5.back().h);
    f5["prev_high"] = r2(m5[m5.size() - 2].h);
  }
  out["5m"] = f5;
  out["15m"] = tf_checklist(group_bars(m5, 900), vwap);
  out["60m"] = tf_checklist(group_bars(m5, 3600), vwap);
  std::vector<TfBar> d;
  std::size_t skip = s.daily.size() > 260 ? s.daily.size() - 260 : 0;
  for(const auto &kv : s.daily) {
    if(skip > 0) {
      skip--;
      continue;
    }
    d.push_back(TfBar{0, kv.second.o, kv.second.h, kv.second.l, kv.second.c, kv.second.v});
  }
  if(ro > 0) d.push_back(TfBar{1, ro, rh, rl, m5.back().c, vol});   // today so far
  J fd = tf_checklist(d, 0);
  if(d.size() >= 15) {   // the average true range of the last 14 days, percent of the price
    double tr = 0;
    for(std::size_t i = d.size() - 14; i < d.size(); i++)
      tr += std::max({d[i].h - d[i].l, std::fabs(d[i].h - d[i - 1].c), std::fabs(d[i].l - d[i - 1].c)});
    if(d.back().c > 0) fd["atr14_pct"] = r2(tr / 14 / d.back().c * 100);
  }
  out["daily"] = fd;
  if(vwap > 0) {
    out["vwap"] = r2(vwap);
    out["session_high"] = r2(rh);
    out["session_low"] = r2(rl);
  }
  return out;
}

}  // namespace ooa
