# The OOA development model: Python for development, C++ for production

OOA follows OSA's split (osa_public `docs/DEVELOPMENT_MODEL.md`): development work is done in Python because it is
quicker to write and needs no compile; finished code is ported to C++ for faster run times and file I/O in
production. This page describes the split from ooa_public's side. ooa_prod has the matching page, in
[ooa_prod/docs/DEVELOPMENT_MODEL.md](../ooa_prod/docs/DEVELOPMENT_MODEL.md).

## The repos

| Repo | What it holds | Language |
|---|---|---|
| ooa_public (this repo) | the development version: every model, rule and tool as Python, the reference each production program is checked against, and the full documentation set | Python, Tk windows |
| ooa_prod | the production version: the finished, tested programs the engine, AI trader cores and windows run from | C++17 on DataReel 7.5.2, wxWidgets windows |

The `ooa_prod/` folder in this repo is an offline source copy of ooa_prod, kept for backups and staging and refreshed
with `automate/ooa_prod_staging_sync.sh` (a dry run unless `--run`; private names replaced, binaries refused, staged
but never committed by the script). Nothing runs from it. Both repos live on the project's private git server, with a private
GitHub backup the owner pushes by hand.

## What is where in ooa_public

| Folder | What it holds |
|---|---|
| `python/` | the development version, package `ooa` (every module ported, see below), and its unit tests |
| `automate/` | the scripts that run the dev version, the staging sync, and `tests/` (the parity gates and script tests) |
| `bash/` | environment setup and small helpers |
| `cpp/` | C++ the Python needs: `parity/`, the C++ sides of the parity gates; the production C++ is in `ooa_prod/` |
| `data/` | templates and samples; no live data |
| `docs/` | the full documentation set |
| `ooa_prod/` | the offline copy of the C++ production code |

## Porting the C++ to Python first

OOA was built in C++ first (phases 0-7 and model cores, 11/27-12/02/2026). So ooa_public started by porting that C++
to Python, one module at a time, each proven against the C++ before the next. The port was finished on 12/04/2026:

