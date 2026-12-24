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
// ChainStore on DataReel 7.5.2 gxDatabase + gxBtree (see chain_store.h).
// ----------------------------------------------------------- //
#include "gxdlcode.h"

#include "chain_store.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#include "gxbtree.h"
#include "gxdbase.h"

namespace fs = std::filesystem;

namespace ooa {

namespace {

constexpr int kSymSize = 24;
const BtreeNodeOrder_t kOrder = 31;

// The stored record (fixed size, native types: the store is read on the host that wrote it)
struct StoredRecord {
  char sym[kSymSize];         // padded OCC id, or "=" + ticker
  char underlying[16];
  std::int64_t ts;
  std::int64_t seq;
  std::int64_t bid, ask, last;
  std::int64_t bid_size, ask_size, volume, open_interest;
  char kind;
  char pad[7];
};

std::string sym_of(const MarketRecord &r) {
  return r.kind == MarketRecord::Kind::Option ? r.contract.to_occ21() : "=" + r.underlying;
}

int cmp_i64(std::int64_t a, std::int64_t b) { return a < b ? -1 : (a > b ? 1 : 0); }

struct ContractKeyData {
  char sym[kSymSize];
  std::int64_t ts;
  std::int64_t seq;
  FAU address;
};

class ContractKey : public DatabaseKeyB {
public:
  ContractKey() : DatabaseKeyB(&data) { std::memset(&data, 0, sizeof(data)); }
  ContractKey(const std::string &sym, std::int64_t ts, std::int64_t seq, FAU_t addr = 0) : ContractKey() {
    std::strncpy(data.sym, sym.c_str(), kSymSize - 1);
    data.ts = ts;
    data.seq = seq;
    data.address = addr;
  }
  // DatabaseKeyB's own copy shares the source's key pointer: copy the data and keep pointing at our own
  ContractKey(const ContractKey &o) : DatabaseKeyB(&data) { data = o.data; }
  ContractKey &operator=(const ContractKey &o) {
    data = o.data;
    db_key = &data;
    return *this;
  }
  size_t KeySize() override { return sizeof(data); }
  int CompareKey(const DatabaseKeyB &key) const {
    const ContractKeyData &o = *(const ContractKeyData *)key.db_key;
    int c = std::strncmp(data.sym, o.sym, kSymSize);
    if(c) return c < 0 ? -1 : 1;
    c = cmp_i64(data.ts, o.ts);
    return c ? c : cmp_i64(data.seq, o.seq);
  }
  int operator==(const DatabaseKeyB &key) const { return CompareKey(key) == 0; }
  int operator>(const DatabaseKeyB &key) const { return CompareKey(key) > 0; }
  ContractKeyData data;
};

struct TimeKeyData {
  std::int64_t ts;
  std::int64_t seq;
  FAU address;
};

class TimeKey : public DatabaseKeyB {
public:
  TimeKey() : DatabaseKeyB(&data) { std::memset(&data, 0, sizeof(data)); }
  TimeKey(std::int64_t ts, std::int64_t seq, FAU_t addr = 0) : TimeKey() {
    data.ts = ts;
    data.seq = seq;
    data.address = addr;
  }
  TimeKey(const TimeKey &o) : DatabaseKeyB(&data) { data = o.data; }
  TimeKey &operator=(const TimeKey &o) {
    data = o.data;
    db_key = &data;
    return *this;
  }
  size_t KeySize() override { return sizeof(data); }
  int CompareKey(const DatabaseKeyB &key) const {
    const TimeKeyData &o = *(const TimeKeyData *)key.db_key;
    int c = cmp_i64(data.ts, o.ts);
    return c ? c : cmp_i64(data.seq, o.seq);
  }
  int operator==(const DatabaseKeyB &key) const { return CompareKey(key) == 0; }
  int operator>(const DatabaseKeyB &key) const { return CompareKey(key) > 0; }
  TimeKeyData data;
};

MarketRecord from_stored(const StoredRecord &s) {
  MarketRecord r;
  r.ts = s.ts;
  r.kind = static_cast<MarketRecord::Kind>(s.kind);
  r.underlying = std::string(s.underlying, strnlen(s.underlying, sizeof(s.underlying)));
  if(r.kind == MarketRecord::Kind::Option) {
    auto o = parse_occ(std::string(s.sym, strnlen(s.sym, kSymSize)));
    if(o) r.contract = *o;
  }
  r.bid = s.bid;
  r.ask = s.ask;
  r.last = s.last;
  r.bid_size = s.bid_size;
  r.ask_size = s.ask_size;
  r.volume = s.volume;
  r.open_interest = s.open_interest;
  return r;
}

}  // namespace

struct ChainStore::Impl {
  gxDatabase db;
  ContractKey ck_type;
  TimeKey tk_type;
  gxBtree by_contract{ck_type, kOrder};
  gxBtree by_time{tk_type, kOrder};
  bool open = false;
  std::int64_t next_seq = 0;

