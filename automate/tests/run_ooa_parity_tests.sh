#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# run_ooa_parity_tests.sh - the parity gates: the Python development version (python/ooa) against ooa_prod's C++ on
# the same inputs (docs/DEVELOPMENT_MODEL.md). Builds the C++ drivers in cpp/parity against ooa_prod's own sources
# (--prod DIR, default ~/git/ooa_prod, else this repo's ooa_prod/ staging copy) into a scratch folder, runs each
# gate, and removes the scratch folder. Nothing is installed and nothing keeps running. Exit 0 every gate passed.
#
#   automate/tests/run_ooa_parity_tests.sh [--prod DIR] [--keep]
set -u
# never touch a real key store: the gates use canned answers only
export OOA_KEYS_DB=/nonexistent/ooa_parity_keys.ehd
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Never the person's own data (a cores host writes OSA's watch list): the gates set their own scratch folders
export OSA_DATA=/nonexistent/ooa_test_osa_data OSA_V2_DATA=/nonexistent/ooa_test_osa_v2_data
export OOA_DATA=/nonexistent/ooa_test_ooa_data OCA_DATA=/nonexistent/ooa_test_oca_data
PROD=${HOME}/git/ooa_prod
[ -d "${PROD}/cpp/src/pricing" ] || PROD=${HERE}/ooa_prod
KEEP=0
while [ $# -gt 0 ]; do
    case "$1" in
        --prod) PROD=$2; shift 2 ;;
        --keep) KEEP=1; shift ;;
        *) echo "usage: $0 [--prod DIR] [--keep]" >&2; exit 64 ;;
    esac
done
SRC=${PROD}/cpp/src
[ -d "${SRC}/pricing" ] || { echo "ERROR - no ooa_prod sources in ${PROD}" >&2; exit 64; }
W=$(mktemp -d "${TMPDIR:-/tmp}/ooa_parity.XXXXXX")
[ ${KEEP} -eq 1 ] && echo "scratch: ${W}" || trap 'rm -rf "${W}"' EXIT
CXX=${CXX:-g++}
# The same floating point flags as ooa_prod's cpp/CMakeLists.txt (C++17, no FMA contraction)
FLAGS="-std=c++17 -O2 -ffp-contract=off -Wall -Wextra"
fail=0

