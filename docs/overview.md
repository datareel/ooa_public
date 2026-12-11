# Overview

Open Options Analysis (OOA) is a C++17 options research and virtual trading system built on DataReel 7.5.2. It prices
options, replays recorded or synthetic quotes, follows live Alpaca OPRA quotes, and trades a virtual account: by
hand from the C++ windows or the command line, through C++ strategies, or through AI traders. No order ever reaches a
broker.

This is rules-based research from public market data. It is not financial advice.

## What it does

| Area | What OOA has | Where |
|---|---|---|
| Pricing | Black-Scholes-Merton with Greeks, American binomial trees (CRR, Leisen-Reimer, cash dividends), implied volatility, expiry cutoffs in Eastern time | [models.md](models.md) |
| Market data | CSV replay, a seeded synthetic generator, the DataReel chain store, live Alpaca OPRA snapshots, an open interest import | [reference/data_formats.md](reference/data_formats.md) |
| Orders | single leg and multi-leg (all or none), market, limit, stop, stop limit, DAY and GTC; buy at the ask, sell at the bid | [models.md](models.md#7-fill-model) |
| Accounts | cash accounts (cash secured puts, covered calls) and Reg T strategy-based margin accounts | [models.md](models.md) |
| Books | a double-entry ledger with FIFO lots, expiry, exercise, assignment, cash settlement, early assignment | [models.md](models.md) |
| Records | a JSONL journal of every order, fill and lifecycle event (OSA's ledger shape), restart recovery from it | [reference/journal.md](reference/journal.md) |
| Analysis | vol surface, Greek P&L attribution, what-if grids, payoff at expiry | [guides/windows.md](guides/windows.md) |
| Interfaces | the `ooa` command line, a local HTTP JSON API, C++ wxWidgets windows with an app launcher, a web page | [cli.md](cli.md), [reference/api.md](reference/api.md) |
| AI traders | strategies that ask a model (stub, Claude Code, an agent CLI, the Anthropic API) for options plans, each with its own account, risk gate, decision records and scoreboard | [ai_traders.md](ai_traders.md) |

## Virtual only

OOA trades a virtual account in every mode, replay and live. Live mode reads Alpaca market data (OPRA option
snapshots and the stock's latest trade); it has no order routing code. Fills are simulated from the quote: a buy
fills at the ask, a sell at the bid, never at the mid, capped by the displayed size, plus fees. The simulation
favours realism over flattering results.

## How it relates to OSA

OOA follows Open Stock Analysis (OSA) and copies from it rather than linking to it:

| OSA (osa_prod) | OOA (ooa_prod) |
|---|---|
| DataReel 7.4 vendored in cpp/3plibs | DataReel 7.5.2 vendored in cpp/3plibs (release tag 7.5.2) |
| the ledger JSONL shape (`{"time", "event", ...}`) | the same shape for the OOA journal |
| `python/osa_options/options_flow.py` reads (call/put volume, ratio, tags, near expiry) | `options_read()` in cpp/src/trading/strategy.cpp |
| C++ wxWidgets windows, `cpp/osamon` helpers, `cpp/osa_launcher` | the same toolkit; `view_common` and the launcher copied into cpp/src/gui |
| AI trader cores (`cpp/osa_trader/agent*.h`, prompts, KILL file, cost cap, scoreboard) | AI options traders in cpp/src/agents |
| `automate/osa_desktop_files.sh` | `automate/ooa_desktop_files.sh` |

OOA has its own repository, data folder (`$OOA_DATA`, default `~/ooa_data`) and configuration
(`~/.config/ooa`). Nothing in OOA writes to OSA's files. It reads two things from OSA, both read-only: the Alpaca
keys and, for AI cores, their model keys from the environment (an encrypted secrets store such as OSA's
`drsecrets.sh`) or from OOA's own encrypted key store, `ooa keys` (an EPDB database by default, with password, key
file, RSA, smart card, command or KMS / vault unlock; [keys.md](keys.md)). No plain text key file is read.

The starting point was the handoff note `~/git/claude_code_docs/OOA_OPTIONS_HANDOFF_20261126.md`.

## Where to go next

- [install.md](install.md): build it
- [quickstart.md](quickstart.md): a demo engine, the launcher, a first trade, the AI traders demo
- [architecture.md](architecture.md): how the parts fit