  bool read(FAU_t addr, MarketRecord &out) {
    StoredRecord s;
    if(db.Read(&s, sizeof(s), addr) != gxDBASE_NO_ERROR) return false;
    out = from_stored(s);
    return true;
  }
};

ChainStore::ChainStore() : impl_(new Impl) {}
ChainStore::~ChainStore() { close(); }

bool ChainStore::is_open() const { return impl_->open; }

bool ChainStore::open(const std::string &dir, bool create, std::string *error) {
  close();
  auto fail = [&](const std::string &why) {
    if(error) *error = why;
    impl_.reset(new Impl);
    return false;
  };
  fs::path d(dir), data = d / "quotes.gxd", bc = d / "by_contract.btx", bt = d / "by_time.btx";
  bool exists = fs::exists(data);
  if(!exists) {
    if(!create) return fail(dir + ": no chain store (quotes.gxd)");
    std::error_code ec;
    fs::create_directories(d, ec);
    if(impl_->db.Create(data.string().c_str()) != gxDBASE_NO_ERROR) return fail("cannot create " + data.string());
    if(impl_->by_contract.Create(bc.string().c_str()) != gxDBASE_NO_ERROR) return fail("cannot create " + bc.string());
    if(impl_->by_time.Create(bt.string().c_str()) != gxDBASE_NO_ERROR) return fail("cannot create " + bt.string());
  } else {
    if(impl_->db.Open(data.string().c_str()) != gxDBASE_NO_ERROR) return fail("cannot open " + data.string());
    if(impl_->by_contract.Open(bc.string().c_str()) != gxDBASE_NO_ERROR) return fail("cannot open " + bc.string());
    if(impl_->by_time.Open(bt.string().c_str()) != gxDBASE_NO_ERROR) return fail("cannot open " + bt.string());
    impl_->next_seq = static_cast<std::int64_t>(impl_->by_time.NumKeys());
  }
  impl_->open = true;
  return true;
}

void ChainStore::close() {
  if(!impl_ || !impl_->open) return;
  impl_->by_contract.Close();
  impl_->by_time.Close();
  impl_->db.Close();
  impl_->open = false;
}

std::int64_t ChainStore::count() const { return impl_->open ? static_cast<std::int64_t>(impl_->by_time.NumKeys()) : 0; }

bool ChainStore::put(const MarketRecord &r) {
  if(!impl_->open) return false;
  StoredRecord s;
  std::memset(&s, 0, sizeof(s));
  std::string sym = sym_of(r);
  std::strncpy(s.sym, sym.c_str(), kSymSize - 1);
  std::strncpy(s.underlying, r.underlying.c_str(), sizeof(s.underlying) - 1);
  s.ts = r.ts;
  s.seq = impl_->next_seq;
  s.bid = r.bid;
  s.ask = r.ask;
  s.last = r.last;
  s.bid_size = r.bid_size;
  s.ask_size = r.ask_size;
  s.volume = r.volume;
  s.open_interest = r.open_interest;
  s.kind = static_cast<char>(r.kind);
  FAU_t addr = impl_->db.Alloc(sizeof(s));
  if(addr == (FAU_t)0 || impl_->db.Write(&s, sizeof(s), addr) != gxDBASE_NO_ERROR) return false;
  ContractKey ck(sym, r.ts, s.seq, addr), ccmp;
  TimeKey tk(r.ts, s.seq, addr), tcmp;
  if(!impl_->by_contract.Insert(ck, ccmp) || !impl_->by_time.Insert(tk, tcmp)) return false;
  impl_->next_seq++;
  return true;
}

namespace {
// The last key of `sym` with time <= at, from the contract index: PartialFind to the symbol's first key, then
// walk forward (FindNext continues from the key it is given; DataReel's FindPrev is not used after PartialFind)
bool last_at_or_before(gxBtree &bt, const std::string &sym, Timestamp at, ContractKey &out) {
  ContractKey k(sym, INT64_MIN, INT64_MIN), cmp;
  if(!bt.PartialFind(k, cmp)) return false;
  bool found = false;
  do {
    std::string ksym(k.data.sym, strnlen(k.data.sym, kSymSize));
    if(ksym != sym || k.data.ts > at) break;
    out = k;
    found = true;
  } while(bt.FindNext(k, cmp));
  return found;
}
}  // namespace

std::optional<MarketRecord> ChainStore::quote_at(const OccSymbol &contract, Timestamp at) {
  if(!impl_->open) return std::nullopt;
  ContractKey k;
  MarketRecord r;
  if(!last_at_or_before(impl_->by_contract, contract.to_occ21(), at, k) || !impl_->read(k.data.address, r))
    return std::nullopt;
  return r;
}

std::optional<MarketRecord> ChainStore::underlying_at(const std::string &ticker, Timestamp at) {
  if(!impl_->open) return std::nullopt;
  ContractKey k;
  MarketRecord r;
  if(!last_at_or_before(impl_->by_contract, "=" + ticker, at, k) || !impl_->read(k.data.address, r)) return std::nullopt;
  return r;
}

std::vector<MarketRecord> ChainStore::chain_at(const std::string &ticker, Timestamp at) {
  std::vector<MarketRecord> out;
  if(!impl_->open || ticker.empty() || ticker.size() > 6) return out;
  std::string prefix = ticker;
  prefix.resize(6, ' ');   // the padded root: AAPL matches "AAPL  ..." only, not AAPL1
  ContractKey k(prefix, INT64_MIN, INT64_MIN), cmp;
  if(!impl_->by_contract.PartialFind(k, cmp)) return out;
  std::string current;
  FAU_t best = 0;
  auto flush = [&]() {
    MarketRecord r;
    if(best && impl_->read(best, r)) out.push_back(r);
    best = 0;
  };
  do {
    std::string sym(k.data.sym, strnlen(k.data.sym, kSymSize));
    if(sym.compare(0, 6, prefix) != 0) break;
    if(sym != current) {
      flush();
      current = sym;
    }
    if(k.data.ts <= at) best = k.data.address;
  } while(impl_->by_contract.FindNext(k, cmp));
  flush();
  return out;
}

std::vector<MarketRecord> ChainStore::range(Timestamp from, Timestamp to) {
  std::vector<MarketRecord> out;
  if(!impl_->open) return out;
  TimeKey k(from, INT64_MIN), cmp;
  if(!impl_->by_time.PartialFind(k, cmp)) return out;
  do {
    if(k.data.ts > to) break;
    MarketRecord r;
    if(impl_->read(k.data.address, r)) out.push_back(r);
  } while(impl_->by_time.FindNext(k, cmp));
  return out;
}

bool ChainStore::time_span(Timestamp &first, Timestamp &last) {
  if(!impl_->open || impl_->by_time.NumKeys() == 0) return false;
  TimeKey a, b;
  if(!impl_->by_time.FindFirst(a) || !impl_->by_time.FindLast(b)) return false;
  first = a.data.ts;
  last = b.data.ts;
  return true;
}

std::int64_t import_source(MarketDataSource &src, ChainStore &store, std::string *error) {
  std::int64_t n = 0;
  MarketRecord r;
  while(src.next(r)) {
    if(!store.put(r)) {
      if(error) *error = "store write failed";
      return -1;
    }
    n++;
  }
  if(!src.error().empty()) {
    if(error) *error = src.error();
    return -1;
  }
  return n;
}

namespace {
// quotes.gxd as gxDatabase writes it (DataReel 7.5, 64-bit): the file header, then per record a 32-byte block header
// (check word, block size, status, checksum) and the record. Records are never removed or changed in size.
constexpr std::size_t kFileHeader = 104, kBlockHeader = 32, kBlock = kBlockHeader + sizeof(StoredRecord);
constexpr std::uint64_t kCheckWord = 0xfefe;
constexpr char kLive = 'N';
static_assert(kBlock == 152, "the stored record changed: scan_quotes must follow");

std::int64_t scan_stored(const std::string &path, const std::function<bool(const StoredRecord &)> &each, std::string *error) {
  auto fail = [&](const std::string &why) {
    if(error) *error = path + ": " + why;
    return std::int64_t(-1);
  };
  std::ifstream in(path, std::ios::binary);
  char head[kFileHeader];
  if(!in || !in.read(head, sizeof(head))) return fail("cannot be read");
  if(std::memcmp(head + 32, "GXDBASE64E", 10) != 0) return fail("not a DataReel 64-bit database file");
  std::int64_t n = 0;
  char b[kBlock];
  while(in.read(b, sizeof(b))) {
    std::uint64_t word, size;
    std::memcpy(&word, b, 8);
    std::memcpy(&size, b + 8, 8);
    if(word != kCheckWord || size != kBlock || b[16] != kLive) return fail("record " + std::to_string(n) + " is damaged");
    StoredRecord s;
    std::memcpy(&s, b + kBlockHeader, sizeof(s));
    n++;
    if(!each(s)) return fail("stopped at record " + std::to_string(n));
  }
  return n;
}
}  // namespace

std::int64_t scan_quotes(const std::string &path, const std::function<bool(const MarketRecord &)> &each, std::string *error) {
  return scan_stored(path, [&](const StoredRecord &s) { return each(from_stored(s)); }, error);
}

std::int64_t rebuild_store(const std::vector<std::string> &quotes, const std::string &dir, std::string *error) {
  if(fs::exists(fs::path(dir) / "quotes.gxd")) {
    if(error) *error = dir + " holds a store already";
    return -1;
  }
  ChainStore store;
  if(!store.open(dir, true, error)) return -1;
  // What the store holds, per record without its insertion number, counted only when there is a second file
  std::unordered_map<std::string, int> have;
  auto identity = [](StoredRecord s) {
    s.seq = 0;
    return std::string(reinterpret_cast<const char *>(&s), sizeof(s));
  };
  for(std::size_t f = 0; f < quotes.size(); f++) {
    std::unordered_map<std::string, int> seen;
    std::int64_t n = scan_stored(quotes[f], [&](const StoredRecord &s) {
      if(quotes.size() > 1) {
        const std::string id = identity(s);
        const int k = ++seen[id];
        int &h = have[id];
        if(k <= h) return true;
        h = k;
      }
      return store.put(from_stored(s));
    }, error);
    if(n < 0) return -1;
  }
  return store.count();
}

DbReplaySource::DbReplaySource(ChainStore &store, Timestamp from, Timestamp to) {
  if(!store.is_open()) error_ = "store not open";
  else rows_ = store.range(from, to);
}

bool DbReplaySource::next(MarketRecord &out) {
  if(pos_ >= rows_.size()) return false;
  out = rows_[pos_++];
  return true;
}

}  // namespace ooa
