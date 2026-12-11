#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_launcher.sh [--list | --check]: the OOA app launcher window (cpp/bin/ooa_launcher), as osa_prod's
# automate/osa_launcher.sh starts osa_launcher.
REPO=$(cd "$(dirname "$0")/.." && pwd)
export OOA_REPO="${OOA_REPO:-$REPO}"
exec "$REPO/cpp/bin/ooa_launcher" "$@"
