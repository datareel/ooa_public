#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_cores.sh: model cores (docs/cores.md): several AI options trader cores in one host process; cores are added,
# removed, enabled, disabled, edited and promoted while the host runs (no process restarts).
#
# ooa_cores.sh list                        the cores, their role (production / candidate), enabled, running
# ooa_cores.sh presets                     the presets (automate/ooa_traders.example.json trader names)
# ooa_cores.sh add NAME [--preset P] [--file core.json] [--underlyings SPY,QQQ] [--cash 100000] [--disabled]
# ooa_cores.sh show NAME | enable NAME | disable NAME | remove NAME | promote NAME
# ooa_cores.sh set NAME key=value ... [--allow-looser]   change settings (checked first; a running host applies them)
# ooa_cores.sh check [NAME] [--file core.json]           is a core.json right? (read only)
# ooa_cores.sh host-show | host-set key=value ... [--allow-looser]   the host's own settings, changed while it runs
# ooa_cores.sh reload-keys                 the running host reads its keys again, tests them, then uses them
# ooa_cores.sh scoreboard                  every core's scoreboard
# ooa_cores.sh host                        the host, live on Alpaca OPRA snapshots (virtual fills only; Alpaca keys
#                                          via drsecrets.sh); rescans every 5 s (SIGHUP: now); SIGTERM stops it
# ooa_cores.sh demo                        the host over synthetic quotes, paced, into $OOA_DATA/cores_demo
# ooa_cores.sh reload                      SIGHUP the running host (rescan now)
# ooa_cores.sh site [once|export|loop]     the website export of the production core (docs/website.md); the host
#                                          runs "loop" beside it unless OOA_SITE_PUBLISH=0
# Root: $OOA_CORES (default $OOA_DATA/cores, OOA_DATA default ~/ooa_data).
# OOA_STANDALONE=1 (~/.config/ooa/ooa.env; off by default): OOA on a node of its own, apart from OSA: its own Alpaca
# news, ideas and open interest (automate/ooa_standalone_feeds.py), no OSA files (docs/standalone.md).
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
OOA="$REPO/cpp/bin/ooa"
DATA="${OOA_DATA:-$HOME/ooa_data}"
ROOT="${OOA_CORES:-$DATA/cores}"
export OOA_REPO="${OOA_REPO:-$REPO}"
cmd="${1:-list}"
[ $# -gt 0 ] && shift
case "$cmd" in
  list|status|presets|scoreboard) exec "$OOA" cores "$cmd" --root "$ROOT" "$@" ;;
  check|host-show|host-set|reload-keys) exec "$OOA" cores "$cmd" "$@" --root "$ROOT" ;;
  add|show|set|enable|disable|remove|promote) exec "$OOA" cores "$cmd" "${1:?NAME}" --root "$ROOT" "${@:2}" ;;
  host)
    SECRETS="${DRSECRETS:-$HOME/git/osa_prod/automate/drsecrets.sh}"
    # shellcheck disable=SC1090
    [ -n "${APCA_API_KEY_ID:-}" ] || source "$SECRETS" news >/dev/null 2>&1
    # Where the running host reads its keys again (ooa cores reload-keys): the same secrets loader
    export OOA_KEYS_REFRESH="${OOA_KEYS_REFRESH:-$REPO/automate/ooa_keys_refresh.sh}"
    # The AI cores' model keys, from the same encrypted store (no plain text key files, 12/10/2026):
    # OOA_DRSECRETS_AI_GROUPS="gemini ..." names the drsecrets groups that set the cores' key_env variables
    for g in ${OOA_DRSECRETS_AI_GROUPS:-}; do
      # shellcheck disable=SC1090
      source "$SECRETS" "$g" >/dev/null 2>&1 || echo "WARNING - drsecrets: group $g is not loaded" >&2
    done
    # The website: publish the production core's trades and results every OOA_SITE_EVERY seconds beside the host
    # (automate/ooa_site_publish.sh; uploads only with OOA_UPLOAD=1). OOA_SITE_PUBLISH=0 turns it off.
    # SIGTERM / SIGINT (the process manager's stop) go to the host; when it has written its final snapshots the
    # publisher is stopped, and its last publish carries them.
    PUB="" HOST=""
    if [ "${OOA_SITE_PUBLISH:-1}" = "1" ]; then
      OOA_CORES="$ROOT" "$REPO/automate/ooa_site_publish.sh" loop "${OOA_SITE_EVERY:-300}" &
      PUB=$!
    fi
    # OSA's news database for the AI cores (every symbol; read only on the OSA side), every OOA_NEWS_EVERY seconds
    NEWS=""
    if [ "${OOA_STANDALONE:-0}" = "1" ]; then
      # OOA on a node of its own (no OSA): its own Alpaca news and ideas every OOA_NEWS_EVERY seconds, open interest
      # from Alpaca's option contracts every OOA_OI_EVERY (21600) seconds (automate/ooa_standalone_feeds.py)
      export OOA_STANDALONE=1 OOA_DATA="$DATA" REPO
      # its Alpaca keys: the environment, else OOA's encrypted keys database handed over on the feeds' standard input
      # (ooa keys exec --stdin: never into any process's environment; review 12/10 item 16)
      if [ -n "${APCA_API_KEY_ID:-}" ]; then
        python3 "$REPO/automate/ooa_standalone_feeds.py" loop > "$DATA/logs/ooa_standalone_feeds.log" 2>&1 < /dev/null &
      else
        "$OOA" keys exec --stdin -- python3 "$REPO/automate/ooa_standalone_feeds.py" loop --keys-stdin \
          > "$DATA/logs/ooa_standalone_feeds.log" 2>&1 < /dev/null &
      fi
      NEWS=$!
    elif [ "${OOA_NEWS:-1}" = "1" ] && [ -x "$REPO/automate/ooa_osa_news.sh" ]; then
      ( first=1
        while true; do
          if [ $first = 1 ]; then OOA_NEWS_SYMBOLS=ALL "$REPO/automate/ooa_osa_news.sh" --hours 8; first=0
          else OOA_NEWS_SYMBOLS=ALL "$REPO/automate/ooa_osa_news.sh"; fi
          sleep "${OOA_NEWS_EVERY:-120}"
        done ) > "$DATA/logs/ooa_osa_news.log" 2>&1 &
      NEWS=$!
    fi
    # After a takeover: today's option quotes the other node shipped here become this node's (nothing to do otherwise)
    OOA_DATA="$DATA" timeout 330 "$REPO/automate/ooa_db_backup.sh" adopt || echo "WARNING - today's shipped option quotes were not adopted" >&2
    "$OOA" cores host --root "$ROOT" --feed "${OOA_FEED:-opra}" "$@" &
    HOST=$!
    trap '[ -n "$HOST" ] && kill -TERM "$HOST" 2>/dev/null' TERM INT
    rc=0
    while kill -0 "$HOST" 2>/dev/null; do wait "$HOST"; rc=$?; done
    [ -n "$NEWS" ] && kill -TERM "$NEWS" 2>/dev/null
    if [ -n "$PUB" ]; then kill -TERM "$PUB" 2>/dev/null; wait "$PUB" 2>/dev/null; fi
    exit $rc ;;
  site) OOA_CORES="$ROOT" exec "$REPO/automate/ooa_site_publish.sh" "${1:-once}" "${@:2}" ;;
  demo)
    R="$DATA/cores_demo"
    [ -d "$R/stub_directional" ] || "$OOA" cores add stub_directional --root "$R" --underlyings SYN >/dev/null
    [ -d "$R/stub_premium" ] || "$OOA" cores add stub_premium --root "$R" --underlyings SYN >/dev/null
    exec "$OOA" cores host --root "$R" --data synthetic:11 --underlying SYN --spot 100 --days 5 \
         --expiries 2026-12-11,2026-12-18,2027-01-15 --strikes 85,90,95,100,105,110,115 --pace-ms "${OOA_PACE_MS:-20}" "$@" ;;
  reload)
    pid=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("pid",""))' "$ROOT/host.json" 2>/dev/null)
    [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null || { echo "no cores host running on $ROOT"; exit 1; }
    kill -HUP "$pid" && echo "rescan requested (pid $pid)" ;;
  *) sed -n 7,26p "$0"; exit 1 ;;
esac
