// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/04/2026
// Date Last Modified: 12/04/2026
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
// The live data parity driver (port step 6b): ooa_prod's AlpacaLiveSource::poll_once (canned HTTP answers from a
// fixture folder, a scripted clock), the unusual options activity tracker and the quote recorder, on the cases
// python/ooa/parity/live_cases.py writes. Every HTTP call, record, error and counter is printed; the shared feed,
// activity files and recorder stores are left in the case's folders for the gate to compare.
//
//   ooa_live_parity CASE FIXTURES
//
// CASE lines (tab separated): cfg KEY VALUE | under A,B | requested A,B | keep SYM LO HI | oi OCC N |
// poll NS | activity DIR NS | record NS HELD1,HELD2 | dump DIR (the recorder's day store, every record)
// Fixtures: stock_<SYM>.json, batch_<SYMS>.json, opt_<SYM>_<TOKEN|first>.json; a missing file answers 404.
// ----------------------------------------------------------- //
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "alpaca.h"
#include "calendar.h"
#include "chain_store.h"
#include "json_writer.h"
#include "options_activity.h"
#include "quote_recorder.h"

using namespace ooa;

namespace {
std::vector<std::string> split(const std::string &s, char c) {
  std::vector<std::string> v;
  std::string cur;
  std::istringstream is(s);
  while(std::getline(is, cur, c))
    if(!cur.empty()) v.push_back(cur);
  return v;
}
std::string slurp(const std::string &p, bool &ok) {
  std::ifstream in(p);
  ok = static_cast<bool>(in);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}
std::string param(const std::string &url, const std::string &k) {
  std::size_t p = url.find("&" + k + "=");
  if(p == std::string::npos) return "";
  p += k.size() + 2;
  std::size_t e = url.find('&', p);
  return url.substr(p, e == std::string::npos ? std::string::npos : e - p);
}
void print_record(const MarketRecord &r) {
  std::printf("  %s,%s,%lld\n", r.csv().c_str(), r.aggressor ? std::string(1, r.aggressor).c_str() : "", static_cast<long long>(r.last_size));
}
}  // namespace

