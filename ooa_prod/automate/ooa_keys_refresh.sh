#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_keys_refresh.sh NAME: read one key again from the encrypted secrets store (drsecrets.sh), for the running cores
# host (`ooa cores reload-keys`; ooa_cores.sh sets OOA_KEYS_REFRESH to this script). The value goes only into the
# host's pipe: a terminal or a file is refused. No live or broker key is ever read here.
set -u
NAME="${1:?NAME}"
[[ "$NAME" =~ ^[A-Z][A-Z0-9_]*$ ]] || { echo "ERROR - bad key name" >&2; exit 2; }
case "$NAME" in *LIVE*|*TRADE*|*TRADING*|*BROKER*|*SCHWAB*|*WEBULL*) echo "ERROR - $NAME: never read here" >&2; exit 2 ;; esac
[ -p /dev/stdout ] || { echo "ERROR - the key only goes into a pipe of the cores host" >&2; exit 2; }
[ -f "$HOME/.config/ooa/ooa.env" ] && source "$HOME/.config/ooa/ooa.env" >/dev/null 2>&1
unset "$NAME"   # the host's own old value
SECRETS="${DRSECRETS:-$HOME/git/osa_prod/automate/drsecrets.sh}"
for g in news ${OOA_DRSECRETS_AI_GROUPS:-}; do
  # shellcheck disable=SC1090
  source "$SECRETS" "$g" >/dev/null 2>&1
  [ -n "${!NAME:-}" ] && break
done
[ -n "${!NAME:-}" ] || { echo "ERROR - $NAME is not in the secrets store" >&2; exit 3; }
printf '%s' "${!NAME}"
