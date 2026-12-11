# Developer guide

How the code is written and tested, and how to add to it: a data source, a strategy or AI trader, a window.

## Conventions

- **C++17**, built with `-Wall -Wextra` and no warnings; `-ffp-contract=off` everywhere so floating point results
  repeat bit for bit across builds.
- **Integers for money and time**: `Price` is 1/10,000 of a dollar, `Timestamp` is ns since the epoch in UTC
  (cpp/src/core/types.h). Money is written exactly (`money_text`, `parse_money`); doubles stay inside pricing.
- **Determinism**: one event queue ordered by (time, push order); seeded generators (`SplitMix64`, never
  `std::normal_distribution`, which differs between libraries); a replay of the same input gives a byte-identical
  journal, and tests check it.
- **Virtual only**: no broker order code. Market data and AI model calls are the only network use.
- **Secrets**: keys only from the environment or OOA's encrypted key store (`python/ooa/keys`, [keys.md](keys.md)); never a plain text key file
  (a `key_file` config is refused), never a live trading key; never in argv, logs, files, journals or test output
  (tests check that). Code that reads a key file or accepts a live key is not accepted.
- **Copy, don't link, from OSA**: code reused from osa_prod is copied into ooa_prod (DataReel, nlohmann/json,
  `view_common`, the launcher) and renamed; nothing links into OSA's programs or writes to OSA's data.
- **File headers**: each source file starts with the DataReel header block (compiler, creation and modification
  dates, copyright) and a comment saying what the file is for.
- **READMEs and docs**: every directory has a README.md listing its files; the guides and references are in `docs/`
  (index: docs/README.md). Run `automate/ooa_doc_links.py` after editing them: it checks every relative link and
  anchor.
- **Git**: work on a branch, one per phase or topic (`phase7-ai-traders`, `docs-set`), pushed to the
  project's git server; never force-push; master moves when the owner says to merge. Commit messages say what and why, and the test result.

## Layout