echo "== pricing (ooa_prod $(git -C "${PROD}" rev-parse --short HEAD 2>/dev/null || echo staging-copy))"
${CXX} ${FLAGS} -I"${SRC}/core" -I"${SRC}/pricing" "${HERE}/cpp/parity/ooa_pricing_parity.cpp" \
    "${SRC}/pricing/bsm.cpp" "${SRC}/pricing/binomial.cpp" "${SRC}/pricing/iv.cpp" -o "${W}/ooa_pricing_parity" \
    || { echo "FAIL build of ooa_pricing_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/pricing_cases.py" cases "${W}/pricing.cases" || exit 1
"${W}/ooa_pricing_parity" < "${W}/pricing.cases" > "${W}/pricing.cpp.out" || { echo "FAIL ooa_pricing_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/pricing_cases.py" check "${W}/pricing.cases" "${W}/pricing.cpp.out" || fail=1

echo "== core (ooa.core vs cpp/src/core)"
${CXX} ${FLAGS} -I"${SRC}/core" "${HERE}/cpp/parity/ooa_core_parity.cpp" "${SRC}/core/occ.cpp" "${SRC}/core/calendar.cpp" \
    "${SRC}/core/contract.cpp" "${SRC}/core/clock.cpp" "${SRC}/core/event_queue.cpp" -o "${W}/ooa_core_parity" \
    || { echo "FAIL build of ooa_core_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/core_cases.py" cases "${W}/core.cases" || exit 1
"${W}/ooa_core_parity" < "${W}/core.cases" > "${W}/core.cpp.out" || { echo "FAIL ooa_core_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/core_cases.py" check "${W}/core.cases" "${W}/core.cpp.out" || fail=1

echo "== surface (expiry cutoff, years to expiry, dividends, vol surface)"
${CXX} ${FLAGS} -I"${SRC}/core" -I"${SRC}/pricing" "${HERE}/cpp/parity/ooa_surface_parity.cpp" "${SRC}/core/occ.cpp" \
    "${SRC}/core/calendar.cpp" "${SRC}/core/contract.cpp" "${SRC}/pricing/inputs.cpp" "${SRC}/pricing/vol_surface.cpp" \
    "${SRC}/pricing/bsm.cpp" "${SRC}/pricing/iv.cpp" "${SRC}/pricing/binomial.cpp" -o "${W}/ooa_surface_parity" || { echo "FAIL build of ooa_surface_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/surface_cases.py" cases "${W}/surface.cases" || exit 1
"${W}/ooa_surface_parity" < "${W}/surface.cases" > "${W}/surface.cpp.out" || { echo "FAIL ooa_surface_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/surface_cases.py" check "${W}/surface.cases" "${W}/surface.cpp.out" || fail=1

echo "== marketdata (records, CSV, synthetic generator, Alpaca snapshot parsing, open interest)"
JSON_INC=$(dirname "$(find "${PROD}/cpp" -path '*nlohmann/json.hpp' -print -quit 2>/dev/null)")
# alpaca.cpp's HTTP client and thread pool are DataReel's: link ooa_prod's built libdatareel.a (cmake --build cpp/build)
DATAREEL_LIB=${PROD}/cpp/build/datareel/libdatareel.a
[ -f "${DATAREEL_LIB}" ] || { echo "FAIL ${DATAREEL_LIB} missing: build ooa_prod first"; exit 1; }
# DataReel's platform defines, as ooa_prod's build compiled them
DR_DEFS=$(sed -n 's/^CXX_DEFINES = //p' "${PROD}/cpp/build/CMakeFiles/ooa_marketdata.dir/flags.make" 2>/dev/null)
[ -n "${DR_DEFS}" ] || DR_DEFS="-DGNU -D__LINUX__ -D__POSIX__ -D__UNIX__ -D__CONSOLE__ -D__64_BIT_DATABASE_ENGINE__ -D__ENABLE_64_BIT_INTEGERS__ -D__USE_NATIVE_FLOAT_TYPES__ -D__USE_NATIVE_INT_TYPES__ -D_FILE_OFFSET_BITS=64"
# alpaca.cpp reads its keys through cpp/src/keys (the environment, then the encrypted key store)
KEYS_SRC=("${SRC}/keys/key_source.cpp" "${SRC}/keys/keystore.cpp" "${SRC}/keys/unlock.cpp" "${SRC}/keys/sysutil.cpp")
${CXX} ${FLAGS} ${DR_DEFS} -I"${SRC}/core" -I"${SRC}/pricing" -I"${SRC}/marketdata" -I"${SRC}/keys" -I"${JSON_INC}/.." \
    -I"${PROD}/cpp/3plibs/datareel/include" "${KEYS_SRC[@]}" \
    "${HERE}/cpp/parity/ooa_marketdata_parity.cpp" "${SRC}/marketdata/alpaca.cpp" "${SRC}/marketdata/market_data.cpp" \
    "${SRC}/marketdata/oi_import.cpp" "${SRC}/core/occ.cpp" "${SRC}/core/calendar.cpp" "${SRC}/core/contract.cpp" \
    "${SRC}/core/json_writer.cpp" "${SRC}/core/event_queue.cpp" "${SRC}/core/clock.cpp" "${SRC}/pricing/bsm.cpp" "${SRC}/pricing/inputs.cpp" \
    "${DATAREEL_LIB}" -lpthread -lssl -lcrypto -lz -o "${W}/ooa_marketdata_parity" || { echo "FAIL build of ooa_marketdata_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/marketdata_cases.py" cases "${W}/marketdata.cases" || exit 1
"${W}/ooa_marketdata_parity" < "${W}/marketdata.cases" > "${W}/marketdata.cpp.out" || { echo "FAIL ooa_marketdata_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/marketdata_cases.py" check "${W}/marketdata.cases" "${W}/marketdata.cpp.out" || fail=1

echo "== store (the chain store's queries: DataReel gxDatabase + gxBtree vs ooa.store)"
${CXX} ${FLAGS} ${DR_DEFS} -I"${SRC}/core" -I"${SRC}/pricing" -I"${SRC}/marketdata" -I"${SRC}/store" \
    -I"${PROD}/cpp/3plibs/datareel/include" "${HERE}/cpp/parity/ooa_store_parity.cpp" "${SRC}/store/chain_store.cpp" \
    "${SRC}/marketdata/market_data.cpp" "${SRC}/core/occ.cpp" "${SRC}/core/calendar.cpp" "${SRC}/core/contract.cpp" \
    "${SRC}/core/json_writer.cpp" "${SRC}/pricing/bsm.cpp" "${SRC}/pricing/inputs.cpp" \
    "${DATAREEL_LIB}" -lpthread -lssl -lcrypto -lz -o "${W}/ooa_store_parity" || { echo "FAIL build of ooa_store_parity"; exit 1; }
mkdir -p "${W}/stores"
python3 "${HERE}/python/ooa/parity/store_cases.py" cases "${W}/store.cases" "${W}/stores" || exit 1
"${W}/ooa_store_parity" < "${W}/store.cases" > "${W}/store.cpp.out" || { echo "FAIL ooa_store_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/store_cases.py" check "${W}/store.cases" "${W}/store.cpp.out" "${W}/stores" || fail=1

echo "== portfolio (ledger: double entry, FIFO lots; Reg T strategy-based margin)"
${CXX} ${FLAGS} -I"${SRC}/core" -I"${SRC}/portfolio" "${HERE}/cpp/parity/ooa_portfolio_parity.cpp" \
    "${SRC}/portfolio/ledger.cpp" "${SRC}/portfolio/margin.cpp" "${SRC}/core/occ.cpp" "${SRC}/core/calendar.cpp" \
    "${SRC}/core/contract.cpp" -o "${W}/ooa_portfolio_parity" || { echo "FAIL build of ooa_portfolio_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/portfolio_cases.py" cases "${W}/portfolio.cases" || exit 1
"${W}/ooa_portfolio_parity" < "${W}/portfolio.cases" > "${W}/portfolio.cpp.out" || { echo "FAIL ooa_portfolio_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/portfolio_cases.py" check "${W}/portfolio.cases" "${W}/portfolio.cpp.out" || fail=1

echo "== orders (the fill simulator, combos, stops, the liquidity floor, fees)"
${CXX} ${FLAGS} ${DR_DEFS} -I"${SRC}/core" -I"${SRC}/trading" -I"${PROD}/cpp/3plibs/datareel/include" \
    "${HERE}/cpp/parity/ooa_orders_parity.cpp" "${SRC}/trading/orders.cpp" "${SRC}/core/occ.cpp" "${SRC}/core/json_writer.cpp" \
    "${DATAREEL_LIB}" -lpthread -lssl -lcrypto -lz -o "${W}/ooa_orders_parity" || { echo "FAIL build of ooa_orders_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/orders_cases.py" cases "${W}/orders.cases" || exit 1
"${W}/ooa_orders_parity" < "${W}/orders.cases" > "${W}/orders.cpp.out" || { echo "FAIL ooa_orders_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/orders_cases.py" check "${W}/orders.cases" "${W}/orders.cpp.out" || fail=1

echo "== session (ooa_prod's ooa run vs ooa.trading.run, with and without --strategy flow: byte-identical journals)"
OOA_BIN=${PROD}/cpp/bin/ooa
if [ -x "${OOA_BIN}" ]; then
    python3 "${HERE}/python/ooa/parity/session_cases.py" run "${OOA_BIN}" "${W}/sessions" "${SESSION_SCENARIOS:-400}" || fail=1
else
    echo "FAIL ${OOA_BIN} missing: build ooa_prod first (cmake --build cpp/build)"; fail=1
fi

echo "== analytics (model value, Greek attribution, what-if)"
${CXX} ${FLAGS} -I"${SRC}/core" -I"${SRC}/pricing" -I"${SRC}/portfolio" "${HERE}/cpp/parity/ooa_analytics_parity.cpp" \
    "${SRC}/portfolio/analytics.cpp" "${SRC}/pricing/bsm.cpp" -o "${W}/ooa_analytics_parity" || { echo "FAIL build of ooa_analytics_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/analytics_cases.py" cases "${W}/analytics.cases" || exit 1
"${W}/ooa_analytics_parity" < "${W}/analytics.cases" > "${W}/analytics.cpp.out" || { echo "FAIL ooa_analytics_parity run"; exit 1; }
python3 "${HERE}/python/ooa/parity/analytics_cases.py" check "${W}/analytics.cases" "${W}/analytics.cpp.out" || fail=1

echo "== recovery and report (ooa_prod's ooa recover / ooa report vs ooa.trading.recovery / report)"
if [ -x "${OOA_BIN}" ]; then
    python3 "${HERE}/python/ooa/parity/recovery_cases.py" run "${OOA_BIN}" "${W}/recovery" "${RECOVERY_SCENARIOS:-150}" || fail=1
else
    echo "FAIL ${OOA_BIN} missing: build ooa_prod first (cmake --build cpp/build)"; fail=1
fi

echo "== session helpers (preview, replace, model book, Greeks, submit / cancel now, snapshot, restore after a restart)"
${CXX} ${FLAGS} ${DR_DEFS} -I"${SRC}/core" -I"${SRC}/pricing" -I"${SRC}/portfolio" -I"${SRC}/trading" -I"${SRC}/marketdata" \
    -I"${JSON_INC}/.." -I"${PROD}/cpp/3plibs/datareel/include" "${HERE}/cpp/parity/ooa_session_parity.cpp" \
    "${SRC}/trading/session.cpp" "${SRC}/trading/orders.cpp" "${SRC}/trading/ticket.cpp" "${SRC}/trading/recovery.cpp" \
    "${SRC}/portfolio/ledger.cpp" "${SRC}/portfolio/margin.cpp" "${SRC}/portfolio/analytics.cpp" "${SRC}/marketdata/market_data.cpp" \
    "${SRC}/core/occ.cpp" "${SRC}/core/calendar.cpp" "${SRC}/core/contract.cpp" "${SRC}/core/json_writer.cpp" \
    "${SRC}/core/event_queue.cpp" "${SRC}/core/clock.cpp" "${SRC}/pricing/bsm.cpp" "${SRC}/pricing/iv.cpp" \
    "${SRC}/pricing/binomial.cpp" "${SRC}/pricing/inputs.cpp" "${DATAREEL_LIB}" -lpthread -lssl -lcrypto -lz \
    -o "${W}/ooa_session_parity" || { echo "FAIL build of ooa_session_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/session_extra_cases.py" run "${W}/ooa_session_parity" "${W}/session_extra" "${SESSION_EXTRA_CASES:-300}" || fail=1

echo "== AI traders (ooa_prod's ooa traders run vs ooa.agents.traders: byte-identical trader folders)"
if [ -x "${OOA_BIN}" ]; then
    python3 "${HERE}/python/ooa/parity/traders_cases.py" run "${OOA_BIN}" "${W}/traders" "${TRADER_SCENARIOS:-8}" || fail=1
else
    echo "FAIL ${OOA_BIN} missing: build ooa_prod first (cmake --build cpp/build)"; fail=1
fi

echo "== model cores (registry commands, host replays run twice, site and admin exports)"
if [ -x "${OOA_BIN}" ]; then
    python3 "${HERE}/python/ooa/parity/cores_cases.py" run "${OOA_BIN}" "${W}/cores" "${CORE_SCENARIOS:-3}" || fail=1
else
    echo "FAIL ${OOA_BIN} missing: build ooa_prod first (cmake --build cpp/build)"; fail=1
fi

echo "== HTTP API (ooa run --api-port vs ooa.trading.run --api-port: byte-identical HTTP responses)"
if [ -x "${OOA_BIN}" ]; then
    python3 "${HERE}/python/ooa/parity/api_cases.py" run "${OOA_BIN}" "${W}/api" "${API_SCENARIOS:-40}" || fail=1
else
    echo "FAIL ${OOA_BIN} missing: build ooa_prod first (cmake --build cpp/build)"; fail=1
fi

echo "== live data (the Alpaca poller on canned answers, unusual activity, the quote recorder)"
${CXX} ${FLAGS} ${DR_DEFS} -I"${SRC}/core" -I"${SRC}/pricing" -I"${SRC}/marketdata" -I"${SRC}/store" -I"${SRC}/keys" -I"${JSON_INC}/.." \
    -I"${PROD}/cpp/3plibs/datareel/include" "${KEYS_SRC[@]}" "${HERE}/cpp/parity/ooa_live_parity.cpp" "${SRC}/marketdata/alpaca.cpp" \
    "${SRC}/marketdata/market_data.cpp" "${SRC}/marketdata/options_activity.cpp" "${SRC}/store/quote_recorder.cpp" \
    "${SRC}/store/chain_store.cpp" "${SRC}/core/occ.cpp" "${SRC}/core/calendar.cpp" "${SRC}/core/contract.cpp" \
    "${SRC}/core/json_writer.cpp" "${SRC}/core/event_queue.cpp" "${SRC}/core/clock.cpp" "${SRC}/pricing/bsm.cpp" \
    "${SRC}/pricing/inputs.cpp" "${DATAREEL_LIB}" -lpthread -lssl -lcrypto -lz -o "${W}/ooa_live_parity" \
    || { echo "FAIL build of ooa_live_parity"; exit 1; }
python3 "${HERE}/python/ooa/parity/live_cases.py" run "${W}/ooa_live_parity" "${W}/live" "${LIVE_SCENARIOS:-60}" || fail=1

[ ${fail} -eq 0 ] && echo "== parity: all gates passed" || echo "== parity: FAILED"
exit ${fail}
