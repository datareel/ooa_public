#!/bin/sh
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# test_cli.sh OOA_BINARY SAMPLES_DIR: the ooa command line end to end on synthetic data (no market data, no keys).
#   synth -> import into the DataReel store -> clock / chain / quote -> order -> run (csv and db) -> views
#   The csv and db replays write byte-identical journals, and a rerun is byte-identical too.
set -u
OOA=$1
SAMPLES=$2
T=$(mktemp -d "${TMPDIR:-/tmp}/ooa_test_cli.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL $*"; exit 1; }
ok() { echo "ok   $*"; }

"$OOA" synth --out "$T/syn.csv" --days 5 --seed 3 >/dev/null || fail synth
ok synth
"$OOA" import --csv "$T/syn.csv" --db "$T/db" | grep -q "imported 1365 records" || fail import
ok import
"$OOA" clock --db "$T/db" | grep -q "2026-12-07T09:30:00 ET .. 2026-12-11T16:00:00 ET" || fail clock
ok clock
"$OOA" chain --db "$T/db" SYN --at 2026-12-08T10:00 | grep -q "SYN   261211C00100000" || fail chain
ok chain
"$OOA" quote --db "$T/db" SYN261218P00095000 --at 2026-12-09T12:00 | grep -q "2026-12-09T11:40:00" || fail quote
ok quote
"$OOA" order --orders "$T/o.csv" 2026-12-07T10:00 BTO SYN261211C00100000 2 --decision "why=cli test" >/dev/null || fail order
"$OOA" order --orders "$T/o.csv" 2026-12-07T10:00 STO SYN261218P00095000 1 >/dev/null || fail order
"$OOA" order --orders "$T/o.csv" 2026-12-08T10:00 BTO SYN261218C00105000 1 0.40 >/dev/null || fail order
"$OOA" order --orders "$T/o.csv" 2026-12-08T10:00 BUY SYN261218C00105000 1 2>/dev/null && fail "order accepted a bad intent"
ok order
"$OOA" run --data "csv:$T/syn.csv" --orders "$T/o.csv" --journal "$T/j1.jsonl" --fees "$SAMPLES/fees.cfg" >/dev/null || fail "run csv"
"$OOA" run --data "db:$T/db" --orders "$T/o.csv" --journal "$T/j2.jsonl" --fees "$SAMPLES/fees.cfg" >/dev/null || fail "run db"
"$OOA" run --data "db:$T/db" --orders "$T/o.csv" --journal "$T/j3.jsonl" --fees "$SAMPLES/fees.cfg" >/dev/null || fail "rerun db"
cmp -s "$T/j1.jsonl" "$T/j2.jsonl" || fail "csv and db journals differ"
cmp -s "$T/j2.jsonl" "$T/j3.jsonl" || fail "rerun journal differs"
ok "run (csv and db journals byte-identical, rerun identical)"
grep -q '"event": "invariant_violation"' "$T/j1.jsonl" && fail "invariant violation"
grep -q '"event": "fill"' "$T/j1.jsonl" || fail "no fills"
grep -q '"decision": {"why": "cli test"}' "$T/j1.jsonl" || fail "decision not journaled"
ok "journal (fills, decisions, no violations)"
"$OOA" account --journal "$T/j1.jsonl" | grep -q buying_power || fail account
"$OOA" positions --journal "$T/j1.jsonl" | grep -q "S:SYN\|no open positions" || fail positions
"$OOA" pnl --journal "$T/j1.jsonl" | grep -q realized || fail pnl
ok "account / positions / pnl"
"$OOA" run --data synthetic:3 --journal "$T/j4.jsonl" >/dev/null || fail "run synthetic"
ok "run synthetic"
"$OOA" report --journal "$T/j1.jsonl" | grep -q "max drawdown" || fail report
ok report
"$OOA" order --orders "$T/m.csv" 2026-12-07T10:00 COMBO "BTO:SYN261218C00100000*1|STO:SYN261218C00105000*1" 1 >/dev/null || fail "combo order"
"$OOA" order --orders "$T/m.csv" 2026-12-07T10:00 STO SYN261218P00095000 2 >/dev/null || fail "order"
"$OOA" order --orders "$T/m.csv" 2026-12-07T10:30 STC SYN261211C00100000 1 --type stop --stop 0.50 --tif GTC 2>/dev/null >/dev/null || fail "stop order"
"$OOA" run --data "db:$T/db" --orders "$T/m.csv" --journal "$T/j5.jsonl" --account margin --early-assignment 0.2,0.9,7 >/dev/null || fail "run margin"
grep -q '"intent": "COMBO"' "$T/j5.jsonl" || fail "combo not journaled"
grep -q '"initial_requirement"' "$T/j5.jsonl" || fail "margin snapshot"
"$OOA" account --journal "$T/j5.jsonl" | grep -q maintenance_requirement || fail "margin account view"
ok "margin account run (combo, stop, early assignment model)"
"$OOA" run --data "db:$T/db" --journal "$T/j6.jsonl" --strategy flow:SYN >/dev/null || fail "run strategy"
ok "run --strategy flow"
"$OOA" surface --db "$T/db" SYN --at 2026-12-08T12:00 | grep -q "calendar check" || fail surface
ok surface
"$OOA" whatif --db "$T/db" --journal "$T/j1.jsonl" --at 2026-12-08T12:00 --days 1 | grep -q "P&L by spot shift" || fail whatif
ok whatif
"$OOA" attribute --db "$T/db" --journal "$T/j1.jsonl" --from 2026-12-08T10:00 --to 2026-12-08T14:00 | grep -q "^total" || fail attribute
ok attribute
# Model cores: a host over paced synthetic data; a core added, one removed, one edited while it runs
C="$T/cores"
"$OOA" cores add d1 --root "$C" --presets "$SAMPLES/../../automate/ooa_traders.example.json" --preset stub_directional --underlyings SYN >/dev/null || fail "cores add"
"$OOA" cores add p1 --root "$C" --presets "$SAMPLES/../../automate/ooa_traders.example.json" --preset stub_premium --underlyings SYN >/dev/null || fail "cores add 2"
"$OOA" cores host --root "$C" --data synthetic:11 --underlying SYN --spot 100 --days 3 --expiries 2026-12-11,2026-12-18 \
  --strikes 90,95,100,105,110 --pace-ms 20 --rescan-sec 1 > "$T/host.txt" 2>&1 &
