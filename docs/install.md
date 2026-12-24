# Install and build

OOA builds with CMake on the RHEL 10 workstation (and any Linux with the same tools). Everything it needs is either
vendored in the repository or a system package; the windows need the static wxWidgets build that osa_prod's windows
use.

## Requirements

| Need | Version used | Notes |
|---|---|---|
| C++ compiler | GCC 14.4 (C++17) | built with `-ffp-contract=off` so results repeat bit for bit |
| CMake | 3.31 (3.16 or later) | |
| DataReel | 7.5.2 | vendored in `cpp/3plibs/datareel` from release tag 7.5.2 (1de75470); see `VENDORED.txt` |
| OpenSSL, zlib | system | DataReel's TLS client (Alpaca, the Anthropic API) and replication compression |
| nlohmann/json | 3.11.3 | header only, copied from osa_prod into `cpp/3plibs/third_party` |
| wxWidgets | 3.3.4, static, the EPDB build | only for the windows: `~/3plibs/wxWidgets-3.3.4_epdb_rhel<N>/bin/wx-config`, or `-DOOA_WX_CONFIG=/path/to/wx-config`; without it the windows are skipped and everything else builds |
| Python 3 + yfinance | optional | only `python/ooa_oi/yahoo_oi_dump.py` (open interest from Yahoo) |
| Claude Code (`claude`) | optional | only for AI traders with the `claude_code` backend |

## Build

From the repository root:

    cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
    cmake --build cpp/build -j4

On the workstation, build at nice 10 with `-j4` (the load rule): `nice -n 10 cmake --build cpp/build -j4`.

CMake prints which windows it will build:

    -- OOA C++ windows: ooa_launcher;ooa_manual_trader;ooa_portfolio;ooa_vol_surface;ooa_ai_traders (wx-config .../wxWidgets-3.3.4_epdb_rhel10/bin/wx-config)

The programs go to `cpp/bin` (`OOA_BIN_DIR` changes that):

| Program | What it is |
|---|---|
| `ooa` | the command line (every command: [cli.md](cli.md)) |
| `ooa_manager` | the process manager ([manager.md](manager.md)) |
| `ooa_launcher` | the app launcher |
| `ooa_manual_trader`, `ooa_portfolio`, `ooa_vol_surface`, `ooa_ai_traders` | the windows ([guides/windows.md](guides/windows.md)) |

Binaries are never committed. On a two-node setup they are built once, on the workstation, and copied to the standby,
so both nodes run the same files ([ai/testing-and-upgrades.md](../ooa_prod/docs/ai/testing-and-upgrades.md#4-updating-a-node-that-runs-ooa)).

## Test

    ctest --test-dir cpp/build --output-on-failure

Every suite is expected to pass: unit tests (OCC symbols, the event queue, calendar, pricing, store, ledger, fills,
margin), golden scenarios with hand-computed results, the CLI end to end (`tests/test_cli.sh`), the quote database's copy to a
backup node and the news reader (`tests/test_db_backup.sh`, `tests/test_osa_news.sh`), the API and windows'
data endpoints, the AI traders with a stub model, the key store (`test_keys`, `test_keys_cli.sh`; skipped without
EPDB's `epdb_auth_tool`), and the windows' start checks without a display
(`tests/test_gui_start.sh`, skipped when the windows were not built). The one network test (a live Alpaca poll)
runs only when the Alpaca keys are in the environment; otherwise it prints `skipped`. More in
[developer.md](developer.md#testing).

## GNOME menu entries

`automate/ooa_desktop_files.sh` writes menu entries and the icon for the launcher and the windows, for the current
user only, all named `ooa_*` (nothing of OSA's is touched):

    automate/ooa_desktop_files.sh             # dry run: print what it would write
    automate/ooa_desktop_files.sh --install   # write ~/.local/share/applications/ooa_*.desktop and the OOA icon (ooa.svg + 16-256 px PNGs)
    automate/ooa_desktop_files.sh --remove    # remove them

Run it again after moving the repository; the entries point at `$OOA_REPO` (default the checkout the script is in).

## Folders it uses

| Folder | What |
|---|---|
| `$OOA_DATA` (default `~/ooa_data`) | demo data, live recordings and journals, the cores, the shared feed, logs ([operations.md](operations.md#data-locations)) |
| `~/.config/ooa/` | the launcher's config (`ooa_prod_launcher.cfg`), the live traders' config (`traders.json`), `ooa.env` (settings only), `keys/` (OOA's encrypted key store, mode 700; [keys.md](keys.md)) |
| `~/.cache/ooa_prod_launcher/` | the output of apps started from the launcher |
