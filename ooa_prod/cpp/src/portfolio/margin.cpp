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
// Reg T strategy-based margin (see margin.h).
// ----------------------------------------------------------- //
#include "margin.h"

#include <algorithm>
#include <cstdlib>

#include "calendar.h"
#include "contract.h"

namespace ooa {

namespace {

Price strike_of(const OccSymbol &c) { return c.strike_milli * 10; }

// One contract of a leg (positions are expanded to single contracts for pairing)
struct Unit {
  OccSymbol c;
  int mult = 100;
  Price mark = 0;
};

// Risk per share of a short paired with a long of the same type (0 for a debit spread)
Price spread_risk(const OccSymbol &sht, const OccSymbol &lng) {
  if(sht.right == OptionRight::Call) return std::max<Price>(strike_of(lng) - strike_of(sht), 0);
  return std::max<Price>(strike_of(sht) - strike_of(lng), 0);
}

struct PairedSpread {
  Price risk = 0;   // dollars-units for one contract (per share x multiplier)
  std::string detail;
};

// Pair each short with the unused long (same type, expiring no earlier) that gives it the smallest risk
void pair_side(std::vector<Unit> shorts, const std::vector<Unit> &longs, std::vector<Unit> &naked,
               std::map<std::string, std::vector<PairedSpread>> &by_expiry) {
  std::sort(shorts.begin(), shorts.end(), [](const Unit &a, const Unit &b) { return a.c < b.c; });
  std::vector<bool> used(longs.size(), false);
  for(const Unit &s : shorts) {
    int best = -1;
    Price best_risk = 0;
    for(std::size_t i = 0; i < longs.size(); i++) {
      if(used[i] || longs[i].c.expiry < s.c.expiry) continue;
      Price r = spread_risk(s.c, longs[i].c);
      if(best < 0 || r < best_risk || (r == best_risk && longs[i].c < longs[best].c)) {
        best = static_cast<int>(i);
        best_risk = r;
      }
    }
    if(best < 0) {
      naked.push_back(s);
      continue;
    }
    used[best] = true;
    by_expiry[date_text(s.c.expiry)].push_back(
        PairedSpread{best_risk * s.mult, "-" + s.c.to_compact() + " +" + longs[best].c.to_compact()});
  }
}

}  // namespace

std::string margin_underlying(const OccSymbol &c) { return default_contract(c).underlying; }

bool broad_index_root(const std::string &root) {
  static const char *const roots[] = {"SPX", "SPXW", "XSP", "NDX", "NDXP", "RUT", "RUTW", "DJX", "OEX", "XEO"};
  for(const char *r : roots)
    if(root == r) return true;
  return false;
}

Price naked_requirement_per_share(const OccSymbol &c, Price spot, Price premium) {
  const Price k = strike_of(c);
  const int pct = broad_index_root(c.root) ? 15 : 20;
  Price otm = c.right == OptionRight::Call ? std::max<Price>(k - spot, 0) : std::max<Price>(spot - k, 0);
  Price a = spot * pct / 100 - otm;
  Price b = c.right == OptionRight::Call ? spot / 10 : k / 10;
  return premium + std::max(a, b);
}

MarginResult compute_margin(const MarginInputs &in) {
  MarginResult res;
  std::map<std::string, std::vector<Unit>> sc, sp, lc, lp;   // short/long calls/puts by underlying
  for(const MarginPosition &p : in.options) {
    if(p.qty == 0) continue;
    std::string u = margin_underlying(p.contract);
    bool call = p.contract.right == OptionRight::Call;
    auto &bucket = p.qty < 0 ? (call ? sc[u] : sp[u]) : (call ? lc[u] : lp[u]);
    for(std::int64_t i = 0; i < std::llabs(p.qty); i++) bucket.push_back(Unit{p.contract, p.multiplier, p.mark});
  }
  std::vector<std::string> unders;
  for(auto *m : {&sc, &sp})
    for(auto &kv : *m) unders.push_back(kv.first);
  std::sort(unders.begin(), unders.end());
  unders.erase(std::unique(unders.begin(), unders.end()), unders.end());

  auto add = [&](const std::string &u, const char *kind, const std::string &detail, Price req) {
    res.lines.push_back(MarginLine{u, kind, detail, req, req});
    res.option_requirement += req;
  };

  for(const std::string &u : unders) {
    Price spot = 0;
    auto sit = in.spots.find(u);
    if(sit != in.spots.end()) spot = sit->second;
    std::map<std::string, std::vector<PairedSpread>> call_spreads, put_spreads;
    std::vector<Unit> naked_calls, naked_puts;
    pair_side(sc[u], lc[u], naked_calls, call_spreads);
    pair_side(sp[u], lp[u], naked_puts, put_spreads);

    // Spreads: per expiry, a call spread and a put spread together (iron condor) need only the larger risk
    std::vector<std::string> expiries;
    for(auto &kv : call_spreads) expiries.push_back(kv.first);
    for(auto &kv : put_spreads) expiries.push_back(kv.first);
    std::sort(expiries.begin(), expiries.end());
    expiries.erase(std::unique(expiries.begin(), expiries.end()), expiries.end());
    auto by_risk = [](const PairedSpread &a, const PairedSpread &b) { return a.risk > b.risk || (a.risk == b.risk && a.detail < b.detail); };
    for(const std::string &e : expiries) {
      auto cs = call_spreads[e], ps = put_spreads[e];
      std::sort(cs.begin(), cs.end(), by_risk);
      std::sort(ps.begin(), ps.end(), by_risk);
      std::size_t n = std::min(cs.size(), ps.size());
      for(std::size_t i = 0; i < n; i++) add(u, "condor", cs[i].detail + " " + ps[i].detail, std::max(cs[i].risk, ps[i].risk));
      for(std::size_t i = n; i < cs.size(); i++) add(u, "spread", cs[i].detail, cs[i].risk);
      for(std::size_t i = n; i < ps.size(); i++) add(u, "spread", ps[i].detail, ps[i].risk);
    }

    // Naked requirements (one contract each), largest first
    struct Naked {
      Unit unit;
      Price req;      // per contract
      Price premium;  // per contract
    };
    auto naked_list = [&](const std::vector<Unit> &v) {
      std::vector<Naked> out;
      for(const Unit &x : v)
        out.push_back(Naked{x, naked_requirement_per_share(x.c, spot, x.mark) * x.mult, x.mark * x.mult});
      std::sort(out.begin(), out.end(), [](const Naked &a, const Naked &b) {
        return a.req > b.req || (a.req == b.req && a.unit.c < b.unit.c);
      });
      return out;
    };
    std::vector<Naked> calls = naked_list(naked_calls), puts = naked_list(naked_puts);

    // Covered calls: long shares cover the calls with the largest requirements first
    std::int64_t shares = 0;
    auto shit = in.shares.find(u);
    if(shit != in.shares.end()) shares = std::max<std::int64_t>(shit->second, 0);
    std::vector<Naked> uncovered;
    for(const Naked &c : calls) {
      if(shares >= c.unit.mult) {
        shares -= c.unit.mult;
        add(u, "covered_call", "-" + c.unit.c.to_compact(), 0);
      } else {
        uncovered.push_back(c);
      }
    }
    // Straddles / strangles: a naked call with a naked put: the larger requirement + the other's premium
    std::size_t n = std::min(uncovered.size(), puts.size());
    for(std::size_t i = 0; i < n; i++) {
      const Naked &c = uncovered[i], &p = puts[i];
      Price req = c.req >= p.req ? c.req + p.premium : p.req + c.premium;
      add(u, "straddle", "-" + c.unit.c.to_compact() + " -" + p.unit.c.to_compact(), req);
    }
    for(std::size_t i = n; i < uncovered.size(); i++) add(u, "naked_call", "-" + uncovered[i].unit.c.to_compact(), uncovered[i].req);
    for(std::size_t i = n; i < puts.size(); i++) add(u, "naked_put", "-" + puts[i].unit.c.to_compact(), puts[i].req);
  }

  // Stock: long 50% initial / 25% maintenance; short 50% initial / 30% maintenance (the short sale's proceeds
  // are already in cash and its market value is subtracted from equity)
  for(const auto &kv : in.shares) {
    if(kv.second == 0) continue;
    Price spot = 0;
    auto sit = in.spots.find(kv.first);
    if(sit != in.spots.end()) spot = sit->second;
    Price mv = std::llabs(kv.second) * spot;
    MarginLine l;
    l.underlying = kv.first;
    l.kind = kv.second > 0 ? "stock_long" : "stock_short";
    l.detail = std::to_string(kv.second) + " shares";
    l.initial = mv / 2;
    l.maintenance = kv.second > 0 ? mv / 4 : mv * 3 / 10;
    res.stock_initial += l.initial;
    res.stock_maintenance += l.maintenance;
    res.lines.push_back(l);
  }
  return res;
}

}  // namespace ooa
