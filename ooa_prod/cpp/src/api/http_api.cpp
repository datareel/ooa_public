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
// The local HTTP JSON API (see http_api.h).
// ----------------------------------------------------------- //
#include "gxdlcode.h"

#include "http_api.h"

#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "calendar.h"
#include "ticket.h"
#include "gxsocket.h"
#include "nlohmann/json.hpp"
#include "analytics.h"
#include "inputs.h"
#include "iv.h"
#include "strategies.h"
#include "vol_surface.h"
#include "thrpool.h"

namespace fs = std::filesystem;

namespace ooa {

namespace {

std::string url_decode(const std::string &s) {
  std::string out;
  for(std::size_t i = 0; i < s.size(); i++) {
    if(s[i] == '+') out += ' ';
    else if(s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
      out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

HttpResponse json(int status, const std::string &body) { return HttpResponse{status, "application/json", body}; }
HttpResponse error(int status, const std::string &why) { return json(status, JsonObj().add("error", why).dump()); }

JsonObj account_json(const AccountSummary &a) {
  JsonObj o;
  o.add("account", a.type)
      .money("cash", a.cash)
      .money("collateral", a.collateral)
      .money("reserved", a.reserved)
      .money("buying_power", a.buying_power)
      .money("market_value", a.market_value)
      .money("equity", a.equity)
      .money("realized", a.realized)
      .money("unrealized", a.unrealized)
      .money("fees", a.fees)
      .add("model_marks", a.model_marks);
  if(a.type == "margin")
    o.money("initial_requirement", a.initial_requirement)
        .money("maintenance_requirement", a.maintenance_requirement)
        .money("excess", a.excess)
        .add("margin_call", a.margin_call);
  return o;
}

JsonObj quote_json(const QuoteUpdate &q) {
  return JsonObj()
      .add("symbol", q.contract.to_compact())
      .add("root", q.contract.root)
      .add("expiry", date_text(q.contract.expiry))
      .add("right", q.contract.right == OptionRight::Call ? "C" : "P")
      .money("strike", q.contract.strike_milli * 10)
      .money("bid", q.bid)
      .money("ask", q.ask)
      .add("bid_size", q.bid_size)
      .add("ask_size", q.ask_size)
      .money("last", q.last)
      .add("volume", q.volume)
      .add("open_interest", q.open_interest);
}

bool money_field(const nlohmann::json &j, const char *k, Price &out) {
  if(!j.contains(k) || j[k].is_null()) return true;
  std::string v = j[k].is_string() ? j[k].get<std::string>() : j[k].dump();
  return parse_money(v, out);
}

std::string content_type_of(const std::string &path) {
  auto ends = [&](const char *e) { return path.size() >= std::strlen(e) && path.compare(path.size() - std::strlen(e), std::string::npos, e) == 0; };
  if(ends(".html")) return "text/html; charset=utf-8";
  if(ends(".js")) return "text/javascript; charset=utf-8";
  if(ends(".css")) return "text/css; charset=utf-8";
  if(ends(".json")) return "application/json";
  if(ends(".svg")) return "image/svg+xml";
  return "application/octet-stream";
}

// An order from the API's JSON ("" when it reads, else why)
std::string order_from_json(const nlohmann::json &j, OrderSubmit &o) {
  o.intent = j.value("intent", std::string());
  o.quantity = j.contains("qty") && j["qty"].is_number() ? j["qty"].get<std::int64_t>() : 0;
  o.type = j.value("type", std::string());
  o.tif = j.value("tif", std::string("DAY"));
  o.tag = j.value("tag", std::string());
  if(!money_field(j, "limit", o.limit) || !money_field(j, "stop", o.stop)) return "bad limit or stop";
  if(j.contains("legs") && j["legs"].is_array() && !j["legs"].empty()) {
    for(const auto &l : j["legs"]) {
      auto occ = parse_occ(l.value("symbol", std::string()));
      if(!occ) return "bad leg symbol";
      o.legs.push_back(OrderLegSpec{*occ, l.value("intent", std::string()), l.value("ratio", 1)});
    }
    o.intent = "COMBO";
    o.contract = o.legs.front().contract;
  } else {
    auto occ = parse_occ(j.value("symbol", std::string()));
    if(!occ) return "symbol must be an OCC option symbol";
    o.contract = *occ;
  }
  if(j.contains("decision") && j["decision"].is_object())
    for(auto it = j["decision"].begin(); it != j["decision"].end(); ++it)
      o.decision.emplace_back(it.key(), it.value().is_string() ? it.value().get<std::string>() : it.value().dump());
  return "";
}

JsonObj payoff_json(const PayoffSummary &ps) {
  JsonArr be, curve;
  for(double b : ps.breakevens) be.raw(json_double(b));
  std::size_t step = std::max<std::size_t>(1, ps.curve.size() / 120);
  for(std::size_t i = 0; i < ps.curve.size(); i += step)
    curve.raw("[" + json_double(ps.curve[i].first) + ", " + json_double(ps.curve[i].second) + "]");
  JsonObj o;
  o.add("max_profit", ps.max_profit).add("max_loss", ps.max_loss).add("unbounded_profit", ps.unbounded_profit)
      .add("unbounded_loss", ps.unbounded_loss).add("breakevens", be).add("curve", curve);
  return o;
}

}  // namespace

std::string HttpRequest::param(const std::string &name) const {
  std::istringstream is(query);
  std::string kv;
  while(std::getline(is, kv, '&')) {
    auto eq = kv.find('=');
    if(url_decode(kv.substr(0, eq)) == name) return eq == std::string::npos ? "" : url_decode(kv.substr(eq + 1));
  }
  return "";
}

namespace {
HttpResponse api_route(Session &s, const HttpRequest &req, const std::string &web_dir);
}

// A request whose JSON has a field of the wrong type (an "intent" that is a number, a leg that is not an object)
// makes nlohmann::json throw: that is the caller's bad request, never an end to the API (the accept loop runs on
// one pool task, so an exception there stopped all serving; 12/09/2026 release review)
HttpResponse api_handle(Session &s, const HttpRequest &req, const std::string &web_dir) {
  try {
    return api_route(s, req, web_dir);
  } catch(const std::exception &) {
    return error(400, "bad request");   // one fixed text: the Python twin's errors are worded differently
  }
}

namespace {
HttpResponse api_route(Session &s, const HttpRequest &req, const std::string &web_dir) {
  const std::string &p = req.path;
  if(req.method == "GET" && p.rfind("/api/", 0) == 0) {
    std::lock_guard<std::mutex> g(s.mutex());
    if(p == "/api/account" || p == "/api/pnl") return json(200, account_json(s.account()).dump());
    if(p == "/api/clock")
      return json(200, JsonObj().add("now", eastern_iso(s.now())).add("ts", static_cast<std::int64_t>(s.now())).add("live", s.config().live).dump());
    if(p == "/api/positions") {
      JsonArr arr;
      for(const PositionView &v : s.positions())
        arr.push(JsonObj()
                     .add("instrument", v.instrument)
                     .add("qty", v.qty)
                     .add("multiplier", v.multiplier)
                     .money("basis", v.basis)
                     .money("mark", v.mark.price)
                     .add("mark_source", v.mark.source)
                     .money("market_value", v.market_value)
                     .money("unrealized", v.unrealized));
      return json(200, arr.dump());
    }
    if(p == "/api/orders") {
      JsonArr arr;
      for(const auto &kv : s.orders()) {
        const Order &o = kv.second;
        JsonObj j;
        j.add("order_id", o.id)
            .add("symbol", o.combo() ? std::string("COMBO") : o.contract.to_compact())
            .add("intent", o.combo() ? "COMBO" : to_string(o.intent))
            .add("type", to_string(o.type))
            .add("qty", o.quantity)
            .add("filled", o.filled)
            .money("average_price", o.average_price())
            .add("tif", o.tif)
            .add("state", to_string(o.state))
            .add("reason", o.reason)
            .add("tag", o.tag);
        arr.push(j);
      }
      return json(200, arr.dump());
    }
    if(p == "/api/quote") {
      auto occ = parse_occ(req.param("symbol"));
      if(!occ) return error(400, "symbol must be an OCC option symbol");
      const QuoteUpdate *q = s.quote(*occ);
      if(!q) return error(404, "no quote for " + occ->to_compact());
      JsonObj o = quote_json(*q);
      Mark m = s.mark(*occ);
      o.money("mark", m.price).add("mark_source", m.source);
      return json(200, o.dump());
    }
    if(p == "/api/chain") {
      std::string u = req.param("underlying");
      if(u.empty()) return error(400, "underlying is required");
      JsonArr arr;
      Price spot = 0;
      bool have_spot = s.spot(u, spot);
      JsonObj out;
      out.add("underlying", u);
      if(have_spot) out.money("spot", spot);
      else out.null("spot");
      for(const QuoteUpdate &q : s.quotes_of(u)) {
        JsonObj qj = quote_json(q);
        if(have_spot && q.bid > 0 && q.ask > 0) {
          Contract c = default_contract(q.contract);
          double t = pricing::years_to_expiry(s.now(), c), k = q.contract.strike_milli / 1000.0, sp = spot / 10000.0;
          pricing::IvResult iv = pricing::bsm_implied_vol((q.bid + q.ask) / 20000.0, pricing::BsmInputs{sp, k, t, s.config().rate, 0, 0, q.contract.right});
          if(iv.status == pricing::IvStatus::Ok) {
            pricing::Greeks g = pricing::bsm_greeks(pricing::BsmInputs{sp, k, t, s.config().rate, 0, iv.sigma, q.contract.right});
            qj.add("iv", iv.sigma).add("delta", g.delta);
          } else {
            qj.null("iv").null("delta");
          }
        } else {
          qj.null("iv").null("delta");
        }
        arr.push(qj);
      }
      out.add("contracts", arr);
      return json(200, out.dump());
    }
    if(p == "/api/surface") {
      std::string u = req.param("underlying");
      Price spot = 0;
      if(u.empty() || !s.spot(u, spot)) return error(404, "no spot for " + u);
      pricing::VolSurface vs = pricing::build_surface(u, s.quotes_of(u), spot / 10000.0, s.now(), s.config().rate);
      JsonArr smiles;
      for(const auto &sm : vs.smiles) {
        JsonArr pts;
        for(const auto &pt : sm.points)
          pts.push(JsonObj().add("strike", pt.strike).add("k", pt.k).add("iv", pt.iv).add("side", std::string(1, pt.right)));
        smiles.push(JsonObj().add("expiry", date_text(sm.expiry)).add("t", sm.t).add("forward", sm.forward).add("points", pts));
      }
      std::string check = vs.calendar_check();
      return json(200, JsonObj().add("underlying", u).add("spot", spot / 10000.0).add("smiles", smiles).add("calendar_check", check.empty() ? "ok" : check).dump());
    }
    if(p == "/api/whatif") {
      auto list = [&](const char *k, const char *def) {
        std::vector<double> v;
        std::string t = req.param(k);
        std::istringstream is(t.empty() ? def : t);
        std::string x;
        while(std::getline(is, x, ',') && v.size() < 64) v.push_back(std::atof(x.c_str()));   // the grid stays small
        return v;
      };
      std::vector<ModelPosition> book;
      std::vector<MarketState> now;
      for(const PositionView &v : s.positions()) {
        ModelPosition mp;
        MarketState ms;
        ms.r = s.config().rate;
        mp.name = v.instrument;
        mp.qty = static_cast<double>(v.qty);
        if(v.instrument.rfind("S:", 0) == 0) {
          mp.stock = true;
          ms.spot = v.mark.price / 10000.0;
        } else {
          auto occ = parse_occ(v.instrument.substr(2));
          if(!occ) continue;
          Contract c = default_contract(*occ);
          Price sp = 0;
          if(!s.spot(c.underlying, sp)) continue;
          mp.right = occ->right;
          mp.strike = occ->strike_milli / 1000.0;
          mp.multiplier = c.multiplier;
          ms.spot = sp / 10000.0;
          ms.t = pricing::years_to_expiry(s.now(), c);
          pricing::BsmInputs in{ms.spot, mp.strike, ms.t, ms.r, 0, 0, occ->right};
          pricing::IvResult iv = pricing::bsm_implied_vol(v.mark.price / 10000.0, in);
          ms.vol = iv.status == pricing::IvStatus::Ok ? iv.sigma : s.config().model_vol;
        }
        book.push_back(mp);
        now.push_back(ms);
      }
      JsonArr grid;
      for(const ScenarioResult &r : what_if(book, now, list("spot", "-10,-5,0,5,10"), list("vol", "-5,0,5"), std::atof(req.param("days").c_str())))
        grid.push(JsonObj().add("spot_pct", r.s.spot_pct).add("vol_points", r.s.vol_points).add("days", r.s.days).add("pnl", r.pnl));
      return json(200, JsonObj().add("positions", static_cast<std::int64_t>(book.size())).add("grid", grid).dump());
    }
    if(p == "/api/greeks") {
      JsonArr arr;
      for(const auto &pm : s.model_book()) {
        const ModelPosition &mp = pm.first;
        const MarketState &ms = pm.second;
        JsonObj o;
        o.add("instrument", mp.name).add("qty", mp.qty).add("spot", ms.spot);
        if(mp.stock) {
          o.add("iv", 0.0).add("delta", mp.qty).add("gamma", 0.0).add("theta", 0.0).add("vega", 0.0);
        } else {
          pricing::Greeks g = pricing::bsm_greeks(pricing::BsmInputs{ms.spot, mp.strike, ms.t, ms.r, ms.q, ms.vol, mp.right});
          double n = mp.qty * mp.multiplier;
          o.add("iv", ms.vol).add("delta", n * g.delta).add("gamma", n * g.gamma).add("theta", n * g.theta_per_day).add("vega", n * g.vega_per_point);
        }
        arr.push(o);
      }
      BookGreeks t = s.greeks();
      return json(200, JsonObj().add("positions", arr).add("total", JsonObj().add("delta", t.delta).add("gamma", t.gamma).add("theta", t.theta).add("vega", t.vega)).dump());
    }
    if(p == "/api/history") {
      JsonArr arr;
      for(const DaySummary &d : s.history())
        arr.push(JsonObj().add("date", d.date).money("equity", d.equity).money("cash", d.cash).money("realized", d.realized).money("unrealized", d.unrealized).money("fees", d.fees));
      return json(200, arr.dump());
    }
    if(p == "/api/attribution") {
      JsonArr arr;
      Attribution total;
      for(const auto &pm : s.model_book()) {
        auto it = s.close_states().find(pm.first.name);
        if(it == s.close_states().end()) continue;
        Attribution a = attribute(pm.first, it->second.second, pm.second);
        total += a;
        arr.push(JsonObj().add("instrument", pm.first.name).add("total", a.total).add("delta", a.delta).add("gamma", a.gamma)
                     .add("vega", a.vega).add("theta", a.theta).add("other", a.rho + a.vanna + a.volga).add("residual", a.residual));
      }
      return json(200, JsonObj().add("since", s.history().empty() ? std::string("") : s.history().back().date).add("positions", arr)
                           .add("total", JsonObj().add("total", total.total).add("delta", total.delta).add("gamma", total.gamma).add("vega", total.vega)
                                             .add("theta", total.theta).add("other", total.rho + total.vanna + total.volga).add("residual", total.residual)).dump());
    }
    if(p == "/api/activity") {
      std::string out = "[";
      bool first = true;
      for(const std::string &l : s.recent_journal()) {
        out += (first ? "" : ", ") + l;
        first = false;
      }
      return json(200, out + "]");
    }
    if(p == "/api/payoff") {
      // The current book at its first option expiry
      auto book = s.model_book();
      Date horizon{9999, 12, 31};
      for(const auto &pm : book)
        if(!pm.first.stock) {
          auto occ = parse_occ(pm.first.name.substr(2));
          if(occ && occ->expiry < horizon) horizon = occ->expiry;
        }
      std::vector<PayoffLeg> legs;
      double lo = 1e300, hi = 0;
      for(const auto &pm : book) {
        PayoffLeg l;
        l.stock = pm.first.stock;
        l.right = pm.first.right;
        l.strike = pm.first.strike;
        l.qty = pm.first.qty;
        l.multiplier = pm.first.multiplier;
        l.iv = pm.second.vol;
        l.r = pm.second.r;
        // Entry = the position's basis per share
        for(const PositionView &v : s.positions())
          if(v.instrument == pm.first.name && v.qty) l.entry = v.basis / 10000.0 / (v.qty * pm.first.multiplier);
        if(!l.stock) {
          auto occ = parse_occ(pm.first.name.substr(2));
          l.t_after = occ ? (days_from_civil(occ->expiry) - days_from_civil(horizon)) / 365.0 : 0;
          lo = std::min(lo, l.strike);
          hi = std::max(hi, l.strike);
        }
        lo = std::min(lo, pm.second.spot);
        hi = std::max(hi, pm.second.spot);
        legs.push_back(l);
      }
      if(legs.empty()) return json(200, JsonObj().add("positions", 0).dump());
      PayoffSummary ps = summarize(legs, lo * 0.6, hi * 1.4, 300);
      return json(200, payoff_json(ps).add("positions", static_cast<std::int64_t>(legs.size())).add("horizon", horizon.year == 9999 ? std::string("") : date_text(horizon)).dump());
    }
    return error(404, "unknown endpoint " + p);
  }
  if(req.method == "POST" && (p == "/api/preview" || p == "/api/replace")) {
    auto j = nlohmann::json::parse(req.body, nullptr, false);
    if(j.is_discarded() || !j.is_object()) return error(400, "body must be a JSON object");
    if(p == "/api/replace") {
      if(!j.contains("order_id") || !j["order_id"].is_number_integer()) return error(400, "order_id is required");
      Price limit = 0, stop = 0;
      if(!money_field(j, "limit", limit) || !money_field(j, "stop", stop)) return error(400, "bad limit or stop");
      std::string why;
      std::uint64_t id = s.replace_now(j["order_id"].get<std::uint64_t>(), j.value("qty", 0LL), limit, stop, why);
      std::lock_guard<std::mutex> g(s.mutex());
      const Order *o = s.order(id);
      JsonObj r;
      r.add("order_id", id).add("state", o ? to_string(o->state) : "none").add("reason", why);
      return json(id && o && o->state != OrderState::Rejected ? 200 : 422, r.dump());
    }
    OrderSubmit o;
    std::string bad = order_from_json(j, o);
    if(!bad.empty()) return error(400, bad);
    std::lock_guard<std::mutex> g(s.mutex());
    OrderPreview pv = s.preview(o);
    JsonArr legs;
    for(const PreviewLeg &l : pv.legs)
      legs.push(JsonObj().add("symbol", l.contract.to_compact()).add("intent", l.intent).add("qty", l.qty).money("price", l.price).money("bid", l.bid).money("ask", l.ask));
    auto gj = [](const BookGreeks &g) { return JsonObj().add("delta", g.delta).add("gamma", g.gamma).add("theta", g.theta).add("vega", g.vega); };
    JsonObj r;
    r.add("ok", pv.ok).add("reason", pv.reason).add("legs", legs).money("net", pv.net).money("fees", pv.fees).money("cash_change", pv.cash_change)
        .money("buying_power_before", pv.bp_before).money("buying_power_after", pv.bp_after)
        .money("requirement_before", pv.requirement_before).money("requirement_after", pv.requirement_after)
        .add("greeks_before", gj(pv.greeks_before)).add("greeks_after", gj(pv.greeks_after)).add("payoff", payoff_json(pv.payoff));
    return json(200, r.dump());
  }
  if(req.method == "POST" && (p == "/api/order" || p == "/api/cancel")) {
    auto j = nlohmann::json::parse(req.body, nullptr, false);
    if(j.is_discarded() || !j.is_object()) return error(400, "body must be a JSON object");
    if(p == "/api/cancel") {
      if(!j.contains("order_id") || !j["order_id"].is_number_integer()) return error(400, "order_id is required");
      bool ok = s.cancel_now(j["order_id"].get<std::uint64_t>());
      return json(ok ? 200 : 409, JsonObj().add("cancelled", ok).dump());
    }
    OrderSubmit o;
    std::string bad = order_from_json(j, o);
    if(!bad.empty()) return error(400, bad);
    std::uint64_t id = s.submit_now(o);
    std::lock_guard<std::mutex> g(s.mutex());
    const Order *ord = s.order(id);
    JsonObj r;
    r.add("order_id", id).add("state", ord ? to_string(ord->state) : "unknown").add("reason", ord ? ord->reason : "");
    if(ord) r.add("filled", ord->filled).money("average_price", ord->average_price());
    return json(ord && ord->state == OrderState::Rejected ? 422 : 200, r.dump());
  }
  if(req.method == "GET" && !web_dir.empty()) {
    std::string rel = p == "/" ? "/index.html" : p;
    // Only a file inside the web folder: "//etc/passwd" made an absolute path that operator/ took in place of the
    // folder (12/09/2026 release review), so a second slash, "..", a backslash or a NUL is refused
    if(rel.size() < 2 || rel[0] != '/' || rel[1] == '/' || rel.find("..") != std::string::npos ||
       rel.find('\\') != std::string::npos || rel.find('\0') != std::string::npos)
      return error(400, "bad path");
    fs::path relp = fs::path(rel.substr(1)).lexically_normal();
    if(relp.empty() || relp.is_absolute() || relp.has_root_path()) return error(400, "bad path");
    fs::path f = fs::path(web_dir) / relp;
    std::error_code ec;
    if(!fs::is_regular_file(f, ec)) return error(404, "not found");
    std::ifstream in(f, std::ios::binary);
    if(!in) return error(404, "not found");
    std::stringstream ss;
    ss << in.rdbuf();
    return HttpResponse{200, content_type_of(f.string()), ss.str()};
  }
  return error(404, "not found");
}
}  // namespace

// ---- the socket server ----

struct ApiServer::Impl {
  gxSocket listener;
  std::unique_ptr<ThreadPool> pool;
};

ApiServer::ApiServer(Session &s, std::string web_dir) : s_(s), web_dir_(std::move(web_dir)), impl_(new Impl) {}

ApiServer::~ApiServer() { stop(); }

int ApiServer::start(int port, const std::string &bind) {
  if(impl_->listener.Listen(port, bind) != 0) {
    error_ = "cannot listen on " + bind + ":" + std::to_string(port);
    return -1;
  }
  port_ = impl_->listener.LocalPort();
  impl_->pool.reset(new ThreadPool(4));
  impl_->pool->Submit([this] { accept_loop(); });
  return 0;
}

void ApiServer::stop() {
  if(!impl_ || !impl_->pool) return;
  stopping_ = true;
  gxSocket wake;   // wake the blocked Accept()
  wake.Connect("127.0.0.1", port_, 2);
  wake.Close();
  impl_->pool->Wait();
  impl_->pool.reset();
  impl_->listener.Close();
}

namespace {
// Requests only from this host's own programs: a web page in a browser on this machine must not drive the API
// (cross-site POSTs, DNS rebinding). Host must name the loopback; a browser's Origin must be this server; a POST
// must say application/json (a cross-site page cannot send that without a preflight this server never answers).
bool loopback_name(std::string h, int port) {
  for(char &ch : h) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  std::string p = ":" + std::to_string(port);
  for(const char *n : {"127.0.0.1", "localhost", "[::1]"})
    if(h == n || h == std::string(n) + p) return true;
  return false;
}

std::string local_request_refusal(const std::string &method, const std::string &host, const std::string &origin,
                                  const std::string &content_type, int port) {
  if(!loopback_name(host, port)) return "Host must be the loopback";
  if(!origin.empty()) {
    std::string o = origin;
    for(const char *scheme : {"http://", "https://"})
      if(o.rfind(scheme, 0) == 0) o = o.substr(std::strlen(scheme));
    if(o == origin || !loopback_name(o, port)) return "cross-origin request";
  }
  if(method != "GET" && method != "HEAD") {
    std::string ct = content_type;
    for(char &ch : ct) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if(ct.rfind("application/json", 0) != 0) return "Content-Type must be application/json";
  }
  return "";
}

void serve_one(Session &s, const std::string &web_dir, std::shared_ptr<gxSocket> c, int port) {
  std::string data;
  char buf[4096];
  std::size_t header_end = std::string::npos;
  while(header_end == std::string::npos && data.size() < 65536) {
    int n = c->RecvSome(buf, sizeof(buf), 10);
    if(n <= 0) return;
    data.append(buf, n);
    header_end = data.find("\r\n\r\n");
  }
  if(header_end == std::string::npos) return;
  HttpRequest req;
  std::istringstream hs(data.substr(0, header_end));
  std::string line;
  std::getline(hs, line);
  std::istringstream rl(line);
  rl >> req.method >> req.target;
  std::size_t length = 0;
  std::string host, origin, content_type;
  auto trim = [](std::string v) {
    while(!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(0, 1);
    while(!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
    return v;
  };
  while(std::getline(hs, line)) {
    if(!line.empty() && line.back() == '\r') line.pop_back();
    auto colon = line.find(':');
    if(colon == std::string::npos) continue;
    std::string name = line.substr(0, colon);
    for(char &ch : name) ch = static_cast<char>(std::tolower((unsigned char)ch));
    if(name == "content-length") length = std::strtoul(line.c_str() + colon + 1, nullptr, 10);
    else if(name == "host") host = trim(line.substr(colon + 1));
    else if(name == "origin") origin = trim(line.substr(colon + 1));
    else if(name == "content-type") content_type = trim(line.substr(colon + 1));
  }
  if(length > 1024 * 1024) return;
  std::string refused = local_request_refusal(req.method, host, origin, content_type, port);
  if(!refused.empty()) {
    std::string body = "{\"error\": \"" + refused + "\"}";
    c->Send("HTTP/1.1 403 Forbidden\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
            "\r\nConnection: close\r\n\r\n" + body);
    c->Close();
    return;
  }
  req.body = data.substr(header_end + 4);
  while(req.body.size() < length) {
    int n = c->RecvSome(buf, sizeof(buf), 10);
    if(n <= 0) return;
    req.body.append(buf, n);
  }
  auto q = req.target.find('?');
  req.path = req.target.substr(0, q);
  req.query = q == std::string::npos ? "" : req.target.substr(q + 1);
  HttpResponse resp = api_handle(s, req, web_dir);
  std::string reason = resp.status == 200 ? "OK" : resp.status == 404 ? "Not Found" : resp.status == 400 ? "Bad Request" : "Error";
  std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " " + reason + "\r\nContent-Type: " + resp.content_type +
                    "\r\nContent-Length: " + std::to_string(resp.body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" +
                    resp.body;
  c->Send(out);
  c->Close();
}
}  // namespace

void ApiServer::accept_loop() {
  while(!stopping_) {
    gxSocket c = impl_->listener.Accept();
    if(stopping_) break;
    if(!c.IsOpen()) continue;
    auto conn = std::make_shared<gxSocket>(std::move(c));
    // Serve on this thread (the pool's other workers are free for long requests in later phases)
    serve_one(s_, web_dir_, conn, port_);
  }
}

int http_local_request(int port, const std::string &method, const std::string &target, const std::string &body,
                       std::string &response_body) {
  gxSocket c;
  if(c.Connect("127.0.0.1", port, 5) != 0) return 0;
  std::string req = method + " " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  if(c.Send(req) < 0) return 0;
  std::string data;
  char buf[4096];
  for(int n; (n = c.RecvSome(buf, sizeof(buf), 10)) > 0;) data.append(buf, n);
  auto he = data.find("\r\n\r\n");
  if(data.rfind("HTTP/1.1 ", 0) != 0 || he == std::string::npos) return 0;
  response_body = data.substr(he + 4);
  return std::atoi(data.c_str() + 9);
}

}  // namespace ooa
