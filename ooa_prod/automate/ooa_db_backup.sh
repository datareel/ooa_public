#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_db_backup.sh: the option quote database ($OOA_DATA/db/<day>/) on the backup node (docs/manager.md, "Replication").
#
#   live       ship what today's quotes.gxd gained since the last time (ooa_manager: every backup_seconds)
#   nightly    copy the closed days the backup lacks or has otherwise, fingerprints checked (ooa_manager: backup_nightly)
#   check      compare the fingerprints of every closed day on both nodes (reads all of it)
#   adopt [DAY]   on the node that takes over: today's shipped records become this node's database for the day
#              (ooa_cores.sh host, before the host starts)
#   fetch      while OOA runs on the backup: what each day it records gained since the last time comes into this node's
#              db/.open (safe while it records there; this node's own days are not touched). For cron, every minute
#   pull       after a failback, on the primary, with OOA stopped on the backup: bring home what the backup recorded
#
# The backup node: OOA_BACKUP_HOST (ooa_manager's "backup_host"; an ssh name). Nothing is sent to a node where OOA runs.
# Nor while the backup holds days it recorded itself after a takeover (db/.recorded/<day>): pull first, which clears them.
# The way there: ssh, or another command that takes ssh's arguments, in ~/.config/ooa/ooa.env of the node that sends:
#   OOA_BACKUP_SSH="/path/to/command -o BatchMode=yes"
# On the backup everything lands inside db/, which the cluster's file mirror leaves alone: db/.open/<day>/quotes.gxd (the
# day being recorded: records only, the indexes are built by adopt), db/.incoming/<day> (a closed day on its way; moved in
# whole), db/.replaced (a day that was there otherwise: kept).
# Low priority; BWLIMIT KiB/s for the closed days (default 4000).
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
OOA=${OOA_BIN:-$REPO/cpp/bin/ooa}
DATA=${OOA_DATA:-$HOME/ooa_data}
DB=$DATA/db
HOST=${OOA_BACKUP_HOST:-}
FAR=${OOA_BACKUP_DATA:-ooa_data}/db          # from the login folder there
BW=${BWLIMIT:-4000}
HEAD=104; REC=152                            # quotes.gxd: the file header, one block per record (chain_store.cpp)
MODE=${1:-}
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=10 -o ServerAliveInterval=15 -o ServerAliveCountMax=2)
if [ -n "${OOA_BACKUP_SSH:-}" ]; then
    read -r -a own <<< "$OOA_BACKUP_SSH"
    if command -v "${own[0]}" > /dev/null; then SSH=("${own[@]}"); else echo "$(date '+%F %T') WARNING ${own[0]} is not there: plain ssh"; fi
fi
today() { TZ=America/New_York date +%F; }
say() { echo "$(date '+%F %T') $*"; }
far() { "${SSH[@]}" "$HOST" "$@" < /dev/null; }
size() { stat -c %s "$1" 2> /dev/null || echo 0; }
sums() { (cd "$1" 2> /dev/null && find . -type f -printf '%P\n' | LC_ALL=C sort | xargs -r -d '\n' sha256sum); }
fsums() { far "cd '$1' 2> /dev/null && find . -type f -printf '%P\\n' | LC_ALL=C sort | xargs -r -d '\\n' nice -n 19 sha256sum"; }
sizes() { (cd "$1" 2> /dev/null && find . -type f -printf '%P %s %Ts\n' | LC_ALL=C sort); }
RUNS='^[^ ]*/cpp/bin/(ooa_manager run|ooa cores host)'
need_host() {
    [ -n "$HOST" ] || { say "no backup node is set"; exit 3; }
    local r; r=$(far "pgrep -u \$(id -un) -f '$RUNS' | head -1; ls '$FAR/.recorded' 2> /dev/null | sed 's/^/day /'; echo there") || true
    case "$r" in
        there) ;;
        day*there) [ "$MODE" = pull ] || [ "$MODE" = check ] || { say "$HOST recorded days itself ($(echo "$r" | sed -n 's/^day //p' | tr '\n' ' ')): pull first"; exit 4; } ;;
        *there) say "OOA runs on $HOST: nothing sent or fetched"; exit 3 ;;
        *) say "FAIL $HOST does not answer"; exit 1 ;;
    esac
}
case "$MODE" in live|nightly|check|adopt|fetch|pull) ;; *) sed -n '7,30p' "$0"; exit 64 ;; esac
mkdir -p "$DB" "$DATA/var" || exit 1
host_here() { pgrep -u "$(id -un)" -f '^[^ ]*/cpp/bin/ooa cores host' > /dev/null; }
lock() { exec 9> "$DATA/var/db_backup_$1.lock"; flock -w "$2" 9 || { say "$1: one is running already"; exit 0; }; }

