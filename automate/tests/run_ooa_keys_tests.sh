#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# run_ooa_keys_tests.sh [--prod DIR] - the key store's parity: ooa_prod's own `ooa keys` end to end test
# (cpp/tests/test_keys_cli.sh, its made-up cloud CLIs in cpp/tests/fakes) run against the Python twin
# (python3 -m ooa.keys): the same commands, options, messages and exit codes. A scratch EPDB database, made-up values;
# skipped when epdb_auth_tool is not installed. DIR: an ooa_prod tree (default: the ooa_prod/ copy).
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
PROD="${HERE}/ooa_prod"
[ "${1:-}" = "--prod" ] && PROD=$2
T=$(mktemp -d "${TMPDIR:-/tmp}/ooa_keys_py.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
cat > "$T/ooa" <<WRAP
#!/bin/bash
[ "\$1" = keys ] || { echo "ooa (Python twin): only keys" >&2; exit 64; }
shift
PYTHONPATH="${HERE}/python" exec python3 -m ooa.keys "\$@"
WRAP
chmod 700 "$T/ooa"
OOA_KEYS_TEST_LIVE=0 bash "${PROD}/cpp/tests/test_keys_cli.sh" "$T/ooa" "${PROD}/cpp/tests/fakes"
