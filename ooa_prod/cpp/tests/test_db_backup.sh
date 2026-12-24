#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# automate/ooa_db_backup.sh over a pretend ssh: a primary and a backup folder on this computer, made-up quotes.
#   test_db_backup.sh PATH/ooa REPO
set -u
OOA=$1; REPO=$2; T=$(mktemp -d "${TMPDIR:-/tmp}/ooa_db_backup.XXXXXX"); trap 'rm -rf "$T"' EXIT
P=$T/primary; B=$T/backup; mkdir -p "$P/db" "$B/ooa_data/db" "$T/bin"; nf=0
printf '#!/bin/sh\n[ -e "%s/there_runs" ] && [ -n "$FAKE_FAR" ] && echo 1\n[ -e "%s/here_runs" ] && [ -z "$FAKE_FAR" ] && exit 0\nexit 1\n' "$T" "$T" > "$T/bin/pgrep"
printf '#!/bin/sh\n[ -e "%s/down" ] && exit 255\nshift\ncd "%s"; FAKE_FAR=1 exec sh -c "$*"\n' "$T" "$B" > "$T/bin/fakessh"
printf '#!/bin/sh\necho "Filesystem 1024-blocks Used Available Capacity Mounted"; echo "x 1 1 999999999 1%% /"\n' > "$T/bin/df"
[ -n "${TEST_FAR_SSH:-}" ] && cp "$TEST_FAR_SSH" "$T/bin/fakessh"      # another way there (a real tunnel)
chmod +x "$T"/bin/*; export PATH=$T/bin:$PATH OOA_BIN=$OOA OOA_BACKUP_HOST=there OOA_BACKUP_SSH=$T/bin/fakessh
S=$REPO/automate/ooa_db_backup.sh; D=$(TZ=America/New_York date +%F); FD=$B/ooa_data/db
ok() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; nf=$((nf + 1)); fi; }
sha() { sha256sum "$1" 2> /dev/null | cut -c1-64; }
rows() { { echo "time,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest"; for i in $(seq "$1" "$2"); do printf '%sT%02d:%02d:00,U,%s,,,%d.5,,,,\n' "$D" $((10 + i / 60)) $((i % 60)) "${3:-XYZ}" "$i"; done; } > "$T/r.csv"
    "$OOA" import --csv "$T/r.csv" --db "$4" > /dev/null; }
old() { find "$1" -type f -exec touch -d '1 minute ago' {} +; }
n() { "$OOA" db count --db "$1" 2>&1; }
prim() { OOA_DATA=$P "$S" "$@"; }

rows 1 20 XYZ "$P/db/$D"; old "$P/db/$D"; prim live
ok "the first shipment carries every record" '[ "$(sha "$P/db/$D/quotes.gxd" | cut -c1-9)" != "" ] && [ $(stat -c %s "$FD/.open/$D/quotes.gxd") = $((104 + 20 * 152)) ]'
rows 21 30 XYZ "$P/db/$D"; prim live
ok "a record that may still be written is held back" '[ $(stat -c %s "$FD/.open/$D/quotes.gxd") = $((104 + 29 * 152)) ]'
old "$P/db/$D"; prim live
ok "and comes with the next one" '[ $(stat -c %s "$FD/.open/$D/quotes.gxd") = $((104 + 30 * 152)) ]'
head -c 70 /dev/zero >> "$FD/.open/$D/quotes.gxd"; rows 31 40 XYZ "$P/db/$D"; old "$P/db/$D"; prim live
ok "a broken-off shipment is mended" '[ "$(tail -c +105 "$FD/.open/$D/quotes.gxd" | sha256sum)" = "$(tail -c +105 "$P/db/$D/quotes.gxd" | sha256sum)" ]'
touch "$T/there_runs"; ok "nothing is sent while OOA runs there" '! prim live > /dev/null'; rm "$T/there_runs"
touch "$T/down"; ok "no answer is a failure, not a hang" '! prim live > /dev/null'; rm "$T/down"

# takeover: the shipped records become the backup's day, byte for byte the primary's
OOA_DATA=$B/ooa_data "$S" adopt > /dev/null
ok "adopt builds the same database" '[ "$(n "$FD/$D")" = "40 records, 40 in the index" ] && for f in quotes.gxd by_contract.btx by_time.btx; do cmp -s "$FD/$D/$f" "$P/db/$D/$f" || exit 1; done' 
ok "adopt twice changes nothing" 'a=$(sha "$FD/$D/quotes.gxd"); OOA_DATA=$B/ooa_data "$S" adopt; [ "$a" = "$(sha "$FD/$D/quotes.gxd")" ]'
ok "nothing is sent over days the backup recorded itself" '! prim live > /dev/null && ! prim nightly > "$T/out" && grep -q "pull first" "$T/out"'
# OOA runs and records there: fetch brings it here every minute, and touches nothing of this node's own
own=$(sha "$P/db/$D/quotes.gxd"); touch "$T/there_runs"; rows 44 46 XYZ "$FD/$D"; old "$FD/$D"; prim fetch > /dev/null
ok "fetch brings home what is recorded there while it runs" '[ $(stat -c %s "$P/db/.open/$D/quotes.gxd") = $((104 + 43 * 152)) ] && [ "$own" = "$(sha "$P/db/$D/quotes.gxd")" ]'
rows 47 49 XYZ "$FD/$D"; prim fetch
ok "fetch holds back a record that may still be written" '[ $(stat -c %s "$P/db/.open/$D/quotes.gxd") = $((104 + 45 * 152)) ]'
old "$FD/$D"; head -c 70 /dev/zero >> "$P/db/.open/$D/quotes.gxd"; prim fetch
ok "fetch mends a broken-off one, the records are the same" '[ "$(tail -c +105 "$FD/$D/quotes.gxd" | sha256sum)" = "$(tail -c +105 "$P/db/.open/$D/quotes.gxd" | sha256sum)" ]'
ok "a second fetch does nothing" 'a=$(stat -c %Y%s "$P/db/.open/$D/quotes.gxd"); prim fetch && [ "$a" = "$(stat -c %Y%s "$P/db/.open/$D/quotes.gxd")" ]'
touch "$T/here_runs"; ok "no fetch while OOA runs here" '! prim fetch > /dev/null'; rm "$T/here_runs"
touch "$T/down"; ok "fetch: no answer is a failure" '! prim fetch > /dev/null'; rm "$T/down"
printf zz | dd of="$P/db/.open/$D/quotes.gxd" bs=1 seek=$((104 + 45 * 152 + 40)) conv=notrunc 2> /dev/null; rows 60 61 XYZ "$FD/$D"; old "$FD/$D"
ok "fetch: other records than before are never mixed" '! prim fetch > /dev/null && ls "$P/db/.open/$D/" | grep -q other_ && prim fetch && [ "$(tail -c +105 "$FD/$D/quotes.gxd" | sha256sum)" = "$(tail -c +105 "$P/db/.open/$D/quotes.gxd" | sha256sum)" ]'
# (48 records there: 40 shipped + 3 + 3 + 2)
# the other computer is lost for good: this one goes on from what it fetched
cp -a "$P" "$T/lost"; OOA_DATA=$T/lost "$S" adopt > /dev/null
ok "a sudden takeover back uses the fetched records" '[ "$(n "$T/lost/db/$D")" = "48 records, 48 in the index" ]'
rm "$T/there_runs"
# both recorded after the loss: the primary 3 records nobody shipped, the backup 5 of its own
rows 41 43 LOST "$P/db/$D"; rows 50 54 XYZ "$FD/$D"
prim pull > /dev/null
ok "pull brings the backup's records home and keeps the primary's own" '[ "$(n "$P/db/$D")" = "56 records, 56 in the index" ]'
ok "the primary's day from before is kept" '[ -d "$P/db/.replaced" ]'
ok "after the pull it may send again" '[ ! -e "$FD/.recorded" ] && prim live > /dev/null'
ok "pull again brings nothing twice" 'prim pull > /dev/null; [ "$(n "$P/db/$D")" = "56 records, 56 in the index" ]'

# the closed days
rows 1 5 XYZ "$P/db/2026-12-01"; rows 1 9 XYZ "$P/db/2026-12-02"; find "$P/db" -type f -exec touch -d '1 hour ago' {} +
prim nightly > "$T/out"; ok "nightly copies the closed days and a quiet today" '[ $(grep -c COPIED "$T/out") = 3 ] && prim check > /dev/null'
ok "the day's shipped file is cleaned up" '[ ! -e "$FD/.open/$D" ]'
ok "a second run copies nothing" '[ -z "$(prim nightly)" ]'
echo x >> "$FD/2026-12-01/quotes.gxd"; ok "check finds a day that differs" '! prim check > /dev/null'
prim nightly > /dev/null; ok "and nightly puts it right" 'prim check > /dev/null'
printf 'zz' | dd of="$P/db/2026-12-02/quotes.gxd" bs=1 seek=256 conv=notrunc 2> /dev/null
ok "a damaged file is never built into a database" '! "$OOA" db rebuild --from "$P/db/2026-12-02/quotes.gxd" --db "$T/new" > /dev/null 2>&1'
ok "a missing link tool falls back to ssh" 'OOA_BACKUP_SSH=/nowhere/x OOA_BACKUP_HOST=nohost.invalid "$S" check 2>&1 | grep -q "plain ssh"'
echo "$nf failed"; [ $nf = 0 ]
