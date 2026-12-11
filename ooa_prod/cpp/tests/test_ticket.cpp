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
// Phase 6 (no GUI): the ticket payoff math and the API endpoints the C++ windows use: preview, replace, chain IV and
// delta, Greeks, daily history, attribution since the close, activity, the book's payoff.
// ----------------------------------------------------------- //
#include <cmath>

#include "http_api.h"
#include "scenario.h"
#include "strategies.h"
#include "test_main.h"
#include "ticket.h"

using namespace scen;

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

PayoffLeg leg(OptionRight r, double k, double qty, double entry, double t_after = 0) {
  PayoffLeg l;
  l.right = r;
  l.strike = k;
  l.qty = qty;
  l.entry = entry;
  l.t_after = t_after;
  return l;
}

HttpResponse call(Session &s, const char *method, const std::string &target, const std::string &body = "") {
  HttpRequest r;
  r.method = method;
  r.target = target;
  auto q = target.find('?');
  r.path = target.substr(0, q);
  r.query = q == std::string::npos ? "" : target.substr(q + 1);
  r.body = body;
  return api_handle(s, r, "");
}

const char *C100 = "XYZ261218C00100000";
const char *C105 = "XYZ261218C00105000";
const char *P95 = "XYZ261218P00095000";
}  // namespace

TEST(payoff_long_call_and_vertical) {
  // Long 1 call 100 at 2.10: max loss -210, unbounded profit, breakeven 102.10
  PayoffSummary a = summarize({leg(OptionRight::Call, 100, 1, 2.10)}, 60, 140);
  CHECK_NEAR(a.max_loss, -210, 1e-9);
  CHECK(a.unbounded_profit && !a.unbounded_loss);
  CHECK_EQ(a.breakevens.size(), std::size_t(1));
  if(!a.breakevens.empty()) CHECK_NEAR(a.breakevens[0], 102.10, 1e-6);
  // Bull call spread 100/105 for 2.10 debit: max profit (5 - 2.10) x 100 = 290, max loss -210, bounded
  PayoffSummary v = summarize({leg(OptionRight::Call, 100, 1, 4.10), leg(OptionRight::Call, 105, -1, 2.00)}, 60, 140);
  CHECK_NEAR(v.max_profit, 290, 1e-9);
  CHECK_NEAR(v.max_loss, -210, 1e-9);
  CHECK(!v.unbounded_profit && !v.unbounded_loss);
  CHECK_NEAR(payoff_at({leg(OptionRight::Call, 100, 1, 4.10), leg(OptionRight::Call, 105, -1, 2.00)}, 103), 90, 1e-9);
}

TEST(payoff_condor_straddle_calendar) {
  // Iron condor 90/95 puts, 110/120 calls for a 1.50 credit: max profit 150, max loss (10 - 1.50) x 100 = -850
  std::vector<PayoffLeg> ic = {leg(OptionRight::Put, 90, 1, 0.60), leg(OptionRight::Put, 95, -1, 1.20),
                               leg(OptionRight::Call, 110, -1, 1.10), leg(OptionRight::Call, 120, 1, 0.20)};
  PayoffSummary c = summarize(ic, 50, 160);
  CHECK_NEAR(c.max_profit, 150, 1e-9);
  CHECK_NEAR(c.max_loss, -850, 1e-9);
  CHECK_EQ(c.breakevens.size(), std::size_t(2));
  // Short straddle: unbounded loss
  PayoffSummary st = summarize({leg(OptionRight::Call, 100, -1, 3), leg(OptionRight::Put, 100, -1, 3)}, 50, 150);
  CHECK(st.unbounded_loss);
  CHECK_NEAR(st.max_profit, 600, 1e-9);
  // Calendar at the near expiry: the far leg is valued by BSM (worth more than intrinsic at the strike)
  std::vector<PayoffLeg> cal = {leg(OptionRight::Call, 100, -1, 2.00), leg(OptionRight::Call, 100, 1, 4.00, 28.0 / 365)};
  CHECK(payoff_at(cal, 100) > 0);                       // peak near the strike
  CHECK(payoff_at(cal, 100) > payoff_at(cal, 120));     // and falls away from it
  CHECK(!summarize(cal, 60, 140).unbounded_loss);
}

