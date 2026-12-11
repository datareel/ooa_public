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
# OSA: OSA_REPO (default ~/git/osa_prod) and its own data root (its set_vars.sh); OOA's OSA_* variables are not passed.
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
trap 'rm -f "${NEXT}" "${TMP}"' EXIT
[ -f "${OUT}/cursor.json" ] && cp -p "${OUT}/cursor.json" "${NEXT}"
if ! env -u OSA_DATA -u OSAdata -u OSA_CORE_MAIN_DATA -u OSAvar -u OSAdb OSA_REPO="${OSA_REPO}" \
        "${FEED}" feed --cursor "${NEXT}" ${SYMS:+$( [ "${SYMS}" = ALL ] || echo --symbols "${SYMS}" )} "${ARGS[@]}" > "${TMP}"; then
    echo "ERROR - the OSA news feed failed (nothing appended)"
    exit 1
fi
N=$(wc -l < "${TMP}")
# the items first, then the cursor: a run killed in between reads the same lines again (the id says it is the same item)
[ "${N}" -gt 0 ] && cat "${TMP}" >> "${OUT}/items/$(date -u +%F).jsonl"
[ -f "${NEXT}" ] && mv -f "${NEXT}" "${OUT}/cursor.json"
date +%s > "${OUT}/last"
echo "osa news: ${N} new or changed items for ${SYMS//,/ }"
