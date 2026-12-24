#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# run_ooa_python_tests.sh - the Python development version's unit tests (python/tests, unittest; no pytest needed).
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# No test ever reads the person's own keys database (test_keys makes its own scratch ones)
export OOA_KEYS_DB=/nonexistent/ooa_test_keys.ehd
# Nor the person's own OSA and OOA data: a cores host writes OSA's watch list (12/24/2026: a test had replaced a live one)
export OSA_DATA=/nonexistent/ooa_test_osa_data OOA_DATA=/nonexistent/ooa_test_ooa_data
cd "${HERE}/python" && exec python3 -m unittest discover -s tests "$@"