TEST(preview_and_replace_endpoints) {
  std::ostringstream j;
  SessionConfig cfg = base_config();
  cfg.account_type = "margin";
  Session s(cfg, j, et("2026-12-14T09:30:00"));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "100"), opt("2026-12-14T10:00:00", C100, "2.00", "2.10"),
                    opt("2026-12-14T10:00:00", C105, "0.80", "0.90"), opt("2026-12-14T10:00:00", P95, "2.00", "2.10")});
  s.run(src, et("2026-12-14T11:00:00"));
  // BTO 1 call at the 2.10 ask: cash -210.65, buying power falls by it (no margin on a long option)
  HttpResponse p = call(s, "POST", "/api/preview", R"({"intent": "BTO", "symbol": "XYZ261218C00100000", "qty": 1})");
  CHECK_EQ(p.status, 200);
  CHECK(p.body.find("\"ok\": true") != std::string::npos);
  CHECK(p.body.find("\"price\": 2.1") != std::string::npos);
  CHECK(p.body.find("\"cash_change\": -210.65") != std::string::npos);
  CHECK(p.body.find("\"buying_power_before\": 100000") != std::string::npos);
  CHECK(p.body.find("\"unbounded_profit\": true") != std::string::npos);
  // STO 1 put: the requirement after = (mark 2.05 + max(20 - 5, 9.5)) x 100 = 1705
  HttpResponse q = call(s, "POST", "/api/preview", R"({"intent": "STO", "symbol": "XYZ261218P00095000", "qty": 1})");
  CHECK(q.body.find("\"requirement_before\": 0") != std::string::npos);
  CHECK(q.body.find("\"requirement_after\": 1705") != std::string::npos);
  CHECK(q.body.find("\"delta\"") != std::string::npos);
  // A vertical: net debit 2.10 - 0.80 = 1.30; defined risk
  HttpResponse v = call(s, "POST", "/api/preview",
                        R"({"legs": [{"intent": "BTO", "symbol": "XYZ261218C00100000"}, {"intent": "STO", "symbol": "XYZ261218C00105000"}], "qty": 1})");
  CHECK(v.body.find("\"net\": 1.3") != std::string::npos);
  CHECK(v.body.find("\"max_profit\": 370") != std::string::npos);   // (5 - 1.30) x 100
  CHECK(v.body.find("\"max_loss\": -130") != std::string::npos);
  // A preview that would be rejected says why, and places nothing
  HttpResponse bad = call(s, "POST", "/api/preview", R"({"intent": "STC", "symbol": "XYZ261218C00100000", "qty": 1})");
  CHECK(bad.body.find("\"ok\": false") != std::string::npos);
  CHECK(bad.body.find("not enough long contracts") != std::string::npos);
  CHECK(s.orders().empty());
  // Replace: a working limit order gets a new limit (cancel + new order)
  HttpResponse o = call(s, "POST", "/api/order", R"({"intent": "BTO", "symbol": "XYZ261218C00105000", "qty": 2, "limit": "0.50", "tif": "GTC"})");
  CHECK(o.body.find("\"state\": \"accepted\"") != std::string::npos);
  HttpResponse r = call(s, "POST", "/api/replace", R"({"order_id": 1, "limit": "0.90"})");
  CHECK_EQ(r.status, 200);
  CHECK(r.body.find("\"order_id\": 2") != std::string::npos);
  CHECK(r.body.find("\"state\": \"filled\"") != std::string::npos);   // 0.90 >= the 0.90 ask
  CHECK(s.order(1)->state == OrderState::Cancelled);
  HttpResponse r2 = call(s, "POST", "/api/replace", R"({"order_id": 1, "limit": "0.95"})");
  CHECK_EQ(r2.status, 422);
  CHECK(s.violations().empty());
}

TEST(window_data_endpoints) {
  std::ostringstream j;
  Session s(base_config(), j, et("2026-12-14T09:30:00"));
  s.schedule_order(et("2026-12-14T10:00:01"), order("BTO", C100, 2));
  VectorSource src({und("2026-12-14T10:00:00", "XYZ", "100"), opt("2026-12-14T10:00:00", C100, "2.00", "2.10"),
                    opt("2026-12-14T10:00:00", P95, "0.40", "0.45"), und("2026-12-15T10:00:00", "XYZ", "101.5"),
                    opt("2026-12-15T10:00:00", C100, "2.60", "2.70")});
  s.run(src, et("2026-12-15T11:00:00"));
  HttpResponse ch = call(s, "GET", "/api/chain?underlying=XYZ");
  CHECK(ch.body.find("\"iv\": 0.") != std::string::npos);
  CHECK(ch.body.find("\"delta\": 0.") != std::string::npos);
  HttpResponse g = call(s, "GET", "/api/greeks");
  CHECK(g.body.find("\"instrument\": \"O:XYZ261218C00100000\"") != std::string::npos);
  CHECK(g.body.find("\"total\"") != std::string::npos);
  HttpResponse h = call(s, "GET", "/api/history");
  CHECK(h.body.find("\"date\": \"2026-12-14\"") != std::string::npos);
  HttpResponse at = call(s, "GET", "/api/attribution");
  CHECK(at.body.find("\"since\": \"2026-12-14\"") != std::string::npos);
  CHECK(at.body.find("O:XYZ261218C00100000") != std::string::npos);
  HttpResponse ac = call(s, "GET", "/api/activity");
  CHECK(ac.body.find("\"event\": \"fill\"") != std::string::npos);
  HttpResponse pf = call(s, "GET", "/api/payoff");
  CHECK(pf.body.find("\"horizon\": \"2026-12-18\"") != std::string::npos);
  CHECK(pf.body.find("\"max_loss\": -420") != std::string::npos);   // the basis 2 x 2.10 x 100 (fees are booked apart)
  CHECK(s.violations().empty());
}

int main() { return ooa_test::run_all(); }
