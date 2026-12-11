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
// The vendored DataReel 7.5.2 links and works on this node, with the ooa key shape the store will use:
//   1. gxDatabase: create, allocate and write a record (a 21-character OCC symbol), reopen read only, read it back.
//   2. gxBtree: 22-byte OCC symbol keys (the padded 21-character form + NUL), inserted out of order; every key is
//      found and the walk comes out in OCC order (root, expiry, C before P, strike).
// Runs in a new folder under $TMPDIR (or /tmp), removed at the end.
// ----------------------------------------------------------- //
#include "gxdlcode.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "gxbtree.h"
#include "gxdbase.h"

#include "occ.h"
#include "test_main.h"

namespace fs = std::filesystem;
using namespace ooa;

namespace {

const BtreeNodeOrder_t kKeyOrder = 16;
const int kOccKeySize = 22;

class OccKey : public DatabaseKeyB {
public:
  OccKey() : DatabaseKeyB((char *)sym) { memset(sym, 0, sizeof(sym)); }
  void set(const std::string &s) {
    memset(sym, 0, sizeof(sym));
    strncpy(sym, s.c_str(), kOccKeySize - 1);
  }
  size_t KeySize() { return sizeof(sym); }
  int operator==(const DatabaseKeyB &k) const { return strncmp(sym, ((const OccKey &)k).sym, kOccKeySize) == 0; }
  int operator>(const DatabaseKeyB &k) const { return strncmp(sym, ((const OccKey &)k).sym, kOccKeySize) > 0; }
  int CompareKey(const DatabaseKeyB &k) const { return strncmp(sym, ((const OccKey &)k).sym, kOccKeySize); }
  char sym[kOccKeySize];
};

fs::path scratch() {
  const char *t = std::getenv("TMPDIR");
  fs::path base = t && *t ? t : "/tmp";
  std::random_device rd;
  fs::path dir = base / ("ooa_test_datareel_" + std::to_string(rd()));
  fs::create_directories(dir);
  return dir;
}

struct Scratch {
  fs::path dir = scratch();
  ~Scratch() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

}  // namespace

TEST(gxdatabase_record_round_trip) {
  Scratch s;
  std::string fname = (s.dir / "contracts.gxd").string();
  const std::string rec = parse_occ("SPY261218P00512500")->to_occ21();
  FAU_t addr = 0;
  {
    gxDatabase db;
    CHECK(db.Create(fname.c_str()) == gxDBASE_NO_ERROR);
    addr = db.Alloc(rec.size() + 1);
    CHECK(addr > 0);
    CHECK(db.Write(rec.c_str(), rec.size() + 1, addr) == gxDBASE_NO_ERROR);
    CHECK(db.Close() == gxDBASE_NO_ERROR);
  }
  gxDatabase db;
  CHECK(db.Open(fname.c_str(), gxDBASE_READONLY) == gxDBASE_NO_ERROR);
  char back[32] = {0};
  CHECK(db.Read(back, rec.size() + 1, addr) == gxDBASE_NO_ERROR);
  CHECK_EQ(std::string(back), rec);
  auto o = parse_occ(back);
  CHECK(o.has_value());
  db.Close();
}

TEST(gxbtree_occ_keys_in_occ_order) {
  Scratch s;
  std::string fname = (s.dir / "contracts.btx").string();
  // A chain: 3 roots x 4 expiries x C/P x 25 strikes = 600 contracts
  std::vector<OccSymbol> syms;
  for(const char *root : {"AAPL", "QQQ", "SPY"})
    for(int m : {1, 3, 6, 12})
      for(OptionRight r : {OptionRight::Call, OptionRight::Put})
        for(int k = 0; k < 25; k++) syms.push_back(OccSymbol{root, Date{2026, m, 16}, r, 100000LL + k * 2500});
  std::vector<OccSymbol> shuffled = syms;
  std::mt19937 rng(20261127);
  std::shuffle(shuffled.begin(), shuffled.end(), rng);

  OccKey key, cmp;
  gxBtree btx(key, kKeyOrder);
  btx.Create(fname.c_str());
  CHECK(btx.gxDatabasePtr()->GetDatabaseError() == gxDBASE_NO_ERROR);
  int inserted = 0;
  for(const auto &o : shuffled) {
    key.set(o.to_occ21());
    if(btx.Insert(key, cmp)) inserted++;
  }
  CHECK_EQ(inserted, int(syms.size()));
  int found = 0;
  for(const auto &o : syms) {
    key.set(o.to_occ21());
    if(btx.Find(key, cmp)) found++;
  }
  CHECK_EQ(found, int(syms.size()));

  // The padded form sorts byte-wise in the same order as OccSymbol::operator< for same-length roots padded
  // with spaces: check the walk against std::sort.
  std::sort(syms.begin(), syms.end());
  std::size_t i = 0;
  bool same = true;
  if(btx.FindFirst(key)) {
    do {
      auto o = parse_occ(key.sym);
      if(!o || i >= syms.size() || *o != syms[i]) same = false;
      i++;
    } while(btx.FindNext(key, cmp));
  }
  CHECK_EQ(i, syms.size());
  CHECK(same);
  btx.Close();
}

int main() { return ooa_test::run_all(); }
