# cpp

The ooa_prod C++17 programs and libraries, their CMake build, and the vendored DataReel 7.5.2.

| | |
|---|---|
| Status | the engine, the C++ windows, the model cores (stub, fixed rules, Claude Code, command and API backends; risk gate, scoreboard), their live host and the process manager, with tests |
| Language | C++17, built with `-ffp-contract=off` (a replay gives the same answer bit for bit on every node) |
| Mode | virtual: no order reaches a broker; keys only for live market data and AI models ([../docs/keys.md](../docs/keys.md)) |

## Build and test

    cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
    cmake --build cpp/build -j4            # on the workstation: nice -n 10 (the load rule)
    ctest --test-dir cpp/build --output-on-failure

The tests are plain programs (`cpp/build/tests/test_occ`, `test_event_queue`, `test_datareel`) using the
self-contained runner in `tests/test_main.h`; no test framework is needed. Binaries are never committed.

## Layout

| Directory | What it is for |
|---|---|
| src/core/ | `calendar.h` civil dates and US Eastern time, `occ.h` OCC symbol (parse/format the 21-character and compact forms), `contract.h` contract terms (multiplier, American/European, physical/cash), `clock.h` SimClock (replay jumps to the next event, live follows wall time), `event_queue.h` the single time-ordered event queue and loop, `types.h` integer time (ns UTC) and price (1/10,000 dollar) |
| src/marketdata/ | MarketRecord and the sources: CSV replay, synthetic (seeded), in memory, Alpaca live (alpaca.h); open interest import; the unusual options activity |
| src/pricing/ | Black-Scholes-Merton and Greeks, American binomial (CRR, Leisen-Reimer, cash dividends), implied volatility, expiry/rate/dividend inputs, the vol surface |
| src/trading/ | orders, fees, the fill simulator (ask/bid, slippage, size cap, liquidity floor), the session engine and journal |
| src/portfolio/ | the double-entry ledger with FIFO lots, Reg T margin, Greek attribution and what-if scenarios |
| src/store/ | the chain store on DataReel 7.5.2 (gxDatabase + two gxBtree indexes), importer, DB replay; the live quote recorder |
| src/agents/ | the options traders: model backends (AI and fixed rules), the trader strategy and its risk gate, the model cores and their host, the scoreboard, the website export, replay / live runners ([src/agents/README.md](src/agents/README.md)) |
| src/manager/ | `ooa_manager`, the process manager ([src/manager/README.md](src/manager/README.md)) |
| src/keys/ | OOA's encrypted key store (EPDB) and its unlock methods (KMS, vault, command, smart card), where every key comes from ([src/keys/README.md](src/keys/README.md)) |
| prompts/ | options_plan.md: the AI traders' instructions |
| src/api/ | `ooa_cli.cpp`, the command line (cpp/bin/ooa); `keys_cmd.cpp`, `ooa keys`; `http_api.h`, the local HTTP JSON API |
| tests/ | unit tests (`test_main.h` runner), test_cli.sh (the CLI end to end), test_db_backup.sh and test_osa_news.sh (the two scripts in automate/), test_keys_cli.sh (`ooa keys` end to end) with the made-up cloud CLIs in tests/fakes/ ([tests/fakes/README.md](tests/fakes/README.md)) |
| web/ | the monitor UI (index.html), served by the API with `--web cpp/web` |
| src/gui/ | the wxWidgets windows: ooa_launcher, ooa_manual_trader, ooa_portfolio, ooa_vol_surface, ooa_ai_traders; gui_common (API client, snapshot, payoff chart), view_common and launcher_config (copied from osa_prod) |
| 3plibs/third_party/ | nlohmann/json 3.11.3 (copied from osa_prod) for reading JSON |
| 3plibs/datareel/ | DataReel 7.5.2, vendored from release tag 7.5.2 (see VENDORED.txt) |
| bin/ | built programs (never committed) |

## Files

| File | What it is for |
|---|---|
| CMakeLists.txt | the build: DataReel 7.5.2 (64-bit engine, native types, the layout osa_prod uses), ooa_core, the tests |

## Docs

The guides and references are in [../docs](../docs/README.md): build ([install.md](../docs/install.md)), layout (ooa_public `docs/architecture.md`), testing (ooa_public `docs/developer.md`).