| Step | Python module | From ooa_prod | Status |
|---|---|---|---|
| 1 | `ooa.pricing` | BSM and Greeks, American binomial, implied vol (`cpp/src/pricing`) | ported 12/02/2026, parity byte-equal (expiry cutoff and vol surface move to step 2) |
| 2 | `ooa.core` | OCC symbols, contracts, the market calendar, the clock and event queue (`cpp/src/core`), then pricing's expiry cutoff and vol surface | ported 12/03-04/2026: core parity byte-equal (10,302 cases); expiry cutoff, years to expiry, dividend schedule and vol surface byte-equal (870 cases) |
| 3 | `ooa.store`, `ooa.marketdata` | the chain store and data formats, quote CSV and replay sources | `ooa.marketdata` ported 12/04/2026 (records, CSV, replay sources, synthetic generator, Alpaca snapshot parsing, open interest), parity byte-equal (1,435 cases); `ooa.store` (SQLite, the same records, orders and queries as ooa_prod's DataReel store) parity byte-equal (120 stores, 21,333 records answered) |
| 4 | `ooa.trading` | orders, fills at the ask (buys) and the bid (sells), never the mid; stops, combos, expiry and assignment | 4a `ooa.portfolio` (ledger: double entry, FIFO lots; Reg T strategy-based margin) ported 12/04/2026, parity byte-equal (1,000 cases); 4b `ooa.trading.orders` (orders, the fill simulator, combos, stops, the liquidity floor, fees) parity byte-equal (6,600 cases); 4c `ooa.trading.session` + `python3 -m ooa.trading.run` (ooa_prod's `ooa run`): 400 replays with byte-identical journals (12,562 lines). Preview, replace, Greeks, model book and live mode come with step 5 |
| 5 | `ooa.portfolio`, `ooa.trading` | analytics, restart recovery, reports; then preview / replace, Greeks, the model book, strategies | 5a `ooa.portfolio.analytics` (model value, Greek attribution, what-if), `ooa.trading.recovery` and `ooa.trading.report` ported 12/04/2026: analytics parity byte-equal (3,400 cases, 22,131 numbers), `ooa recover` / `ooa report` byte-identical on 2,472 journals as written and damaged; 5b the strategy hook and flow strategy (`--strategy flow`), the ticket payoff, and the session's preview, replace, model book, Greeks, submit / cancel now, snapshot now and restore, 12/04/2026: session journals with the strategy and the session helpers gate (probes in the hook and between partial runs, restarts from cut journals) byte-identical |
| 6 | `ooa.replay` | the EOD replay end to end, writing the same journal | done as `ooa.trading.run` and `ooa.agents` in steps 4c to 5d |
| 7 | `ooa.agents` | the AI traders, risk gate, decision records, scoreboard and model cores | 5c (12/04/2026): model backends, the AI trader and risk gate, AI policy, scoreboard, replays, `python3 -m ooa.agents.traders`: trader folders byte-identical with ooa_prod's `ooa traders run`; 5d: the model cores (registry, replay host, `python3 -m ooa.agents.cores_cli`) and the website / admin exports byte-identical; live polling in the host comes with step 8 |
| 8 | `ooa.api`, Tk windows | the local API and Tk versions of the windows, as osa_public has them | 6a `ooa.api.http_api` ported 12/04/2026: 1,417 requests on 40 served replays byte-identical with ooa_prod's API; 6b the live poller, unusual activity, quote recorder and live cores host (60 live-data scenarios identical); 6c the Tk windows (`ooa.gui`), checked by `--dump` against both engines and by snapshots beside the C++ windows. The port is complete |

The twin was brought up to ooa_prod 4920a49 on 12/24/2026 (early closes, fresh quotes, the loss fix settings, cores and
host settings without a restart, premium budgets, the far chain, the recovery fix): [changelog.md](changelog.md).

After the port, new work goes the OSA way: Python first, then C++.

## The parity gate

Each Python module is checked against ooa_prod's built `cpp/bin/ooa` on the same inputs (the golden fixtures and
recorded quotes), with `automate/tests/run_ooa_parity_tests.sh`:

- byte-equal where both sides do the same arithmetic: journal lines, ledgers, fills, account files;
- within a stated tolerance where floating point order differs: prices, Greeks, implied volatility (1e-12 relative
  for BSM, 1e-10 for the tree Greeks and IVs; statuses, iteration counts and the Brent flag must be equal).

The C++ side is a small driver in `cpp/parity/` compiled against ooa_prod's own sources with ooa_prod's floating
point flags (`-ffp-contract=off`); the Python side is `python/ooa/parity/`. The core gate (12/03/2026,
`core_cases.py`, `cpp/parity/ooa_core_parity.cpp`) runs 10,302 cases of OCC parsing and formatting, symbol order,
contract defaults, civil dates, weekdays, Eastern time and DST edges 2007-2040, time and date parsing, the event
queue's order and floor, and the replay clock: every answer is text or an integer, all byte-equal. The surface gate
(12/04/2026, `surface_cases.py`, `cpp/parity/ooa_surface_parity.cpp`) runs 870 cases of expiry cutoffs (AM and PM
roots), years to expiry, dividend schedules and vol surfaces built from skewed BSM chains (one-sided quotes, some
with calendar arbitrage): smiles, interpolated IVs and calendar_check() text, all byte-equal. The market data
gate (12/04/2026, `marketdata_cases.py`, `cpp/parity/ooa_marketdata_parity.cpp`, linked with ooa_prod's built
`libdatareel.a` for alpaca.cpp) runs 1,435 cases: money text and parsing, CSV records (errors included), the
SplitMix64 generator and its normal draws, 40 synthetic markets (7,727 records), Alpaca option and stock snapshot
bodies (odd values, bad JSON), aggressor sides, strike windows and open interest imports, all byte-equal. The
store gate (`store_cases.py`, `cpp/parity/ooa_store_parity.cpp`) fills 120 stores on both sides (ooa_prod's DataReel
gxDatabase + gxBtree, ooa.store's SQLite) and asks quote_at, underlying_at, chain_at (roots like AAPL vs AAPL1),
range, time_span and count, with reopens and later puts: every answer byte-equal. The portfolio gate
(`portfolio_cases.py`, `cpp/parity/ooa_portfolio_parity.cpp`) runs 400 ledgers (deposits, fees, trades that open,
close and flip FIFO lots: results, balances, lots and check()) and 600 margin books (spreads, condors, straddles,
naked and covered calls, index roots, stock long and short): byte-equal. The orders gate (`orders_cases.py`,
`cpp/parity/ooa_orders_parity.cpp`) runs 6,600 cases of single-leg fills (market, limit, stops, slippage, size caps,
zero bids), all-or-none combos, stop triggers, liquidity floors and fees: byte-equal, refusal texts included. The
session gate (`session_cases.py`) runs ooa_prod's own `cpp/bin/ooa run` and `ooa.trading.run` on 400 generated
scenarios (synthetic markets, cash and margin accounts, single-leg and combo orders of every type, DAY / GTC / bad
TIFs, slippage, liquidity floors, fee files, early assignment with dividends) and compares the journals as files:
all 400 byte-identical, covering fills, rejections, stops, DAY expiry, exercise, assignment, early assignment, cash
and margin buying power, margin calls and end-of-day snapshots. `ooa.core.json_writer` matches std::to_chars. The first gate,
pricing, ran 1533 cases
on 12/02/2026 with every one of 8547 numbers byte-equal. The gate's result goes in each commit message.

## Development data

ooa_public reads production's data (`~/ooa_data`) and never writes it. Its own runs use `~/ooa_public_data`, which is
never replicated. Every order on either side is virtual: no order reaches a broker.

## Documentation

The full set lives here in `docs/`. ooa_prod `docs/` keeps only the essentials to build, run and maintain the
production programs (install, quickstart, operations, the CLI, cores, configuration, the changelog). A change to one
of those is made in ooa_prod and copied here in the same change. Commands such as `automate/ooa_engine.sh` and paths
such as `cpp/src/...` in these guides are ooa_prod's (in this repo, under `ooa_prod/`).
