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
// Restart recovery from a journal (see recovery.h).
// ----------------------------------------------------------- //
#include "recovery.h"

#include <fstream>
#include <map>
#include <sstream>

#include "contract.h"
#include "nlohmann/json.hpp"

namespace ooa {

namespace {

using J = nlohmann::json;

Price money(const J &j, const char *k) {
  if(!j.is_object() || !j.contains(k) || !j[k].is_number()) return 0;
  Price p = 0;
  parse_money(j[k].dump(), p);
  return p;
}
std::int64_t integer(const J &j, const char *k) {
  return j.is_object() && j.contains(k) && j[k].is_number_integer() ? j[k].get<std::int64_t>() : 0;
}
std::string str(const J &j, const char *k) {
  return j.is_object() && j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string();
}

void fill_leg(Ledger &l, Timestamp ts, const std::string &symbol, const std::string &intent, std::int64_t qty, Price price,
              Price fee, const std::string &memo) {
  auto occ = parse_occ(symbol);
  if(!occ) return;
  Intent in;
  if(!parse_intent(intent, in)) return;
  Contract c = default_contract(*occ);
  l.trade(ts, "O:" + occ->to_compact(), c.multiplier, side_of(in) == Side::Buy ? qty : -qty, price, fee, memo);
}

// The settlement of `qty` (signed like the position) contracts: the same two trades as Session::settle_contracts
void settle(Ledger &l, Timestamp ts, const J &j, const char *event) {
  auto occ = parse_occ(str(j, "symbol"));
  if(!occ) return;
  Contract c = default_contract(*occ);
  std::int64_t qty = integer(j, "qty");
  std::string inst = "O:" + occ->to_compact();
  if(std::string(event) == "expired_worthless") {
    l.trade(ts, inst, c.multiplier, -qty, 0, 0, "expired worthless");
    return;
  }
  Price intrinsic = money(j, "intrinsic");
  l.trade(ts, inst, c.multiplier, -qty, intrinsic, 0, event);
  if(c.settlement == Settlement::Physical && std::string(event) != "cash_settlement")
    l.trade(ts, "S:" + c.underlying, 1, integer(j, "shares"), money(j, "settlement_price"), money(j, "fee"),
            std::string(event) + " shares");
}

// The rebuilt books against a snapshot, at the snapshot's own place in the journal
std::vector<std::string> against_snapshot(const Ledger &ledger, const J &s) {
  std::vector<std::string> out;
  if(money(s, "cash") != ledger.cash())
    out.push_back("cash " + money_text(ledger.cash()) + " != snapshot " + money_text(money(s, "cash")));
  std::map<std::string, std::pair<std::int64_t, Price>> snap;
  if(s.contains("positions"))
    for(const auto &p : s["positions"]) snap[str(p, "instrument")] = {integer(p, "qty"), money(p, "basis")};
  for(const std::string &inst : ledger.open_instruments()) {
    auto it = snap.find(inst);
    std::int64_t q = ledger.position(inst);
    Price b = ledger.basis(inst);
    if(it == snap.end()) out.push_back(inst + ": " + std::to_string(q) + " held, not in the snapshot");
    else {
      if(it->second.first != q) out.push_back(inst + ": qty " + std::to_string(q) + " != snapshot " + std::to_string(it->second.first));
      if(it->second.second != b) out.push_back(inst + ": basis " + money_text(b) + " != snapshot " + money_text(it->second.second));
      snap.erase(it);
    }
  }
  for(const auto &kv : snap) out.push_back(kv.first + ": in the snapshot, not in the rebuilt books");
  return out;
}

}  // namespace

JsonObj Recovered::check_json() const {
  JsonArr mm;
  for(const auto &m : mismatches) mm.push(m);
  return JsonObj()
      .add("snapshot_found", snapshot_found)
      .add("snapshot_time", snapshot_time)
      .add("matches", ok())
      .add("mismatches", mm)
      .add("events", static_cast<std::int64_t>(events));
}

bool recover_journal_text(const std::string &text, Recovered &r, std::string *error) {
  std::istringstream in(text);
  std::string line;
  std::map<std::uint64_t, Order> orders;
  bool started = false;
  while(std::getline(in, line)) {
    if(line.empty()) continue;
    J j = J::parse(line, nullptr, false);
    if(j.is_discarded() || !j.is_object()) continue;   // a torn last line (a crash) is skipped
    r.events++;
    std::string ev = str(j, "event");
    Timestamp ts = integer(j, "ts");
    r.last_ts = ts;
    if(ev == "start" && !started) {
      r.ledger.deposit(ts, money(j, "cash"), "starting cash");
      started = true;
    } else if(ev == "order") {
      Order o;
      o.id = static_cast<std::uint64_t>(integer(j, "order_id"));
      if(j.contains("stock") && j["stock"].is_boolean() && j["stock"].get<bool>()) {   // a stock order (12/06/2026)
        o.stock = str(j, "symbol");
        parse_intent(str(j, "intent"), o.intent);
      } else if(j.contains("legs") && j["legs"].is_array()) {
        for(const auto &l : j["legs"]) {
          OrderLeg leg;
          auto occ = parse_occ(str(l, "symbol"));
          if(occ) leg.contract = *occ;
          parse_intent(str(l, "intent"), leg.intent);
          leg.ratio = static_cast<int>(integer(l, "ratio"));
          o.legs.push_back(leg);
        }
        if(!o.legs.empty()) {
          o.contract = o.legs.front().contract;
          o.intent = o.legs.front().intent;
        }
      } else {
        auto occ = parse_occ(str(j, "symbol"));
        if(occ) o.contract = *occ;
        parse_intent(str(j, "intent"), o.intent);
      }
      std::string type = str(j, "type");
      o.type = type == "limit" ? OrderType::Limit : type == "stop" ? OrderType::Stop : type == "stop_limit" ? OrderType::StopLimit : OrderType::Market;
      o.limit = money(j, "limit");
      o.stop = money(j, "stop");
      o.quantity = integer(j, "qty");
      o.tif = str(j, "tif");
      o.tag = str(j, "tag");
      o.created = ts;
      if(j.contains("decision") && j["decision"].is_object())
        for(auto it = j["decision"].begin(); it != j["decision"].end(); ++it)
          o.decision.emplace_back(it.key(), it.value().is_string() ? it.value().get<std::string>() : it.value().dump());
      orders[o.id] = o;
      r.next_order_id = std::max(r.next_order_id, o.id + 1);
    } else if(ev == "accepted") {
      auto it = orders.find(static_cast<std::uint64_t>(integer(j, "order_id")));
      if(it != orders.end()) it->second.state = OrderState::Accepted;
    } else if(ev == "stop_triggered") {
      auto it = orders.find(static_cast<std::uint64_t>(integer(j, "order_id")));
      if(it != orders.end()) it->second.triggered = true;
    } else if(ev == "rejected" || ev == "cancelled" || ev == "expired") {
      auto it = orders.find(static_cast<std::uint64_t>(integer(j, "order_id")));
      if(it != orders.end())
        it->second.state = ev == "rejected" ? OrderState::Rejected : ev == "cancelled" ? OrderState::Cancelled : OrderState::Expired;
    } else if(ev == "fill") {
      std::uint64_t id = static_cast<std::uint64_t>(integer(j, "order_id"));
      std::string memo = "order " + std::to_string(id);
      if(j.contains("stock") && j["stock"].is_boolean() && j["stock"].get<bool>()) {   // shares
        Intent in;
        if(parse_intent(str(j, "intent"), in)) {
          std::int64_t q = integer(j, "qty");
          r.ledger.trade(ts, "S:" + str(j, "symbol"), 1, side_of(in) == Side::Buy ? q : -q, money(j, "price"), money(j, "fee"), memo);
        }
      } else if(str(j, "intent") == "COMBO") {
        for(const auto &l : j["legs"])
          fill_leg(r.ledger, ts, str(l, "symbol"), str(l, "intent"), integer(l, "qty"), money(l, "price"), money(l, "fee"), memo);
      } else {
        fill_leg(r.ledger, ts, str(j, "symbol"), str(j, "intent"), integer(j, "qty"), money(j, "price"), money(j, "fee"), memo);
      }
      auto it = orders.find(id);
      if(it != orders.end()) {
        std::int64_t q = integer(j, "qty");
        it->second.filled = integer(j, "filled");
        it->second.filled_value += q * (str(j, "intent") == "COMBO" ? money(j, "net") : money(j, "price"));
        it->second.fees += money(j, "fee");
        it->second.state = integer(j, "remaining") == 0 ? OrderState::Filled : OrderState::PartiallyFilled;
      }
    } else if(ev == "exercise" || ev == "assignment" || ev == "early_assignment" || ev == "cash_settlement" ||
              ev == "expired_worthless") {
      settle(r.ledger, ts, j, ev.c_str());
    } else if(ev == "snapshot" || ev == "end_of_day") {
      // The books at this point of the journal must match it. Fills after the last snapshot (a host killed between a
      // fill and its next snapshot) are replayed on top: they are not in it, and are not a mismatch.
      r.snapshot_found = true;
      r.snapshot_time = str(j, "time");
      r.mismatches = against_snapshot(r.ledger, j);
    }
  }
  if(!started) {
    if(error) *error = "journal has no start record";
    return false;
  }
  for(const auto &kv : orders)
    if(working(kv.second.state)) r.working.push_back(kv.second);
  std::string why = r.ledger.check();
  if(!why.empty()) r.mismatches.push_back("ledger: " + why);
  return true;
}

bool recover_journal(const std::string &path, Recovered &out, std::string *error) {
  std::ifstream in(path);
  if(!in) {
    if(error) *error = "cannot open " + path;
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  return recover_journal_text(ss.str(), out, error);
}

}  // namespace ooa
