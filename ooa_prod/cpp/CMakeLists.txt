# CMake build for ooa_prod, the Open Options Analysis programs (C++17).
#
# Builds the vendored DataReel 7.5.2 library (3plibs/datareel, the current release; see 3plibs/datareel/VENDORED.txt)
# the same way osa_prod builds its vendored DataReel, then the ooa libraries and the unit tests.
#
#   cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
#   cmake --build cpp/build -j4
#   ctest --test-dir cpp/build --output-on-failure
#
# On the workstation, builds run at nice 10 with -j4 (the load rule). Binaries are built on each node and never
# committed. Phase 0 is virtual only: no broker, no keys.

cmake_minimum_required(VERSION 3.16)
project(ooa_prod CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(OOA_BIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/bin" CACHE PATH "where the built programs go")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${OOA_BIN_DIR})

# No fused multiply-add: a replay must give the same answer bit for bit on every node (pricing comes in phase 1)
add_compile_options(-ffp-contract=off)

# DataReel 7.5.2: the 64-bit database engine and native types (the layout osa_prod creates its databases with)
set(DATAREEL_64BIT_DATABASE ON CACHE BOOL "" FORCE)
set(DATAREEL_NATIVE_TYPES ON CACHE BOOL "" FORCE)
set(DATAREEL_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GXREPL_TEST_HOOKS OFF CACHE BOOL "" FORCE)
add_subdirectory(3plibs/datareel datareel EXCLUDE_FROM_ALL)
find_package(Threads REQUIRED)

# ---- ooa libraries (src/<layer>) ----
# core: OCC contract ids, contract terms, the simulated clock, the event queue
add_library(ooa_core STATIC src/core/occ.cpp src/core/contract.cpp src/core/clock.cpp src/core/event_queue.cpp
            src/core/calendar.cpp src/core/json_writer.cpp)
target_include_directories(ooa_core PUBLIC src/core)
target_compile_options(ooa_core PRIVATE -Wall -Wextra)
# pricing: Black-Scholes-Merton, binomial (CRR / Leisen-Reimer, cash dividends), implied volatility, inputs
add_library(ooa_pricing STATIC src/pricing/bsm.cpp src/pricing/binomial.cpp src/pricing/iv.cpp src/pricing/inputs.cpp
            src/pricing/vol_surface.cpp)
target_include_directories(ooa_pricing PUBLIC src/pricing)
target_link_libraries(ooa_pricing PUBLIC ooa_core)
target_compile_options(ooa_pricing PRIVATE -Wall -Wextra)

# Header-only third party libraries (nlohmann/json, copied from osa_prod)
add_library(ooa_third_party INTERFACE)
target_include_directories(ooa_third_party INTERFACE 3plibs/third_party)

# keys: OOA's encrypted key store (EPDB through epdb_auth_tool; KMS / vault / command unlock) and the key source
add_library(ooa_keys STATIC src/keys/sysutil.cpp src/keys/keystore.cpp src/keys/unlock.cpp src/keys/key_source.cpp)
target_include_directories(ooa_keys PUBLIC src/keys)
target_link_libraries(ooa_keys PUBLIC ooa_third_party)
target_compile_options(ooa_keys PRIVATE -Wall -Wextra)

# marketdata: MarketRecord, CSV replay, synthetic quotes; store: the DataReel chain store and importer
add_library(ooa_marketdata STATIC src/marketdata/market_data.cpp src/marketdata/alpaca.cpp src/marketdata/oi_import.cpp src/marketdata/options_activity.cpp
            src/store/chain_store.cpp src/store/quote_recorder.cpp)
target_include_directories(ooa_marketdata PUBLIC src/marketdata src/store)
target_link_libraries(ooa_marketdata PUBLIC ooa_pricing ooa_keys ooa_third_party DataReel::datareel Threads::Threads)
target_compile_options(ooa_marketdata PRIVATE -Wall -Wextra)

# portfolio: the double-entry ledger and FIFO lots; trading: orders, fees, fills, the session engine
add_library(ooa_trading STATIC src/portfolio/ledger.cpp src/portfolio/margin.cpp src/portfolio/analytics.cpp
            src/trading/strategy.cpp src/trading/ticket.cpp src/trading/orders.cpp src/trading/session.cpp
            src/trading/strategies.cpp src/trading/report.cpp src/trading/recovery.cpp src/trading/venue.cpp src/api/http_api.cpp)
target_include_directories(ooa_trading PUBLIC src/portfolio src/trading src/api)
target_link_libraries(ooa_trading PUBLIC ooa_marketdata ooa_pricing ooa_third_party DataReel::datareel)
target_compile_options(ooa_trading PRIVATE -Wall -Wextra)

# agents: the AI options traders (model backends, the trader strategy and its risk gate, the scoreboard, runners)
add_library(ooa_agents STATIC src/agents/ai_model.cpp src/agents/ai_trader.cpp src/agents/osa_signals.cpp src/agents/rules_model.cpp src/agents/scoreboard.cpp src/agents/trader_runner.cpp
            src/agents/cores.cpp src/agents/core_manifest.cpp src/agents/host_settings.cpp src/agents/site_export.cpp)
target_include_directories(ooa_agents PUBLIC src/agents)
target_link_libraries(ooa_agents PUBLIC ooa_trading Threads::Threads)
target_compile_options(ooa_agents PRIVATE -Wall -Wextra)

# ooa: the command line (cpp/bin/ooa)
add_executable(ooa src/api/ooa_cli.cpp src/api/keys_cmd.cpp)
target_link_libraries(ooa PRIVATE ooa_agents ooa_trading ooa_third_party)
target_compile_options(ooa PRIVATE -Wall -Wextra)

# ooa_manager: the process manager (cpp/bin/ooa_manager, docs/manager.md)
add_executable(ooa_manager src/manager/ooa_manager.cpp)
target_link_libraries(ooa_manager PRIVATE ooa_trading ooa_third_party)
target_compile_options(ooa_manager PRIVATE -Wall -Wextra)

# ---- the C++ windows (wxWidgets 3.3, the static EPDB build, as osa_prod's windows) ----
#   ooa_launcher       the app launcher (copied from osa_prod's cpp/osa_launcher; ~/.config/ooa/ooa_prod_launcher.cfg)
#   ooa_manual_trader  the manual trading window; ooa_portfolio (positions, Greeks, P&L); ooa_vol_surface
# They talk to an ooa engine over its 127.0.0.1 API. -DOOA_WX_CONFIG=/path/to/wx-config, else
# ~/3plibs/wxWidgets-3.3.4_epdb_rhel<N>/bin/wx-config; without one they are skipped.
set(OOA_WX_CONFIG "" CACHE FILEPATH "wx-config of the static wxWidgets build for the C++ windows")
if(NOT OOA_WX_CONFIG)
  if(EXISTS /etc/os-release)
    file(STRINGS /etc/os-release _ooa_ver REGEX "^VERSION_ID=")
  endif()
  string(REGEX MATCH "[0-9]+" _ooa_major "${_ooa_ver}")
  set(_ooa_wx "$ENV{HOME}/3plibs/wxWidgets-3.3.4_epdb_rhel${_ooa_major}/bin/wx-config")
  if(EXISTS "${_ooa_wx}")
    set(OOA_WX_CONFIG "${_ooa_wx}" CACHE FILEPATH "" FORCE)
  endif()
endif()
if(OOA_WX_CONFIG)
  get_filename_component(_wx_bin "${OOA_WX_CONFIG}" DIRECTORY)
  get_filename_component(_wx_prefix "${_wx_bin}" DIRECTORY)
  execute_process(COMMAND ${OOA_WX_CONFIG} --prefix=${_wx_prefix} --static=yes --cxxflags core,base
                  OUTPUT_VARIABLE _wx_cxx OUTPUT_STRIP_TRAILING_WHITESPACE)
  execute_process(COMMAND ${OOA_WX_CONFIG} --prefix=${_wx_prefix} --static=yes --libs core,base
                  OUTPUT_VARIABLE _wx_libs OUTPUT_STRIP_TRAILING_WHITESPACE)
  separate_arguments(_wx_cxx UNIX_COMMAND "${_wx_cxx}")
  separate_arguments(_wx_libs UNIX_COMMAND "${_wx_libs}")
  add_library(ooa_gui STATIC src/gui/view_common.cpp src/gui/gui_common.cpp)
  target_include_directories(ooa_gui PUBLIC src/gui)
  target_compile_options(ooa_gui PUBLIC ${_wx_cxx})
  target_link_libraries(ooa_gui PUBLIC ooa_agents ooa_trading ooa_third_party ${_wx_libs} ${CMAKE_DL_LIBS})
  target_compile_options(ooa_gui PRIVATE -Wall -Wextra)
  # the Help menu's Legal Notices / About text: the repo's NOTICE and version.txt, embedded at build time
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../NOTICE
               ${CMAKE_CURRENT_SOURCE_DIR}/../version.txt)
  file(READ ${CMAKE_CURRENT_SOURCE_DIR}/../NOTICE OOA_NOTICE_TEXT)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/../version.txt OOA_VERSION_TEXT LIMIT_COUNT 1)
  if(NOT OOA_VERSION_TEXT)         # only when version.txt is empty: the commit the build was configured from
    execute_process(COMMAND git -C ${CMAKE_CURRENT_SOURCE_DIR} rev-parse --short HEAD OUTPUT_VARIABLE _ooa_rev
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    set(OOA_VERSION_TEXT "commit ${_ooa_rev}")
    if(NOT _ooa_rev)
      set(OOA_VERSION_TEXT "unknown")
    endif()
  endif()
  configure_file(src/gui/ooa_notice_text.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/ooa_notice_text.h @ONLY)
  target_include_directories(ooa_gui PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
  set(OOA_WINDOW_PROGRAMS ooa_launcher ooa_manual_trader ooa_portfolio ooa_vol_surface ooa_ai_traders)
  foreach(prog ${OOA_WINDOW_PROGRAMS})
    add_executable(${prog} src/gui/${prog}.cpp)
    target_link_libraries(${prog} PRIVATE ooa_gui)
    target_compile_options(${prog} PRIVATE -Wall -Wextra)
  endforeach()
  message(STATUS "OOA C++ windows: ${OOA_WINDOW_PROGRAMS} (wx-config ${OOA_WX_CONFIG})")
else()
  message(STATUS "OOA C++ windows skipped: no static wxWidgets (set OOA_WX_CONFIG)")
endif()

# ---- unit tests (tests/, a self-contained runner: tests/test_main.h) ----
enable_testing()
foreach(t test_occ test_event_queue test_calendar test_pricing test_store test_ledger test_trading test_golden
         test_margin test_rules test_live test_analysis test_ticket test_agents test_rules_core test_keys)
  add_executable(${t} tests/${t}.cpp)
  target_include_directories(${t} PRIVATE tests)
  target_link_libraries(${t} PRIVATE ooa_core ooa_pricing ooa_trading ooa_agents ooa_third_party)
  target_compile_options(${t} PRIVATE -Wall -Wextra)
  set_target_properties(${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tests)
  add_test(NAME ${t} COMMAND ${t})
endforeach()
# test_datareel: DataReel 7.5.2 works on this node, with the OCC key shape the store will use
add_executable(test_datareel tests/test_datareel.cpp)
target_include_directories(test_datareel PRIVATE tests)
target_link_libraries(test_datareel PRIVATE ooa_core DataReel::datareel)
set_target_properties(test_datareel PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tests)
add_test(NAME test_datareel COMMAND test_datareel)
# test_cli: the ooa command line end to end (synthetic data -> import -> run -> positions), replay determinism
add_test(NAME test_cli COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.sh $<TARGET_FILE:ooa> ${CMAKE_CURRENT_SOURCE_DIR}/../data/samples)
# test_analysis also serves the web UI from cpp/web
set_tests_properties(test_analysis PROPERTIES ENVIRONMENT "OOA_WEB_DIR=${CMAKE_CURRENT_SOURCE_DIR}/web")
# test_gui_start: the windows start without a display (--help) and the launcher's example config checks
add_test(NAME test_db_backup COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_db_backup.sh $<TARGET_FILE:ooa> ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME test_osa_news COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_osa_news.sh ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME test_gui_start COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gui_start.sh ${OOA_BIN_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
# No test ever reads the person's own keys database (test_keys makes its own scratch ones)
foreach(t test_live test_cli test_rules_core test_trading)
  set_tests_properties(${t} PROPERTIES ENVIRONMENT "OOA_KEYS_DB=/nonexistent/ooa_test_keys.ehd")
endforeach()
set_tests_properties(test_agents PROPERTIES ENVIRONMENT "OOA_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..;OOA_KEYS_DB=/nonexistent/ooa_test_keys.ehd")
# test_keys_cli: `ooa keys` end to end on a scratch database, the KMS / vault / command unlock through made-up CLIs
add_test(NAME test_keys_cli COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_keys_cli.sh $<TARGET_FILE:ooa> ${CMAKE_CURRENT_SOURCE_DIR}/tests/fakes)

# An optional component folder builds when present (src/broker: see its README.md)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/broker/CMakeLists.txt)
  include(${CMAKE_CURRENT_SOURCE_DIR}/src/broker/CMakeLists.txt)
endif()
