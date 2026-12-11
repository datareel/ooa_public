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
// Double-entry ledger with FIFO lots (see ledger.h).
// ----------------------------------------------------------- //
#include "ledger.h"

#include <cstdlib>
#include <stdexcept>

namespace ooa {

void Ledger::post(Timestamp ts, const std::string &memo, std::vector<Posting> postings) {
  Price sum = 0;
  std::vector<Posting> nz;
  for(auto &p : postings) {
    sum += p.amount;
    if(p.amount != 0) nz.push_back(p);
  }
  if(sum != 0) throw std::logic_error("ledger: unbalanced transaction (" + memo + ")");
  if(nz.empty()) return;
  for(const auto &p : nz) balances_[p.account] += p.amount;
  Transaction t;
  t.id = txns_.size() + 1;
  t.ts = ts;
  t.memo = memo;
  t.postings = std::move(nz);
  txns_.push_back(std::move(t));
}

void Ledger::deposit(Timestamp ts, Price amount, const std::string &memo) {
  post(ts, memo, {{"cash", amount}, {"capital", -amount}});
}

void Ledger::fee(Timestamp ts, Price amount, const std::string &memo) {
  post(ts, memo, {{"cash", -amount}, {"fees", amount}});
}

TradeResult Ledger::trade(Timestamp ts, const std::string &instrument, int multiplier, std::int64_t qty, Price unit,
                          Price fee_amount, const std::string &memo) {
  TradeResult res;
  if(qty == 0) return res;
  multipliers_[instrument] = multiplier;
  auto &lots = lots_[instrument];
  const std::string pos = "pos:" + instrument;
  Price basis_change = 0, realized = 0;
  std::int64_t left = qty;
  // Close lots of the opposite sign, oldest first
  while(left != 0 && !lots.empty() && ((lots.front().qty > 0) != (left > 0))) {
    Lot &lot = lots.front();
    std::int64_t take = std::min(std::llabs(left), std::llabs(lot.qty));
    std::int64_t lot_sign = lot.qty > 0 ? 1 : -1;
    Price lot_basis = lot_sign * take * lot.unit * multiplier;   // the closed part's basis
    Price value = lot_sign * take * unit * multiplier;          // its value at the trade price
    realized += value - lot_basis;
    basis_change -= lot_basis;
    lot.qty -= lot_sign * take;
    left += lot_sign * take;   // left has the opposite sign of the lot
    res.closed += take;
    if(lot.qty == 0) lots.pop_front();
  }
  if(left != 0) {
    lots.push_back(Lot{left, unit, ts});
    basis_change += left * unit * multiplier;
    res.opened = std::llabs(left);
  }
  // cash = -(qty * unit * mult) - fee; basis and realized balance it
  Price gross = qty * unit * multiplier;
  res.cash = -gross - fee_amount;
  res.realized = realized;
  post(ts, memo, {{"cash", res.cash}, {pos, basis_change}, {"realized", -realized}, {"fees", fee_amount}});
  if(lots.empty()) lots_.erase(instrument);
  return res;
}

Price Ledger::balance(const std::string &account) const {
  auto it = balances_.find(account);
  return it == balances_.end() ? 0 : it->second;
}

std::int64_t Ledger::position(const std::string &instrument) const {
  auto it = lots_.find(instrument);
  if(it == lots_.end()) return 0;
  std::int64_t q = 0;
  for(const Lot &l : it->second) q += l.qty;
  return q;
}

const std::deque<Lot> &Ledger::lots(const std::string &instrument) const {
  static const std::deque<Lot> none;
  auto it = lots_.find(instrument);
  return it == lots_.end() ? none : it->second;
}

int Ledger::multiplier(const std::string &instrument) const {
  auto it = multipliers_.find(instrument);
  return it == multipliers_.end() ? 1 : it->second;
}

std::vector<std::string> Ledger::open_instruments() const {
  std::vector<std::string> v;
  for(const auto &kv : lots_)
    if(!kv.second.empty()) v.push_back(kv.first);
  return v;
}

std::string Ledger::check() const {
  // Recompute the balances from the postings
  std::map<std::string, Price> re;
  for(const auto &t : txns_) {
    Price sum = 0;
    for(const auto &p : t.postings) {
      re[p.account] += p.amount;
      sum += p.amount;
    }
    if(sum != 0) return "transaction " + std::to_string(t.id) + " does not balance";
  }
  Price total = 0;
  for(const auto &kv : balances_) {
    total += kv.second;
    if(re[kv.first] != kv.second) return "account " + kv.first + " differs from its postings";
  }
  if(total != 0) return "balances do not sum to zero";
  // Each position account equals its lots' basis; same-sign lots only
  for(const auto &kv : balances_) {
    if(kv.first.rfind("pos:", 0) != 0) continue;
    std::string inst = kv.first.substr(4);
    Price b = 0;
    int sign = 0;
    for(const Lot &l : lots(inst)) {
      b += l.qty * l.unit * multiplier(inst);
      int s = l.qty > 0 ? 1 : -1;
      if(l.qty == 0) return "empty lot in " + inst;
      if(sign && s != sign) return "mixed long/short lots in " + inst;
      sign = s;
    }
    if(b != kv.second) return "basis of " + inst + " differs from its lots";
  }
  for(const auto &kv : lots_)
    if(!kv.second.empty() && !balances_.count("pos:" + kv.first) && basis(kv.first) != 0)
      return "lots without a position account: " + kv.first;
  return "";
}

}  // namespace ooa