int main(int argc, char **argv) {
  if(argc != 3) return 64;
  std::string fx = argv[2];
  HttpGet get = [&](const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers, std::string &body,
                    std::string &why) -> int {
    std::printf("GET %s (%zu headers)\n", url.c_str(), headers.size());
    std::string file;
    const std::string base = "https://data.alpaca.markets";
    std::string path = url.substr(base.size());
    if(path.rfind("/v2/stocks/snapshots?symbols=", 0) == 0) file = "batch_" + path.substr(29);
    else if(path.rfind("/v2/stocks/", 0) == 0) file = "stock_" + path.substr(11, path.find("/snapshot") - 11);
    else if(path.rfind("/v1beta1/options/snapshots/", 0) == 0) {
      std::string sym = path.substr(27, path.find('?') - 27);
      std::string tok = param(url, "page_token");
      file = "opt_" + sym + "_" + (tok.empty() ? "first" : tok);
    }
    bool ok = false;
    body = slurp(fx + "/" + file + ".json", ok);
    if(!ok) {
      if(file.rfind("stock_DOWN", 0) == 0) {
        why = "connection refused";
        return 0;
      }
      body = "{\"message\": \"not found\"}";
      return 404;
    }
    return 200;
  };
  Timestamp clock_now = 0;
  AlpacaConfig cfg;
  std::ifstream in(argv[1]);
  std::string line;
  std::vector<std::string> lines;
  while(std::getline(in, line)) lines.push_back(line);
  for(const std::string &l : lines) {
    auto w = split(l, '\t');
    if(w.size() < 3 || w[0] != "cfg") continue;
    const std::string &k = w[1], &v = w[2];
    if(k == "feed") cfg.feed = v;
    else if(k == "max_days") cfg.max_days = std::atoi(v.c_str());
    else if(k == "strike_pct") cfg.strike_pct = std::atof(v.c_str());
    else if(k == "stock_batch") cfg.stock_batch = std::atoi(v.c_str());
    else if(k == "request_poll_seconds") cfg.request_poll_seconds = std::atoi(v.c_str());
    else if(k == "request_strike_pct") cfg.request_strike_pct = std::atof(v.c_str());
    else if(k == "osa_bars_dir") cfg.osa_bars_dir = v;
    else if(k == "shared_dir") cfg.shared_dir = v;
    else if(k == "poll_seconds") cfg.poll_seconds = std::atoi(v.c_str());
    else if(k == "max_pages") cfg.max_pages = std::atoi(v.c_str());
    else if(k == "bar_max_age_sec") cfg.bar_max_age_sec = std::atoi(v.c_str());
  }
  AlpacaLiveSource src(cfg, get, [&] { return clock_now; });
  ActivityTracker activity;
  RecorderConfig rc;
  rc.min_free_gb = 0;
  std::unique_ptr<QuoteRecorder> recorder;
  std::map<std::string, std::int64_t> oi;
  std::map<std::string, std::pair<double, double>> keep;
  for(const std::string &l : lines) {
    auto w = split(l, '\t');
    if(w.empty() || w[0] == "cfg") continue;
    if(w[0] == "under") src.set_underlyings(w.size() > 1 ? split(w[1], ',') : std::vector<std::string>{});
    else if(w[0] == "requested") {
      auto v = w.size() > 1 ? split(w[1], ',') : std::vector<std::string>{};
      src.set_requested(std::set<std::string>(v.begin(), v.end()));
    } else if(w[0] == "keep" && w.size() >= 4) {
      keep[w[1]] = {std::atof(w[2].c_str()), std::atof(w[3].c_str())};
      src.set_keep_strikes(keep);
    } else if(w[0] == "oi" && w.size() >= 3) {
      oi[w[1]] = std::atoll(w[2].c_str());
      src.set_open_interest(oi);
    } else if(w[0] == "recorder" && w.size() >= 2) {
      rc.dir = w[1];
      recorder.reset(new QuoteRecorder(rc));
    } else if(w[0] == "poll" && w.size() >= 2) {
      clock_now = std::atoll(w[1].c_str());
      std::vector<MarketRecord> rows = src.poll_once();
      std::printf("poll %s: %zu records, polls %d, errors %d, stock calls %d, option calls %d, from osa %d, skipped requested %d\n",
                  eastern_iso(clock_now).c_str(), rows.size(), src.polls(), src.errors(), src.stock_calls(), src.option_calls(),
                  src.prices_from_osa(), src.skipped_requested());
      std::printf("  last error: %s\n", src.last_error().c_str());
      for(const MarketRecord &r : rows) {
        print_record(r);
        activity.observe(r);
        if(recorder) recorder->observe(r);
      }
    } else if(w[0] == "activity" && w.size() >= 3) {
      std::printf("activity write %d\n", activity.write(w[1], std::atoll(w[2].c_str())) ? 1 : 0);
    } else if(w[0] == "record" && w.size() >= 2 && recorder) {
      auto held = w.size() > 2 ? split(w[2], ',') : std::vector<std::string>{};
      int n = recorder->flush(std::atoll(w[1].c_str()), std::set<std::string>(held.begin(), held.end()));
      std::printf("record %d rows (total %lld) note '%s'\n", n, static_cast<long long>(recorder->rows_written()), recorder->last_note().c_str());
    } else if(w[0] == "dump" && w.size() >= 2) {
      ChainStore store;
      std::string err;
      if(!store.open(w[1], false, &err)) {
        std::printf("dump: %s\n", err.empty() ? "cannot open" : "no store");
        continue;
      }
      DbReplaySource db(store);
      MarketRecord r;
      int n = 0;
      std::printf("dump %s\n", w[1].substr(w[1].rfind('/') + 1).c_str());
      while(db.next(r)) {
        std::printf("  %s\n", r.csv().c_str());
        n++;
      }
      std::printf("  %d rows\n", n);
    }
  }
  return 0;
}
