# docs

<img src="images/ooa_icon/ooa-icon.svg" alt="OOA" width="96" height="96">

The full OOA (Open Options Analysis) documentation set: what it is, how to build and run it, every command, window,
file and endpoint, the models and rules, the AI traders, operations and development. ooa_prod's own `docs/` keeps
only the build / run / maintain essentials ([DEVELOPMENT_MODEL.md](DEVELOPMENT_MODEL.md)). Written from ooa_prod's
code, configs, scripts and tests; command outputs are copies of real runs. Commands and `cpp/` paths in these pages
are ooa_prod's (here under [../ooa_prod](../ooa_prod/README_ooa_prod.md)).

| | |
|---|---|
| Status | complete for phases 0-7 and model cores; moved here from ooa_prod 12/02/2026 |
| Start with | [overview.md](overview.md), then [quickstart.md](quickstart.md) |

## Start here

| File | What it is for |
|---|---|
| [overview.md](overview.md) | what OOA is, the virtual-only stance, how it relates to OSA, the feature list |
| [install.md](install.md) | requirements, build, tests, GNOME menu entries |
| [quickstart.md](quickstart.md) | a demo engine, the launcher, a first manual trade, the AI traders demo |
| [DEVELOPMENT_MODEL.md](DEVELOPMENT_MODEL.md) | Python (ooa_public, development) / C++ (ooa_prod, production), the port order, the parity gate, where the docs live |
| [architecture.md](architecture.md) | the layers, the event queue and clock, data flow, threads, the source layout |

## Guides

| File | What it is for |
|---|---|
| [cli.md](cli.md) | every `ooa` command and option, with real output |
| [guides/windows.md](guides/windows.md) | the launcher and each window (Manual Trader, Portfolio, Vol Surface, AI Traders) and the web page |
| [guides/manual_trading.md](guides/manual_trading.md) | single options, spreads and combos, preview, modify / cancel, closing |
| [core_settings.md](core_settings.md) | the 12/14/2026 loss fix settings of a core: what each does, its legacy value, how to revert |
| [website.md](website.md) | the production core posts its trades and results to https://ocacore.com/options/ |
| [manager.md](manager.md) | the process manager: runs the cores host on market days (cron ensure, DRCM gate) |
| [shared_options_feed.md](shared_options_feed.md) | the one live options fetcher: OOA writes every poll and the unusual options activity OSA reads; request files |
| [cores.md](cores.md) | model cores: several cores (AI or fixed rules) in one host, added / removed / edited / promoted with no restarts |
| [ai_traders.md](ai_traders.md) | the AI options traders: runs, backends, the traders config, the risk gate, decision records, scoreboard, kill switch, cost cap, enabling the Claude trader |
| [keys.md](keys.md) | OOA's encrypted key store: EPDB by default, password / key file / RSA / smart card / command / KMS or vault unlock; no plain text or live keys |
| [operations.md](operations.md) | the scripts, live mode with Alpaca, restart recovery, data and log locations, troubleshooting |

## Reference

| File | What it is for |
|---|---|
| [models.md](models.md) | pricing (BSM, binomial, IV), time to expiry and settlement, the vol surface, the fill model, accounts and Reg T margin, the ledger, expiry and assignment, marks, P&L and attribution, the flow read |
| [reference/api.md](reference/api.md) | the local HTTP JSON API: every endpoint with requests and responses |
| [reference/journal.md](reference/journal.md) | the journal's events and fields, decision records, the AI traders' files |
| [reference/config.md](reference/config.md) | environment variables, the fee schedule, session settings, the launcher config |
| [reference/data_formats.md](reference/data_formats.md) | quotes CSV, orders scripts, open interest JSON, samples, OCC symbols, the DataReel chain store |

## Development and more

| File | What it is for |
|---|---|
| [developer.md](developer.md) | conventions, testing, adding a data source / strategy / AI trader / window, headless window checks, pitfalls |
| [limitations.md](limitations.md) | approximations, what is not built, what was not ported from OSA, ideas |
| [glossary.md](glossary.md) | the terms used here |
| [changelog.md](changelog.md) | phases 0-7 with their branches, commits and notes |

## Folders

| Folder | What it is for |
|---|---|
| guides/ | how-to guides for the windows and manual trading |
| reference/ | formats, configuration and the API |
| images/ | screenshots of the windows (headless captures against the demo engine) and ooa_icon/, the OOA logo set every document, GUI and package uses (site style icons, 12/08/2026) |