# db/.open/DAY/quotes.gxd + this node's own db/DAY (if any) -> db/DAY with its indexes
adopt() {
    local day=$1 q=$DB/.open/$1/quotes.gxd new=$DB/.new_$1 from n
    [ -s "$q" ] || return 0
    rm -rf "$new"
    from=$q; [ -s "$DB/$day/quotes.gxd" ] && from=$DB/$day/quotes.gxd,$q
    if ! n=$(timeout 300 "$OOA" db rebuild --from "$from" --db "$new" 2>&1); then say "FAIL $day not adopted: $n"; rm -rf "$new"; return 1; fi
    if [ -e "$DB/$day" ]; then mkdir -p "$DB/.replaced"; mv "$DB/$day" "$DB/.replaced/$day.$(date +%Y%m%d_%H%M%S)" || return 1; fi
    mv "$new" "$DB/$day" || return 1
    mv "$q" "$q.adopted"                      # the next shipment starts a new file
    say "ADOPTED $day: $n"
}

case "$MODE" in
live)
    lock live 0; need_host
    day=$(today); q=$DB/$day/quotes.gxd; o=$FAR/.open/$day/quotes.gxd
    [ -s "$q" ] || exit 0
    s=$(size "$q"); s=$((HEAD + (s - HEAD) / REC * REC))
    [ $(($(date +%s) - $(stat -c %Y "$q"))) -lt 5 ] && s=$((s - REC))    # being written: the last record may be half there
    [ "$s" -gt "$HEAD" ] || exit 0
    # what is there: its size cut to whole records, and its last record, which must be ours at the same place
    r=$(far "mkdir -p '${o%/*}'; f='$o'; s=\$(stat -c %s \"\$f\" 2> /dev/null || echo 0); if [ \$s -gt $HEAD ]; then s=\$(($HEAD + (s - $HEAD) / $REC * $REC)); truncate -s \$s \"\$f\"; else s=0; rm -f \"\$f\"; fi; echo \$s \$(tail -c $REC \"\$f\" 2> /dev/null | sha256sum | cut -c1-64)") || { say "FAIL $HOST does not answer"; exit 1; }
    at=${r%% *}; print=${r#* }
    case "$at" in ''|*[!0-9]*) say "FAIL unexpected answer from $HOST"; exit 1 ;; esac
    if [ "$at" -gt 0 ] && { [ "$at" -gt "$s" ] || [ "$at" -le "$HEAD" ] || [ "$(tail -c +$((at - REC + 1)) "$q" | head -c $REC | sha256sum | cut -c1-64)" != "$print" ]; }; then
        if [ "$at" -eq $((s + REC)) ]; then exit 0; fi                 # only our held-back record: nothing new
        far "mv '$o' '$o.other_'\$(date +%H%M%S)" || exit 1
        say "$day: the backup's records are not these: kept aside, sent again from the start"; at=0
    fi
    [ "$at" -eq "$s" ] && exit 0
    tail -c +$((at + 1)) "$q" | head -c $((s - at)) | "${SSH[@]}" "$HOST" "cat >> '$o'" || { say "FAIL $day: the shipment broke off"; exit 1; }
    ;;
nightly|check)
    lock nightly 0; renice -n 19 $$ > /dev/null; ionice -c 3 -p $$ 2> /dev/null; need_host
    need=$(du -sk "$DB" | cut -f1); free=$(far "df -Pk ~ | tail -1" | awk '{print $4}')
    [ "${free:-0}" -gt $((need * 2)) ] || { say "FAIL $HOST has only $((${free:-0} / 1048576)) GB free"; exit 1; }
    rc=0
    for d in "$DB"/20[0-9][0-9]-[0-9][0-9]-[0-9][0-9]; do
        [ -d "$d" ] || continue
        day=${d##*/}
        [ "$day" = "$(today)" ] && [ -n "$(find "$d" -type f -mmin -20 | head -1)" ] && continue      # still recorded
        if [ "$MODE" = check ]; then
            if [ "$(sums "$d")" = "$(fsums "$FAR/$day")" ]; then echo "SAME $day"; else echo "FAIL $day differs or is missing"; rc=1; fi
            continue
        fi
        mine=$(sizes "$d")
        [ "$mine" = "$(far "cd '$FAR/$day' 2> /dev/null && find . -type f -printf '%P %s %Ts\\n' | LC_ALL=C sort")" ] && continue
        far "mkdir -p '$FAR/.incoming'" || { rc=1; break; }
        rsync -a --delete --partial --bwlimit="$BW" -e "${SSH[*]}" "$d/" "$HOST:$FAR/.incoming/$day/" || { say "FAIL $day did not arrive"; rc=1; continue; }
        a=$(sums "$d")
        [ "$(sizes "$d")" = "$mine" ] || { say "SKIP $day: changed during the copy, next time"; continue; }
        if [ -z "$a" ] || [ "$a" != "$(fsums "$FAR/.incoming/$day")" ]; then say "FAIL $day: the fingerprints differ"; rc=1; continue; fi
        # moved in whole; the records shipped during the day are in it, so their file is not needed any more
        far "set -e; cd '$FAR'; if [ -e $day ]; then mkdir -p .replaced; mv $day .replaced/$day.\$(date +%Y%m%d_%H%M%S); fi; mv .incoming/$day $day; rm -rf .open/$day" \
            && say "COPIED $day, fingerprints equal" || { say "FAIL $day not moved in"; rc=1; }
    done
    exit $rc ;;
adopt)
    lock adopt 60
    host_here && { say "the cores host runs: nothing adopted"; exit 1; }
    # the host starts here now, so this node records the day, shipped records or not: the other node pulls before it sends
    mkdir -p "$DB/.recorded"; : > "$DB/.recorded/${2:-$(today)}"
    # and the days fetched or shipped before today that this node does not have whole yet
    rc=0
    for q in "$DB"/.open/20[0-9][0-9]-[0-9][0-9]-[0-9][0-9]/quotes.gxd; do
        d=${q%/*}; d=${d##*/}
        [ -z "${2:-}" ] && [ -s "$q" ] && [ "$d" != "$(today)" ] && { adopt "$d" || rc=1; }
    done
    adopt "${2:-$(today)}" && exit $rc ;;
