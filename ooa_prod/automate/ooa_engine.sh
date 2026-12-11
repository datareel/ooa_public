#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_engine.sh demo [PORT]                the replay engine on synthetic quotes, held open for the windows
# ooa_engine.sh live TICKERS [PORT]        live paper trading on Alpaca OPRA snapshots (virtual fills only)
#
# The engine serves its API (and the web UI) on 127.0.0.1:PORT (default $OOA_API_PORT or 8787); the OOA windows
# (ooa_manual_trader, ooa_portfolio, ooa_vol_surface, the AI traders) talk to it. Data under $OOA_DATA
# (default ~/ooa_data). The Alpaca data keys come from the environment (drsecrets.sh news when present:
# $DRSECRETS, default ~/git/osa_prod/automate/drsecrets.sh, read only), else from OOA's encrypted key store
# (`ooa keys`, docs/keys.md). They are never printed; no plain text key file is read.
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
OOA="$REPO/cpp/bin/ooa"
DATA="${OOA_DATA:-$HOME/ooa_data}"
mode="${1:-demo}"
case "$mode" in
  demo)
    PORT="${2:-${OOA_API_PORT:-8787}}"
    D="$DATA/demo"
    mkdir -p "$D"
    [ -s "$D/quotes.csv" ] || "$OOA" synth --out "$D/quotes.csv" --days 5 --seed 11 --underlying SYN --spot 100 \
        --expiries 2026-12-11,2026-12-18,2027-01-15 --strikes 85,90,95,100,105,110,115 >/dev/null || exit 1
    if [ ! -s "$D/orders.csv" ]; then
      "$OOA" order --orders "$D/orders.csv" 2026-12-07T10:00 BTO SYN261218C00100000 3 --decision "why=demo" >/dev/null
      "$OOA" order --orders "$D/orders.csv" 2026-12-07T10:00 STO SYN261218P00090000 2 --decision "why=demo" >/dev/null
      "$OOA" order --orders "$D/orders.csv" 2026-12-07T10:30 COMBO "BTO:SYN270115C00105000*1|STO:SYN270115C00115000*1" 2 >/dev/null
    fi
    exec "$OOA" run --data "csv:$D/quotes.csv" --orders "$D/orders.csv" --journal "$D/journal.jsonl" --account margin \
         --until 2026-12-09T11:00 --api-port "$PORT" --web "$REPO/cpp/web" --hold 0 ;;
  live)
    TICKERS="${2:?usage: ooa_engine.sh live TICKER[,TICKER...] [PORT]}"
    PORT="${3:-${OOA_API_PORT:-8787}}"
    D="$DATA/live"
    mkdir -p "$D"
    SECRETS="${DRSECRETS:-$HOME/git/osa_prod/automate/drsecrets.sh}"
    # shellcheck disable=SC1090
    [ -n "${APCA_API_KEY_ID:-}" ] || source "$SECRETS" news >/dev/null 2>&1
    exec "$OOA" live --underlyings "$TICKERS" --feed "${OOA_FEED:-opra}" --journal "$D/journal.jsonl" --resume \
         --record "$D/quotes_$(date +%Y%m%d).csv" --account margin --api-port "$PORT" --web "$REPO/cpp/web" ;;
  *) sed -n 7,14p "$0"; exit 1 ;;
esac
