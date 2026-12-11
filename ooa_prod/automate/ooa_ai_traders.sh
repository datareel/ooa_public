#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_ai_traders.sh demo                 the example AI traders (automate/ooa_traders.example.json: stub models, no AI
#                                        cost) over the demo quotes -> $OOA_DATA/traders, then the scoreboard
# ooa_ai_traders.sh live                 the enabled traders of $OOA_TRADERS_CONFIG (default ~/.config/ooa/traders.json,
#                                        copied from the example on the first run) live on Alpaca OPRA snapshots
#                                        -> $OOA_DATA/traders_live (virtual fills only; keys via drsecrets.sh or `ooa keys`)
# ooa_ai_traders.sh scoreboard [DIR]     the scoreboard
# ooa_ai_traders.sh kill NAME [REASON] | resume NAME     a trader's kill switch (its KILL file)
# AI keys: claude_code traders use the logged-in Claude Code (auth cli) or ANTHROPIC_API_KEY (auth api_key);
# api traders ANTHROPIC_API_KEY (or key_env). Keys come only from the environment, loaded from the encrypted secrets
# store (drsecrets.sh; OOA_DRSECRETS_AI_GROUPS); no plain text key file is read, no live trading key is accepted.
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
OOA="$REPO/cpp/bin/ooa"
DATA="${OOA_DATA:-$HOME/ooa_data}"
export OOA_REPO="${OOA_REPO:-$REPO}"
case "${1:-demo}" in
  demo)
    D="$DATA/demo"
    mkdir -p "$D"
    [ -s "$D/quotes.csv" ] || "$OOA" synth --out "$D/quotes.csv" --days 5 --seed 11 --underlying SYN --spot 100 \
        --expiries 2026-12-11,2026-12-18,2027-01-15 --strikes 85,90,95,100,105,110,115 >/dev/null || exit 1
    exec "$OOA" traders run --config "${OOA_TRADERS_CONFIG:-$REPO/automate/ooa_traders.example.json}" --data "csv:$D/quotes.csv" \
         --out "$DATA/traders" ;;
  live)
    CFG="${OOA_TRADERS_CONFIG:-$HOME/.config/ooa/traders.json}"
    [ -s "$CFG" ] || { mkdir -p "$(dirname "$CFG")"; cp "$REPO/automate/ooa_traders.example.json" "$CFG"; echo "wrote $CFG (edit it: enable the traders to run live)"; }
    SECRETS="${DRSECRETS:-$HOME/git/osa_prod/automate/drsecrets.sh}"
    # shellcheck disable=SC1090
    [ -n "${APCA_API_KEY_ID:-}" ] || source "$SECRETS" news >/dev/null 2>&1
    # The AI cores' model keys, from the same encrypted store (no plain text key files, 12/10/2026):
    # OOA_DRSECRETS_AI_GROUPS="gemini ..." names the drsecrets groups that set the cores' key_env variables
    for g in ${OOA_DRSECRETS_AI_GROUPS:-}; do
      # shellcheck disable=SC1090
      source "$SECRETS" "$g" >/dev/null 2>&1 || echo "WARNING - drsecrets: group $g is not loaded" >&2
    done
    exec "$OOA" traders live --config "$CFG" --out "$DATA/traders_live" --feed "${OOA_FEED:-opra}" ;;
  scoreboard) exec "$OOA" traders scoreboard --dir "${2:-$DATA/traders}" ;;
  kill) exec "$OOA" traders kill "${2:?NAME}" --dir "${OOA_TRADERS_DIR:-$DATA/traders}" --reason "${3:-stopped by hand}" ;;
  resume) exec "$OOA" traders resume "${2:?NAME}" --dir "${OOA_TRADERS_DIR:-$DATA/traders}" ;;
  *) sed -n 7,16p "$0"; exit 1 ;;
esac
