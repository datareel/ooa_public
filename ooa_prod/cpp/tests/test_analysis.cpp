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
// Phase 5: the vol surface (recovering a known smile, total-variance interpolation across expiries, the
// calendar check), Greek P&L attribution (parts sum to the total; small moves leave a small residual), what-if
// scenarios, the options flow read and the example strategy, the web UI and the surface / what-if endpoints.
// ----------------------------------------------------------- //
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "analytics.h"
#include "bsm.h"
#include "http_api.h"
#include "inputs.h"
#include "scenario.h"
#include "strategy.h"
#include "test_main.h"
#include "vol_surface.h"

using namespace scen;
using namespace ooa::pricing;

namespace {
bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
#define CHECK_NEAR(a, b, tol)                                                                                    \
  do {                                                                                                           \
    double _a = (a), _b = (b);                                                                                   \
    if(!near(_a, _b, (tol))) {                                                                                   \
      char _m[256];                                                                                              \
      std::snprintf(_m, sizeof(_m), "%s ~ %s (%.10g vs %.10g, tol %g)", #a, #b, _a, _b, double(tol));            \
      ooa_test::fail(__FILE__, __LINE__, _m);                                                                    \
    }                                                                                                            \
  } while(0)

// A known surface: vol(k, t) = 0.20 + 0.05 * t - 0.10 * k (skew), priced into quotes with a 1-cent-wide market
double true_vol(double k, double t) { return 0.20 + 0.05 * t - 0.10 * k; }

std::vector<QuoteUpdate> quotes_from(double spot, double r, Timestamp now, const std::vector<Date> &exps,
                                     const std::vector<double> &strikes) {
  std::vector<QuoteUpdate> out;
  for(const Date &e : exps)
    for(double k : strikes)
      for(OptionRight right : {OptionRight::Call, OptionRight::Put}) {
        QuoteUpdate q;
        q.contract = OccSymbol{"XYZ", e, right, static_cast<std::int64_t>(std::llround(k * 1000))};
        double t = years_to_expiry(now, default_contract(q.contract));
        double f = spot * std::exp(r * t), lk = std::log(k / f);
        double p = bsm_price(BsmInputs{spot, k, t, r, 0, true_vol(lk, t), right});
        // Mid exactly at the model price (in $0.0001 units)
        Price mid = static_cast<Price>(std::llround(p * 10000));
        q.bid = mid - 50;
        q.ask = mid + 50;
        q.volume = 100;
        if(q.bid > 0) out.push_back(q);
      }
  return out;
}
}  // namespace

TEST(surface_recovers_a_known_smile) {
  Timestamp now = et("2026-12-01T10:00:00");
  std::vector<Date> exps = {Date{2026, 12, 18}, Date{2027, 1, 15}, Date{2027, 3, 19}};
  std::vector<double> strikes = {80, 90, 95, 100, 105, 110, 120};
  VolSurface s = build_surface("XYZ", quotes_from(100, 0.04, now, exps, strikes), 100, now, 0.04);
  CHECK_EQ(s.smiles.size(), std::size_t(3));
  int points = 0;
  for(const Smile &sm : s.smiles)
    for(const SmilePoint &p : sm.points) {
      points++;
      CHECK_NEAR(p.iv, true_vol(p.k, sm.t), 2e-4);   // the 0.0001 price rounding moves IV a little
      CHECK((p.right == 'P') == (p.strike < sm.forward));
    }
  CHECK(points >= 18);
  CHECK_EQ(s.calendar_check(), std::string(""));
}

TEST(total_variance_interpolation) {
  // Two flat smiles: 0.20 at t = 0.1 and 0.30 at t = 0.5. At t = 0.3, total variance is halfway:
  // w = 0.004 + (0.045 - 0.004) x 0.5 = 0.0245 -> vol = sqrt(0.0245 / 0.3) = 0.285774
  VolSurface s;
  s.spot = 100;
  Smile a, b;
  a.t = 0.1;
  a.forward = 100;
  a.points = {{90, std::log(0.9), 0.20, 'P'}, {110, std::log(1.1), 0.20, 'C'}};
  b.t = 0.5;
  b.forward = 100;
  b.points = {{90, std::log(0.9), 0.30, 'P'}, {110, std::log(1.1), 0.30, 'C'}};
  s.smiles = {a, b};
  CHECK_NEAR(s.iv(100, 0.3), std::sqrt(0.0245 / 0.3), 1e-12);
  CHECK_NEAR(s.iv(100, 0.1), 0.20, 1e-12);
  CHECK_NEAR(s.iv(100, 0.05), 0.20, 1e-12);   // before the first expiry: its vol
  CHECK_NEAR(s.iv(100, 2.0), 0.30, 1e-12);    // after the last: its vol
  // Inside a smile: linear in k between strikes, flat outside
  Smile c;
  c.t = 0.25;
  c.forward = 100;
  c.points = {{90, std::log(0.9), 0.30, 'P'}, {100, 0.0, 0.25, 'C'}, {110, std::log(1.1), 0.22, 'C'}};
  CHECK_NEAR(c.iv_at_k(std::log(0.9) / 2), 0.275, 1e-12);
  CHECK_NEAR(c.iv_at_strike(70), 0.30, 1e-12);
  CHECK_NEAR(c.iv_at_strike(130), 0.22, 1e-12);
  // Total variance falling with time is flagged
  s.smiles[1].points[0].iv = 0.05;
  CHECK(!s.calendar_check().empty());
}

TEST(attribution_sums_to_total) {
  ModelPosition call{"XYZ C100", false, OptionRight::Call, 100, 3, 100};
  ModelPosition put{"XYZ P95", false, OptionRight::Put, 95, -2, 100};
  ModelPosition stock{"S:XYZ", true, OptionRight::Call, 0, 200, 1};
  MarketState s0{100, 0.30, 0.25, 0.04, 0}, s1{101.5, 0.31, 0.25 - 1.0 / 365, 0.04, 0};
  Attribution total;
  for(const ModelPosition &p : {call, put, stock}) {
    Attribution a = attribute(p, s0, s1);
    // The parts and the residual are the total exactly (to rounding)
    CHECK_NEAR(a.explained() + a.residual, a.total, 1e-9 * (1 + std::fabs(a.total)));
    // A one-day, 1.5% spot, 1 vol point move: the Greeks explain all but a sliver
    CHECK(std::fabs(a.residual) <= 0.01 * std::fabs(a.total) + 0.05);
    total += a;
  }
  CHECK_NEAR(total.explained() + total.residual, total.total, 1e-9 * (1 + std::fabs(total.total)));
  double direct = 0;
  for(const ModelPosition &p : {call, put, stock}) direct += model_value(p, s1) - model_value(p, s0);
  CHECK_NEAR(total.total, direct, 1e-9);
  // Signs: a long call gains on spot and vol and loses to time
  Attribution c = attribute(call, s0, s1);
  CHECK(c.delta > 0 && c.gamma > 0 && c.vega > 0 && c.theta < 0);
  // Stock: all delta
  Attribution st = attribute(stock, s0, s1);
  CHECK_NEAR(st.delta, 200 * 1.5, 1e-9);
  CHECK_NEAR(st.residual, 0, 1e-9);
}

TEST(what_if_scenarios) {
  std::vector<ModelPosition> book = {{"C", false, OptionRight::Call, 100, 1, 100}, {"P", false, OptionRight::Put, 100, 1, 100}};
  std::vector<MarketState> now = {{100, 0.25, 0.5, 0.03, 0}, {100, 0.25, 0.5, 0.03, 0}};
  auto g = what_if(book, now, {-10, 0, 10}, {-5, 0, 5}, 0);
  CHECK_EQ(g.size(), std::size_t(9));
  CHECK_NEAR(g[4].pnl, 0, 1e-9);                     // no shift
  CHECK(g[7].by_position[0] > 0 && g[1].by_position[0] < 0);   // the call gains up, loses down
  CHECK(g[3].pnl < g[5].pnl);                        // a long straddle gains with vol
  CHECK(g[1].pnl > 0 && g[7].pnl > 0);               // and on big moves either way (vol unchanged)
  auto later = what_if(book, now, {0}, {0}, 30);
  CHECK(later[0].pnl < 0);                           // 30 days of decay
}

TEST(options_read_tags) {
  Timestamp now = et("2026-12-14T10:00:00");
  auto q = [&](const char *occ, std::int64_t vol) {
    QuoteUpdate u;
    u.contract = *parse_occ(occ);
    u.bid = 100;
    u.ask = 200;
    u.volume = vol;
    return u;
  };
  std::vector<QuoteUpdate> qs = {q("XYZ261218C00100000", 900), q("XYZ261218C00105000", 400), q("XYZ261218P00095000", 200),
                                 q("XYZ270319C00100000", 5000)};   // beyond 30 days: not counted
  OptionsRead r = options_read(qs, usd("101"), now);
  CHECK_EQ(r.call_volume, std::int64_t(1300));
  CHECK_EQ(r.put_volume, std::int64_t(200));
  CHECK_EQ(r.tag, std::string("heavy_calls"));
  CHECK_NEAR(r.call_put_ratio, 6.5, 1e-12);
  CHECK_EQ(r.near_tag, std::string("heavy_calls"));
  CHECK_EQ(r.top_call.to_compact(), std::string("XYZ261218C00100000"));
  CHECK_EQ(r.ntm_calls, std::int64_t(1300));
  CHECK_EQ(read_tag(100, 100), std::string("thin"));
  CHECK_EQ(read_tag(400, 600), std::string("balanced"));
  CHECK_EQ(read_tag(200, 900), std::string("heavy_puts"));
}

TEST(flow_strategy_enters_and_exits_with_decisions) {
  // Heavy call volume near the money: the strategy buys the nearest-expiry call (>2 days out) nearest the price,
  // records the read in the decision, and sells when the mark is up 50%
  Run r(base_config(), et("2026-12-14T09:30:00"));
  FlowStrategy flow({"XYZ"}, 30);
  attach_strategy(r.session, flow);
  VectorSource src({opt("2026-12-14T10:00:00", "XYZ261218C00100000", "2.00", "2.10", 10, 10, 1000, 1500),
                    opt("2026-12-14T10:00:00", "XYZ261218C00105000", "0.80", "0.90", 10, 10, 1000, 600),
                    opt("2026-12-14T10:00:00", "XYZ261218P00095000", "0.50", "0.60", 10, 10, 1000, 300),
                    und("2026-12-14T10:00:01", "XYZ", "100.40"),
                    opt("2026-12-15T10:00:00", "XYZ261218C00100000", "3.30", "3.40", 10, 10, 1000, 2500),
                    und("2026-12-15T10:00:01", "XYZ", "103.00")});
  r.session.run(src, et("2026-12-15T12:00:00"));
  auto fills = r.events("fill");
  CHECK_EQ(fills.size(), std::size_t(2));
  if(fills.size() == 2) {
    CHECK(fills[0].find("\"intent\": \"BTO\"") != std::string::npos);
    CHECK(fills[0].find("\"signal\": \"heavy_calls\"") != std::string::npos);
    CHECK(fills[0].find("\"call_put_ratio\": \"7\"") != std::string::npos);
    CHECK(fills[0].find("\"oi_change\": \"unknown\"") != std::string::npos);
    CHECK(fills[1].find("\"exit\": \"target +50%\"") != std::string::npos);
  }
  CHECK_EQ(money_text(r.session.account().realized), std::string("120"));   // 2.10 -> 3.30
  CHECK(r.session.violations().empty());
}

TEST(web_ui_and_analysis_endpoints) {
  std::ostringstream j;
  Session s(base_config(), j, et("2026-12-01T09:30:00"));
  Timestamp now = et("2026-12-01T10:00:00");
  std::vector<MarketRecord> rows = {und("2026-12-01T10:00:00", "XYZ", "100")};
  for(const QuoteUpdate &q : quotes_from(100, 0.04, now, {Date{2026, 12, 18}, Date{2027, 1, 15}}, {90, 100, 110})) {
    MarketRecord m;
    m.ts = now;
    m.kind = MarketRecord::Kind::Option;
    m.contract = q.contract;
    m.underlying = "XYZ";
    m.bid = q.bid;
    m.ask = q.ask;
    m.bid_size = m.ask_size = 10;
    m.volume = 100;
    rows.push_back(m);
  }
  s.schedule_order(et("2026-12-01T10:00:01"), order("BTO", "XYZ261218C00100000", 1));
  VectorSource src(rows);
  s.run(src, et("2026-12-01T11:00:00"));
  auto call = [&](const char *target, const std::string &web) {
    HttpRequest r;
    r.method = "GET";
    std::string t = target;
    auto q = t.find('?');
    r.target = t;
    r.path = t.substr(0, q);
    r.query = q == std::string::npos ? "" : t.substr(q + 1);
    return api_handle(s, r, web);
  };
  HttpResponse sf = call("/api/surface?underlying=XYZ", "");
  CHECK_EQ(sf.status, 200);
  CHECK(sf.body.find("\"calendar_check\": \"ok\"") != std::string::npos);
  CHECK(sf.body.find("\"expiry\": \"2027-01-15\"") != std::string::npos);
  HttpResponse wi = call("/api/whatif?spot=-5,0,5&vol=0", "");
  CHECK_EQ(wi.status, 200);
  CHECK(wi.body.find("\"positions\": 1") != std::string::npos);
  // The web folder is served (the UI page)
  const char *src_dir = std::getenv("OOA_WEB_DIR");
  if(src_dir && *src_dir) {
    HttpResponse page = call("/", src_dir);
    CHECK_EQ(page.status, 200);
    CHECK(page.content_type.find("text/html") == 0);
    CHECK(page.body.find("<title>OOA Monitor</title>") != std::string::npos);
    CHECK_EQ(call("/../CMakeLists.txt", src_dir).status, 400);
  }
}

int main() { return ooa_test::run_all(); }
