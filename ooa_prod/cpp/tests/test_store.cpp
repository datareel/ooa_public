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
// Market data: CSV parsing, the synthetic source, money/time text, and the DataReel chain store (import,
// latest quote at a time, chain snapshots, time-ordered replay, reopen).
// ----------------------------------------------------------- //
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "chain_store.h"
#include "quote_recorder.h"
#include "calendar.h"
#include "scenario.h"
#include "test_main.h"

using namespace scen;
namespace fs = std::filesystem;

namespace {
struct TempDir {
  fs::path dir;
  explicit TempDir(const char *name) {
    const char *t = std::getenv("TMPDIR");
    dir = fs::path(t && *t ? t : "/tmp") / (std::string(name) + "_" + std::to_string(::getpid()));
    fs::remove_all(dir);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
}  // namespace

TEST(money_and_time_text) {
  Price p;
  CHECK(parse_money("4.76", p) && p == 47600);
  CHECK(parse_money("-0.05", p) && p == -500);
  CHECK(parse_money("12", p) && p == 120000);
  CHECK(parse_money("0.00010", p) && p == 1);
  CHECK(!parse_money("0.00001", p));
  CHECK(!parse_money("1.2.3", p));
  CHECK(!parse_money("", p));
  CHECK_EQ(money_text(47600), std::string("4.76"));
  CHECK_EQ(money_text(-5), std::string("-0.0005"));
  CHECK_EQ(money_text(0), std::string("0"));
  CHECK_EQ(money_text(INT64_MIN), std::string("-922337203685477.5808"));
  Timestamp t;
  CHECK(parse_time("2026-11-27T09:30:00", t));
  CHECK_EQ(eastern_iso(t), std::string("2026-11-27T09:30:00"));
  Timestamp z;
  CHECK(parse_time("2026-11-27T14:30:00Z", z) && z == t);
  CHECK(parse_time("2026-11-27T09:30", z) && z == t);
  CHECK(parse_time(std::to_string(t), z) && z == t);
  CHECK(!parse_time("2026-11-27T25:00", z));
  CHECK_EQ(json_quote("a\"b\\c\n"), std::string("\"a\\\"b\\\\c\\n\""));
  CHECK_EQ(JsonObj().add("a", 1).add("b", "x").money("c", 15000).dump(), std::string("{\"a\": 1, \"b\": \"x\", \"c\": 1.5}"));
}

TEST(csv_records) {
  MarketRecord r;
  std::string why;
  CHECK(parse_csv_record("2026-12-14T10:00:00,O,XYZ261218C00100000,2.00,2.10,2.05,10,12,500,1000", r, &why));
  CHECK_EQ(r.bid, Price(20000));
  CHECK_EQ(r.ask_size, std::int64_t(12));
  CHECK_EQ(r.open_interest, std::int64_t(1000));
  CHECK(parse_csv_record("2026-12-14T10:00:00,U,XYZ,,,101.5,,,,", r, &why));
  CHECK_EQ(r.last, Price(1015000));
  CHECK_EQ(r.volume, std::int64_t(-1));
  CHECK(!parse_csv_record("2026-12-14T10:00:00,O,XYZ261218C00100000,2.20,2.10,2.05,10,12,500,1000", r, &why));
  CHECK_EQ(why, std::string("crossed quote (bid > ask)"));
  CHECK(!parse_csv_record("2026-12-14T10:00:00,X,XYZ,1,2,3,,,,", r, &why));
  CHECK(!parse_csv_record("2026-12-14T10:00:00,O,XYZ,1,2,3", r, &why));
  // The writer's rows read back the same
  MarketRecord o = opt("2026-12-14T10:00:00", "XYZ261218P00095000", "1.50", "1.60", 5, 7, 300, 40), back;
  CHECK(parse_csv_record(o.csv(), back));
  CHECK(back.contract == o.contract && back.bid == o.bid && back.ask_size == o.ask_size && back.volume == o.volume);
}

TEST(csv_source_rejects_disorder) {
  TempDir d("ooa_test_csv");
  fs::create_directories(d.dir);
  std::string path = (d.dir / "q.csv").string();
  std::ofstream(path) << "# test\n" << csv_header() << "\n"
                      << "2026-12-14T10:00:00,U,XYZ,,,101,,,,\n"
                      << "2026-12-14T09:00:00,U,XYZ,,,100,,,,\n";
  CsvReplaySource src(path);
  MarketRecord r;
  CHECK(src.next(r));
  CHECK(!src.next(r));
  CHECK(src.error().find("out of time order") != std::string::npos);
}

TEST(synthetic_source_is_deterministic) {
  SyntheticConfig c;
  c.start = Date{2026, 12, 5};   // a Saturday: starts Monday 12/7
  c.expiries = {Date{2026, 12, 11}};
  c.days = 2;
  SyntheticSource a(c), b(c);
  auto ra = read_all(a), rb = read_all(b);
  CHECK_EQ(ra.size(), std::size_t(2 * 13 * (1 + 10)));
  bool same = ra.size() == rb.size();
  for(std::size_t i = 0; same && i < ra.size(); i++) same = ra[i].csv() == rb[i].csv();
  CHECK(same);
  CHECK(utc_to_eastern_date(ra.front().ts) == (Date{2026, 12, 7}));
  for(const auto &r : ra)
    if(r.kind == MarketRecord::Kind::Option) CHECK(r.ask > r.bid);
  SplitMix64 g(42);
  double sum = 0, sq = 0;
  for(int i = 0; i < 20000; i++) {
    double x = g.normal();
    sum += x;
    sq += x * x;
  }
  CHECK(std::fabs(sum / 20000) < 0.03);
  CHECK(std::fabs(sq / 20000 - 1) < 0.05);
}

TEST(chain_store_import_and_queries) {
  TempDir d("ooa_test_store");
  std::vector<MarketRecord> rows = {
      und("2026-12-14T10:00:00", "XYZ", "101.00"),
      opt("2026-12-14T10:00:00", "XYZ261218C00100000", "2.00", "2.10"),
      opt("2026-12-14T10:00:00", "XYZ261218P00095000", "0.40", "0.45"),
      opt("2026-12-14T10:00:00", "XYZ1  261218C00100000", "1.00", "1.10"),   // adjusted root: not in XYZ's chain
      opt("2026-12-14T10:00:00", "XY261218C00100000", "9.00", "9.10"),      // XY sorts before XYZ
      und("2026-12-14T11:00:00", "XYZ", "102.00"),
      opt("2026-12-14T11:00:00", "XYZ261218C00100000", "2.50", "2.60"),
      opt("2026-12-15T10:00:00", "XYZ261218C00100000", "3.00", "3.10"),
  };
  {
    ChainStore s;
    std::string err;
    CHECK(s.open(d.dir.string(), true, &err));
    VectorSource src(rows);
    CHECK_EQ(import_source(src, s, &err), std::int64_t(rows.size()));
    auto q = s.quote_at(*parse_occ("XYZ261218C00100000"), et("2026-12-14T10:30:00"));
    CHECK(q.has_value());
    if(q) CHECK_EQ(q->bid, usd("2.00"));
    q = s.quote_at(*parse_occ("XYZ261218C00100000"), et("2026-12-14T11:00:00"));
    if(q) CHECK_EQ(q->bid, usd("2.50"));
    q = s.quote_at(*parse_occ("XYZ261218C00100000"), et("2026-12-20T00:00:00"));
    if(q) CHECK_EQ(q->bid, usd("3.00"));
    CHECK(!s.quote_at(*parse_occ("XYZ261218C00100000"), et("2026-12-14T09:59:59")).has_value());
    CHECK(!s.quote_at(*parse_occ("XYZ261218C00105000"), et("2026-12-20T00:00:00")).has_value());
    auto u = s.underlying_at("XYZ", et("2026-12-14T10:59:00"));
    CHECK(u.has_value());
    if(u) CHECK_EQ(u->last, usd("101.00"));
    auto chain = s.chain_at("XYZ", et("2026-12-14T12:00:00"));
    CHECK_EQ(chain.size(), std::size_t(2));   // the 100 call (11:00 quote) and the 95 put
    if(chain.size() == 2) {
      CHECK(chain[0].contract.right == OptionRight::Call);
      CHECK_EQ(chain[0].bid, usd("2.50"));
      CHECK(chain[1].contract.right == OptionRight::Put);
    }
    Timestamp f, l;
    CHECK(s.time_span(f, l));
    CHECK_EQ(f, et("2026-12-14T10:00:00"));
    CHECK_EQ(l, et("2026-12-15T10:00:00"));
  }
  {
    // Reopen: replay in time then import order; appends continue the sequence
    ChainStore s;
    CHECK(s.open(d.dir.string(), false));
    CHECK_EQ(s.count(), std::int64_t(rows.size()));
    DbReplaySource src(s);
    auto back = read_all(src);
    CHECK_EQ(back.size(), rows.size());
    bool same = back.size() == rows.size();
    for(std::size_t i = 0; same && i < rows.size(); i++) same = back[i].csv() == rows[i].csv();
    CHECK(same);
    CHECK(s.put(und("2026-12-14T10:00:00", "XYZ", "101.10")));
    auto r = s.range(et("2026-12-14T10:00:00"), et("2026-12-14T10:00:00"));
    CHECK_EQ(r.size(), std::size_t(6));
    if(r.size() == 6) CHECK_EQ(r.back().last, usd("101.10"));   // same time: after the earlier imports
  }
  ChainStore none;
  std::string err;
  CHECK(!none.open((d.dir / "missing").string(), false, &err));
  CHECK(!err.empty());
}

TEST(quote_recorder_minute_samples) {
  // One sample a minute: the underlying, the near-the-money strikes of the first expirations, and held contracts
  TempDir d("ooa_test_recorder");
  RecorderConfig rc;
  rc.dir = (d.dir / "db").string();
  rc.min_free_gb = 0;
  rc.expiries = 1;
  rc.strikes_each_side = 1;
  QuoteRecorder rec(rc);
  Timestamp t = eastern_to_utc(Date{2026, 12, 14}, 10, 0, 5);
  MarketRecord u;
  u.ts = t;
  u.kind = MarketRecord::Kind::Underlying;
  u.underlying = "XYZ";
  u.last = 1000000;   // 100
  rec.observe(u);
  auto opt = [&](const char *occ) {
    MarketRecord r;
    r.ts = t;
    r.kind = MarketRecord::Kind::Option;
    r.contract = *parse_occ(occ);
    r.underlying = "XYZ";
    r.bid = 10000;
    r.ask = 11000;
    rec.observe(r);
  };
  for(const char *k : {"XYZ261218C00090000", "XYZ261218C00095000", "XYZ261218C00100000", "XYZ261218C00105000",
                       "XYZ261218C00110000", "XYZ261231C00100000", "XYZ261231C00130000"})
    opt(k);
  // near the money, first expiry, 1 strike each side: 95, 100, 105 of Dec 18; plus the held Dec 31 130 call
  int n = rec.flush(t, {"XYZ261231C00130000"});
  CHECK_EQ(n, 5);   // the underlying + 3 + 1 held
  CHECK_EQ(rec.flush(t + 10 * kNsPerSecond, {}), 0);   // not a minute yet
  CHECK_EQ(rec.flush(t + 70 * kNsPerSecond, {}), 0);   // a minute, but nothing new
  ChainStore st;
  CHECK(st.open((d.dir / "db" / "2026-12-14").string(), false));
  CHECK_EQ(st.count(), std::int64_t(5));
  CHECK(st.quote_at(*parse_occ("XYZ261231C00130000"), t + kNsPerSecond).has_value());
  CHECK(!st.quote_at(*parse_occ("XYZ261218C00090000"), t + kNsPerSecond).has_value());
  st.close();
  // Old days are removed when a new day opens
  fs::create_directories(d.dir / "db" / "2026-01-02");
  RecorderConfig r2 = rc;
  QuoteRecorder rec2(r2);
  u.ts = eastern_to_utc(Date{2026, 12, 15}, 10, 0);
  rec2.observe(u);
  CHECK_EQ(rec2.flush(u.ts, {}), 1);
  CHECK(!fs::exists(d.dir / "db" / "2026-01-02"));
  // The disk guard
  RecorderConfig r3 = rc;
  r3.min_free_gb = 1e9;
  QuoteRecorder rec3(r3);
  rec3.observe(u);
  CHECK_EQ(rec3.flush(u.ts, {}), 0);
  CHECK(rec3.last_note().find("disk guard") != std::string::npos);
}

int main() { return ooa_test::run_all(); }
