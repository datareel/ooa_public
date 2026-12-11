#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_manager.sh: the OOA process manager (C++, cpp/bin/ooa_manager; docs/manager.md). It keeps the model cores host
# (automate/ooa_cores.sh host: live quotes, every enabled core, the website publisher) running on market days inside
# its window, restarts it when it stops early, and stops it after the window.
#
#   automate/ooa_manager.sh ensure                       (cron, every minute: start it unless it runs)
#   automate/ooa_manager.sh start|stop|status [--json]|pause|resume|plan
#
# Config $OOA_DATA/etc/ooa_manager.json, state $OOA_DATA/var/ooa_manager/, logs $OOA_DATA/logs/ooa_manager.log and
# ooa_cores_host_YYYY-MM-DD.log. Uploads to the website need OOA_UPLOAD=1 in ~/.config/ooa/ooa.env.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
BIN="$HERE/../cpp/bin/ooa_manager"
[ -x "$BIN" ] || { echo "ERROR - $BIN is not built (cmake --build cpp/build --target ooa_manager)"; exit 1; }
# cron's PATH has no ~/.local/bin: the Claude core runs the logged-in Claude Code CLI (`claude`) from there
export PATH="$HOME/.local/bin:$HOME/bin:/usr/local/bin:/usr/bin:/bin:${PATH:-}"
[ -f "$HOME/.config/ooa/ooa.env" ] && { set -a; source "$HOME/.config/ooa/ooa.env"; set +a; }
exec "$BIN" "$@"
