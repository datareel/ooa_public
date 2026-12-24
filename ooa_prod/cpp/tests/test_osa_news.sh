#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# automate/ooa_osa_news.sh when OSA moves between two computers: made-up news in a scratch folder.
#   test_osa_news.sh REPO [OSA_REPO]     OSA_REPO: OSA's real reader (read only); else a stand-in that gives everything every time
set -u
REPO=$1; T=$(mktemp -d "${TMPDIR:-/tmp}/ooa_osa_news.XXXXXX"); trap 'rm -rf "$T"' EXIT; nf=0
ok() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; nf=$((nf + 1)); fi; }
if [ -n "${2:-}" ]; then export OSA_REPO=$2; else
    export OSA_REPO=$T/osa; mkdir -p "$OSA_REPO/automate"
    printf '#!/bin/sh\ncat "$OSA_V2_DATA"/news/items/*.jsonl\n' > "$OSA_REPO/automate/osa_news.sh"; chmod +x "$OSA_REPO/automate/osa_news.sh"
fi
unset OSA_DATA OSA_V2_DATA; export HOME=$T/home OOA_DATA=$T/ooa OOA_NEWS_SYMBOLS=ALL
F=$HOME/feeds; O=$T/own; mkdir -p "$F" "$O/news/items"; ln -s "$O" "$F/osa_news"; export OOA_OSA_NEWS_DATA=$F/osa_news
D=$(TZ=America/New_York date +%F); I=$O/news/items/$D.jsonl; OUT=$OOA_DATA/news/osa/items/$(date -u +%F).jsonl
item() { printf '{"id":"%s","symbols":["XYZ"],"time":"%s","title":"%s"}\n' "$1" "$(date -u -d "$2" +%FT%H:%M:%SZ)" "$3"; }
run() { "$REPO/automate/ooa_osa_news.sh" "$@" > "$T/out" 2>&1; }
n() { grep -c "\"$1\"" "$OUT"; }
{ item a '-3 hours' one; item b '-2 hours' two; } > "$I"; run --hours 8
ok "the first run brings both items, from the feeds folder" '[ "$(wc -l < "$OUT")" = 2 ]'
item c '-1 hour' three >> "$I"; run
ok "then only what is new" '[ "$(wc -l < "$OUT")" = 3 ] && [ "$(n c)" = 1 ]'
# OSA moves: the link now leads to the received copy, other files with the same lines, and older days this reader never saw
cp -r "$O" "$T/copy"; item old '-5 days' long-ago > "$T/copy/news/items/$(TZ=America/New_York date -d '-1 day' +%F).jsonl"
item d '-1 minute' four >> "$T/copy/news/items/$D.jsonl"; ln -sfn "$T/copy" "$F/osa_news"; run
ok "after the switch only the new item comes" '[ "$(wc -l < "$OUT")" = 4 ] && [ "$(n d)" = 1 ] && [ "$(n old)" = 0 ]'
ln -sfn "$O" "$F/osa_news"; run
ok "and none on the way back" '[ "$(wc -l < "$OUT")" = 4 ]'
item b '-2 hours' two-corrected >> "$I"; run
ok "a corrected item still comes" '[ "$(n b)" = 2 ] && tail -1 "$OUT" | grep -q two-corrected'
mkdir -p "$T/other/news/items"; item e '-1 minute' five > "$T/other/news/items/$D.jsonl"; OOA_OSA_NEWS_DATA=$T/other run
ok "another folder by setting" '[ "$(n e)" = 1 ]'
OOA_OSA_NEWS_DATA=$T/none run; ok "a folder without news is said" 'grep -q "WARNING - no news items" "$T/out"'
echo "$nf failed"; [ $nf = 0 ]
