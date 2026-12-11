#!/bin/sh
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# test_gui_start.sh BIN_DIR REPO: the OOA windows start without a display (--help) and the launcher's example
# config lists and checks (as osa_prod's cpp/osamon/test_gui_start.sh). Skipped when the windows were not built
# (no static wxWidgets). The windows' pictures are checked by hand with a headless mutter (ooa_public docs/developer.md).
BIN=$1
REPO=$2
[ -x "$BIN/ooa_launcher" ] || { echo "skipped: the C++ windows are not built"; exit 0; }
T=$(mktemp -d "${TMPDIR:-/tmp}/ooa_test_gui.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL $*"; exit 1; }
for p in ooa_manual_trader ooa_portfolio ooa_vol_surface ooa_ai_traders; do
  env -u DISPLAY -u WAYLAND_DISPLAY "$BIN/$p" --help | grep -q -- "--snapshot" || fail "$p --help"
  env -u DISPLAY -u WAYLAND_DISPLAY "$BIN/$p" --bogus >/dev/null 2>&1 && fail "$p accepted a bad option"
  echo "ok   $p --help"
done
env -u DISPLAY -u WAYLAND_DISPLAY "$BIN/ooa_launcher" --version | grep -q "OOA app launcher" || fail "launcher --version"
OOA_REPO="$REPO" OOA_LAUNCHER_CONFIG="$T/l.cfg" "$BIN/ooa_launcher" --list > "$T/list.txt" || fail "launcher --list"
grep -q "^OOA Manual Trader" "$T/list.txt" || fail "launcher lists the Manual Trader"
[ "$(grep -c ready "$T/list.txt")" -ge 8 ] || fail "every app ready"
OOA_REPO="$REPO" OOA_LAUNCHER_CONFIG="$T/l.cfg" "$BIN/ooa_launcher" --check | grep -q "apps can start" || fail "launcher --check"
echo "ok   ooa_launcher --list / --check"
echo "test_gui_start: all passed"