fetch)
    lock adopt 5
    [ -n "$HOST" ] || { say "no backup node is set"; exit 3; }
    host_here && { say "the cores host runs here: nothing to fetch"; exit 3; }
    # each day recorded there: its size, and whether a sample was written in the last 5 seconds
    days=$(far "cd '$FAR' 2> /dev/null && for d in \$(ls .recorded 2> /dev/null); do [ -s \$d/quotes.gxd ] && echo \$d \$(stat -c '%s %Y' \$d/quotes.gxd) \$(date +%s); done; echo there") || true
    case "$days" in *there) ;; *) say "FAIL $HOST does not answer"; exit 1 ;; esac
    rc=0
    while read -r day s m now; do
        case "$day" in 20[0-9][0-9]-[0-9][0-9]-[0-9][0-9]) ;; *) continue ;; esac
        s=$((HEAD + (s - HEAD) / REC * REC)); [ $((now - m)) -lt 5 ] && s=$((s - REC))
        f=$DB/.open/$day/quotes.gxd; mkdir -p "$DB/.open/$day"
        at=$(size "$f")
        if [ "$at" -gt "$HEAD" ]; then n=$((HEAD + (at - HEAD) / REC * REC)); [ "$n" = "$at" ] || truncate -s "$n" "$f"; at=$n; else at=0; rm -f "$f"; fi
        [ "$at" -ge "$s" ] && [ "$at" -le $((s + REC)) ] && continue
        # in one answer: the record there at our last one's place, then what is new
        from=$((at > 0 ? at - REC : 0))
        far "tail -c +$((from + 1)) '$FAR/$day/quotes.gxd' | head -c $((s - from))" > "$f.part"
        if [ "$(size "$f.part")" -ne $((s - from)) ] || [ "$at" -gt "$s" ]; then
            [ "$at" -gt "$s" ] && mv "$f" "$f.other_$(date +%H%M%S)"
            say "FAIL $day: the fetch broke off"; rm -f "$f.part"; rc=1; continue
        fi
        if [ "$at" -gt 0 ] && ! cmp -s <(tail -c $REC "$f") <(head -c $REC "$f.part"); then
            mv "$f" "$f.other_$(date +%H%M%S)"; rm -f "$f.part"
            say "$day: these are not the records fetched before: kept aside, fetched again from the start next time"; rc=1; continue
        fi
        if [ "$at" -gt 0 ]; then tail -c +$((REC + 1)) "$f.part" >> "$f"; rm -f "$f.part"; else mv "$f.part" "$f"; fi
    done <<< "$days"
    exit $rc ;;
pull)
    lock adopt 60; need_host
    host_here && { say "the cores host runs here: stop it first (ooa_manager.sh pause)"; exit 1; }
    rc=0
    for day in $(far "cd '$FAR' 2> /dev/null && ls -d 20[0-9][0-9]-[0-9][0-9]-[0-9][0-9] 2> /dev/null"); do
        a=$(far "sha256sum '$FAR/$day/quotes.gxd' 2> /dev/null | cut -c1-64"); [ -n "$a" ] || continue
        [ "$a" = "$(sha256sum "$DB/$day/quotes.gxd" 2> /dev/null | cut -c1-64)" ] && continue
        mkdir -p "$DB/.open/$day"
        rsync -a -e "${SSH[*]}" "$HOST:$FAR/$day/quotes.gxd" "$DB/.open/$day/quotes.gxd" || { say "FAIL $day not fetched"; rc=1; continue; }
        [ "$(sha256sum "$DB/.open/$day/quotes.gxd" | cut -c1-64)" = "$a" ] || { say "FAIL $day: changed on the way"; rc=1; continue; }
        adopt "$day" || rc=1
    done
    # everything is home: the backup may be sent to again (its own days stay there; nightly keeps them in db/.replaced)
    [ $rc = 0 ] && { far "rm -rf '$FAR/.recorded'" || rc=1; }
    exit $rc ;;
esac