[architecture.md](architecture.md#where-the-code-is) lists every directory. The CMake targets: `ooa_core`,
`ooa_pricing`, `ooa_marketdata`, `ooa_trading` (with the HTTP API), `ooa_agents`, `ooa_gui` (when wxWidgets is
found), the programs `ooa` and the windows, and one test executable per `cpp/tests/test_*.cpp`.

## Testing

    nice -n 10 cmake --build cpp/build -j4 && ctest --test-dir cpp/build --output-on-failure

| Kind | Where | What it pins down |
|---|---|---|
| Unit | test_occ, test_event_queue, test_calendar, test_pricing, test_store, test_ledger, test_trading, test_margin | formats, ordering, formulas against Hull's reference values, the store's queries, FIFO lots, fills, Reg T requirements |
| Golden scenarios | test_golden, test_rules | whole sessions with hand-computed cash, positions and P&L (an exercised long call, an assigned short put, a partial fill then cancel, margin calls, stops, combos, early assignment) |
| Invariants | every session test | `Session::check()` after every event: the ledger balances, the journal's cash equals the ledger's, orders are consistent; a test fails on any `violations()` |
| Determinism | test_golden, test_event_queue, test_rules | the same input twice gives the same journal bytes (memory, CSV and DataReel replays agree) |
| Live and API | test_live, test_ticket, test_analysis | canned Alpaca answers, a live-clock session with the API on a real loopback socket, recovery, preview / replace, the windows' endpoints |
| AI traders | test_agents | the risk gate, stub plans, decision records, the kill switch, the cost cap with a fake command-backend agent |
| End to end | test_cli.sh, test_gui_start.sh | every CLI command on synthetic data; each window's `--help` and the launcher's `--list` / `--check` without a display |

The test runner is `cpp/tests/test_main.h` (`TEST(name)`, `CHECK`, `CHECK_EQ`); no framework is needed.
`cpp/tests/scenario.h` builds quotes, prints and orders by hand (`opt`, `und`, `order`, `Run`). Tests that write
files use a folder under `$TMPDIR` named after the process and remove it.

The network test (`live_alpaca_optional`) runs only with the Alpaca keys in the environment; offline it prints
`skipped`, so ctest stays green.

## Adding a data source

Implement `MarketDataSource` (cpp/src/marketdata/market_data.h): `next(MarketRecord&)` returns records in time
order and false at the end; `describe()` names it; set `error_` when it fails (not just ends). A blocking source
(like the Alpaca poller) is fine: the session pulls the next record outside its lock. Give it a CLI `--data` form in
`ooa_cli.cpp` and a test with canned input.

## Adding a strategy or an AI trader

- A C++ strategy: derive from `Strategy` (cpp/src/trading/strategy.h), override `on_event` (and `on_close`), place
  orders with `StrategyContext::submit` and put the inputs in `OrderSubmit::decision`; `attach_strategy(session, s)`.
  `FlowStrategy` is the example; `--strategy` in `ooa_cli.cpp` picks one by name.
- An AI trader: a new entry in the traders file. A new rules style is a branch in `stub_plan()`
  (cpp/src/agents/ai_model.cpp); a new agent CLI is a `command` backend entry, no code; a new kind of backend is a
  class implementing `AiModel::decide` registered in `make_model()`.
- Test it with a scenario that pins the decision record and the risk gate's answer (see test_agents.cpp).

## Adding a window

1. `cpp/src/gui/ooa_<name>.cpp`: a `wxFrame` using `ooagui::ApiClient` (or files), `osamon::pal` colours and
   `SetOoaIcons` (the site style icon PNGs in cpp/src/gui/ooa_icon_png.h; the Tk windows get it from `tk_root`,
   python/ooa/gui/icons); `WindowOptions` for `--port`, `--underlying`, `--snapshot`; `SetAppName("ooa_<name>")` (its
   WM_CLASS); the `wxApp` class outside the anonymous namespace; `wxEntry` called with only the program name.
2. Add it to `OOA_WINDOW_PROGRAMS` in cpp/CMakeLists.txt.
3. A tile in `automate/ooa_launcher.example.cfg` (with `added = <date>` so existing configs get it), an entry in
   `automate/ooa_desktop_files.sh`, and its name in `cpp/tests/test_gui_start.sh`.
4. Check it headless (below) and put a screenshot in `docs/images/`.

Data a window needs that the API does not give yet goes into `cpp/src/api/http_api.cpp` with a test in
test_ticket.cpp or test_live.cpp.

## Checking a window headless

Never use the desktop's own display (`DISPLAY=:0` is the author's desktop). Run the window inside a headless mutter,
through Xwayland (a pure Wayland snapshot comes out blank):

    cat > /tmp/run_x11.sh <<'EOS'
    #!/bin/sh
    GDK_BACKEND=x11 exec "$@"
    EOS
    chmod +x /tmp/run_x11.sh
    automate/ooa_engine.sh demo 8799 &
    env -u DISPLAY -u WAYLAND_DISPLAY -u DBUS_SESSION_BUS_ADDRESS dbus-run-session -- \
      mutter --headless --wayland --virtual-monitor 1600x1000 --wayland-display=ooa-test-1 -- \
      /tmp/run_x11.sh "$PWD/cpp/bin/ooa_manual_trader" --port=8799 --underlying=SYN --snapshot=/tmp/mt.png

`--snapshot` writes the window's own pixels (GTK's `gdk_pixbuf_get_from_window`, looked up with dlsym, as osa_prod's
windows do) once it has its data, then exits. The Manual Trader previews a sample bull call spread first. Stop the
engine afterwards.

## Pitfalls

- **DataReel B-tree keys share pointers when copied.** `DatabaseKeyB`'s copy constructor and assignment copy the
  `db_key` pointer, not the key data, so a copied key points into the original (often a dead stack object). Give
  every key class its own copy constructor and assignment that copy the data and point `db_key` at their own
  member (cpp/src/store/chain_store.cpp `ContractKey`, `TimeKey`).
- **`gxBtree::FindPrev` after `PartialFind`** does not continue from the found key; walk forward with `FindNext`
  instead (chain_store.cpp `last_at_or_before`).
- **wxWidgets and options**: pass `wxEntry` only the program name; wx's own command line parser rejects the
  windows' options.
- **wx tab labels**: `&` marks a mnemonic; write `&&` for a literal ampersand ("Daily P&&L").
- **An order and a quote at the same time**: the order was queued first and sees the quote before it.
- **Live runs**: once the feed ends, a live session stops instead of sleeping until its next timer (tomorrow's close).