HOST=$!
sleep 1.5
"$OOA" cores list --root "$C" | grep -q "^d1 .* yes  *yes" || fail "cores list running"
"$OOA" cores add n1 --root "$C" --presets "$SAMPLES/../../automate/ooa_traders.example.json" --preset stub_naked_guard --underlyings SYN >/dev/null || fail "cores add 3"
kill -HUP $HOST
sleep 1.5
"$OOA" cores remove n1 --root "$C" >/dev/null || fail "cores remove"
sed -i 's/"every_min": 30/"every_min": 60/' "$C/d1/core.json"
sleep 2.5
"$OOA" cores host-set fees=/no/such/file --root "$C" >/dev/null 2>&1 && fail "host-set took a missing file"
"$OOA" cores host-set max_quote_age_sec=300 --root "$C" >/dev/null 2>&1 && fail "host-set loosened without asking"
"$OOA" cores host-set snapshot_sec=120 --root "$C" >/dev/null || fail "host-set"
sleep 1.6
echo '{"snapshot_sec": "often"}' > "$C/host_settings.json"
sleep 1.6
grep -q '"state": "stopped"' "$C/host.json" && fail "the host stopped on a wrong setting"
"$OOA" cores reload-keys --root "$C" >/dev/null || fail "reload-keys"
sleep 1.6
[ -e "$C/RELOAD_KEYS" ] && fail "RELOAD_KEYS not taken"
kill -TERM $HOST
wait $HOST || fail "cores host exit"
grep -q "(host) updated: snapshot_sec 300 -> 120" "$C/host.log" || fail "host.log: host-set"
grep -q "(host) refused: host_settings.json: snapshot_sec must be" "$C/host.log" || fail "host.log: wrong host setting"
for w in "n1 started" "n1 stopped: removed" "n1 removed: moved" "d1 updated"; do grep -q "$w" "$C/host.log" || fail "host.log: $w"; done
grep -q '"state": "stopped"' "$C/host.json" || fail "host.json stopped"
ok "cores host: add / remove / edit while running"
"$OOA" run --data "db:$T/db" --orders "$T/o.csv" --journal "$T/j7.jsonl" --api-port 0 --web "$SAMPLES/../../cpp/web" --hold 3 > "$T/api.txt" &
sleep 1.5
PORT=$(sed -n 's/.*127.0.0.1:\([0-9]*\).*/\1/p' "$T/api.txt")
[ -n "$PORT" ] || fail "api port"
if command -v curl >/dev/null; then
  curl -s "http://127.0.0.1:$PORT/api/account" | grep -q buying_power || fail "api account"
  curl -s "http://127.0.0.1:$PORT/" | grep -q "OOA Monitor" || fail "web ui"
  ok "api + web ui over http"
fi
wait
echo "test_cli: all passed"
