#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_osa_news.sh: OSA's news database as OOA's first news input (12/02/2026, personal: "need OCA and OOA to be able to
# read the OSA news database for their initial input for news"). Read only on the OSA side: it runs osa_prod's
# `automate/osa_news.sh feed` (the store's day files, no lock, nothing written there) with OOA's own cursor, and
# appends the new or changed items to OOA's data root.
#
#   automate/ooa_osa_news.sh [--symbols A,B] [--hours H]     (by hand, or next to ooa_engine.sh live)
#
# Symbols: --symbols (the engine's underlyings), else OOA_NEWS_SYMBOLS, else SPY, QQQ, IWM, DIA (the index options and
# the macro e-mail letters, which name SPY). ALL: every symbol (the AI cores choose their own underlyings, 12/03/2026;
# automate/ooa_cores.sh host runs it that way every OOA_NEWS_EVERY seconds).
# Writes: $OOA_DATA/news/osa/items/YYYY-MM-DD.jsonl (default ~/ooa_data; the UTC day of the run; one OSA news item per
# line, the OSA store's bytes: id, symbols, time, title, summary, url, publisher(s), api(s), kind, tags, ratings ...),
# cursor.json (how far each OSA day file was read), last (Unix time of the last good run).
# OSA: OSA_REPO (default ~/git/osa_prod) and its own data root (its set_vars.sh); OOA's OSA_* variables are not passed,
# but OSA_DATA when it is a folder with a news store (a copy, when OSA runs on another computer), and OOA_OSA_NEWS_DATA
# (a folder with OSA's news/items; default none) as OOA_OSA_NEWS_VAR (OSA_V2_DATA).
# Exit: 0 ok, 1 the OSA reader failed (nothing appended, the cursor unchanged), 64 bad arguments.
#
# NOTICE: Rules based automation from public market data. It is not financial advice.

set -u
OSA_REPO=${OSA_REPO:-${HOME}/git/osa_prod}
FEED="${OSA_REPO}/automate/osa_news.sh"
OUT="${OOA_DATA:-${HOME}/ooa_data}/news/osa"
SYMS=${OOA_NEWS_SYMBOLS:-SPY,QQQ,IWM,DIA}
ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --symbols) SYMS=${2:?--symbols needs a list}; shift 2 ;;
        --hours) ARGS+=(--hours "${2:?--hours needs a number}"); shift 2 ;;
        *) sed -n '7,23p' "$0"; exit 64 ;;
    esac
done
[ -x "${FEED}" ] || { echo "ERROR - ${FEED} not found (OSA_REPO=${OSA_REPO})"; exit 1; }
mkdir -p "${OUT}/items"
NEXT="${OUT}/.cursor.next.$$"
TMP="${OUT}/.items.$$"
trap 'rm -f "${NEXT}" "${TMP}" "${TMP}.new"' EXIT
[ -f "${OUT}/cursor.json" ] && cp -p "${OUT}/cursor.json" "${NEXT}"
ROOT=()
if [ -n "${OSA_DATA:-}" ]; then
    if [ -d "${OSA_DATA}/db/news/store" ]; then ROOT=("OSA_DATA=${OSA_DATA}" "OSAdata=${OSA_DATA}" "OSA_V2_OSA_DATA=${OSA_DATA}")
    else echo "WARNING - no news store in OSA_DATA (${OSA_DATA}): OSA's own data root is read"; fi
fi
# OSA's news folder, wherever OSA runs: OOA_OSA_NEWS_DATA can be a link to its own folder here, or to a copy received
# from the other computer. Given to this one call only, under the name OSA's reader knows (OOA_OSA_NEWS_VAR)
NEWS_VAR=${OOA_OSA_NEWS_VAR:-OSA_V2_DATA}
NEWS_DATA=${OOA_OSA_NEWS_DATA:-}
if [ -n "${NEWS_DATA}" ] && [ -d "${NEWS_DATA}/news/items" ]; then ROOT+=("${NEWS_VAR}=${NEWS_DATA}")
elif [ -n "${OOA_OSA_NEWS_DATA:-}" ]; then echo "WARNING - no news items in OOA_OSA_NEWS_DATA (${NEWS_DATA}): OSA's own folder is read"; fi
if ! env -u OSA_DATA -u OSAdata -u OSA_CORE_MAIN_DATA -u OSAvar -u OSAdb OSA_REPO="${OSA_REPO}" "${ROOT[@]}" \
        "${FEED}" feed --cursor "${NEXT}" ${SYMS:+$( [ "${SYMS}" = ALL ] || echo --symbols "${SYMS}" )} "${ARGS[@]}" > "${TMP}"; then
    echo "ERROR - the OSA news feed failed (nothing appended)"
    exit 1
fi
N=$(wc -l < "${TMP}")
# After a switch between OSA's own folder and the received copy the reader gives the last days again (its cursor knows a
# file by its inode): a line that is here already is dropped, and so is an item more than 2 days (or --hours) old. A
# changed item (the same id, another line) stays: the last line of an id counts.
if [ "${N}" -gt 0 ]; then
    AGE=48; for i in "${!ARGS[@]}"; do [[ "${ARGS[$i]}" =~ ^[0-9]+$ ]] && [ "${ARGS[$i]}" -gt "${AGE}" ] && AGE=${ARGS[$i]}; done
    HAVE=(); for ((b = AGE / 24 + 1; b >= 0; b--)); do f="${OUT}/items/$(date -u -d "-${b} day" +%F).jsonl"; [ -s "${f}" ] && HAVE+=("${f}"); done
    if ! awk -v min="$(date -u -d "-${AGE} hours" +%FT%H:%M:%S)" -v new="${TMP}" '
            FILENAME != new { seen[$0] = 1; next }
            $0 in seen { next }
            { seen[$0] = 1; if(match($0, /"time": ?"[^"]*"/)) { t = substr($0, RSTART, RLENGTH); sub(/^"time": ?"/, "", t); if(t < min) next } print }' \
            "${HAVE[@]}" "${TMP}" > "${TMP}.new"; then
        rm -f "${TMP}.new"; echo "ERROR - the new items were not compared (nothing appended)"; exit 1
    fi
    mv -f "${TMP}.new" "${TMP}"; N=$(wc -l < "${TMP}")
fi
# the items first, then the cursor: a run killed in between reads the same lines again (the id says it is the same item)
[ "${N}" -gt 0 ] && cat "${TMP}" >> "${OUT}/items/$(date -u +%F).jsonl"
[ -f "${NEXT}" ] && mv -f "${NEXT}" "${OUT}/cursor.json"
date +%s > "${OUT}/last"
echo "osa news: ${N} new or changed items for ${SYMS//,/ }"
