# python

The Python development version of OOA, package `ooa`. It was ported from ooa_prod's C++ one module at a time (finished 12/04/2026), each
checked against the C++ by the parity gate (`automate/tests/run_ooa_parity_tests.sh`). See
[../docs/DEVELOPMENT_MODEL.md](../docs/DEVELOPMENT_MODEL.md).

| Folder | What it is for (twin of ooa_prod's `cpp/src/...`) |
|---|---|
| ooa/core/ | OCC symbols, contracts, calendar and Eastern time, clock, event queue, money (`core`) |
| ooa/pricing/ | BSM and Greeks, binomial trees, implied vol, inputs, the vol surface (`pricing`) |
| ooa/marketdata/ | records and CSV, replay sources, the synthetic generator, Alpaca snapshot parsing and the live poller, open interest (`marketdata`) |
| ooa/store/ | the chain store (SQLite with ooa_prod's record layout; ooa_prod uses DataReel) (`store`) |
| ooa/portfolio/ | the ledger, Reg T margin, analytics (`portfolio`) |
| ooa/trading/ | the session, orders and fills, journal, recovery, reports, strategies (`trading`) |
| ooa/agents/ | AI traders, model backends, the risk gate, cores and their host, the scoreboard, OSA signals, the site export (`agents`) |
| ooa/api/ | the local HTTP JSON API (`api`) |
| ooa/keys/ | the encrypted key store and its unlock methods, `python3 -m ooa.keys` (`keys`, `api/keys_cmd`) |
| ooa/gui/ | the Tk windows: launcher, manual trader, portfolio, vol surface, AI traders (`gui`) |
| ooa/parity/ | the Python side of the parity gates: case generators and checkers |
| tests/ | unit tests (unittest), the C++ tests' cases ported |

Every module is ported (12/04/2026; at ooa_prod 4920a49 since 12/24/2026) and held to ooa_prod by its parity gate (byte-equal results).

    automate/tests/run_ooa_python_tests.sh
    automate/tests/run_ooa_parity_tests.sh
