# The OOA development model: Python for development, C++ for production

OOA follows OSA's split (osa_prod `docs/DEVELOPMENT_MODEL.md`). Development work is done in Python, which is quicker
to change and needs no compile. The finished code is ported to C++ for production, where it runs faster and reads
and writes its files directly.

## The two repos

| Repo | What it holds | Language | Where it runs |
|---|---|---|---|
| ooa_public | the development version: every model, rule and tool as Python, the reference each production program is checked against, and the full documentation set | Python (Tk windows) | dev runs, studies, replays and tests, on its own data root |
| ooa_prod (this repo) | the production version: the finished, tested programs | C++17 on DataReel 7.5.2 (wxWidgets windows) | the engine, the AI trader cores and the windows |

ooa_public keeps an offline copy of this repo in `ooa_public/ooa_prod/`, refreshed by its
`automate/ooa_prod_staging_sync.sh`. Nothing runs from that copy. Both repos are on the project's private git server,
with a private GitHub backup.

OOA was built in C++ first (phases 0-7, 11/27/2026) and ooa_public ported that C++ to Python one module at a time,
each one proven against the C++; that port was finished on 12/04/2026. The plan from there is the OSA way: Python
first, then C++. Urgent production changes (12/08 to 12/23/2026) still went into the C++ first and are ported to the
Python twin afterwards; the parity gates say when the two match again.

## From development to production

1. **Develop and test in Python** (ooa_public), on replays and recorded data, in ooa_public's own data root.
2. **Port it to C++** (ooa_prod), keeping the same logic, file formats and outputs.
3. **Prove the port against the Python** on the same recorded data (the parity gate): byte-equal outputs where both
   sides do the same arithmetic (journal lines, ledgers, fills, account files), and within a stated tolerance where
   floating point order differs (prices, Greeks, implied volatility). The gates are ooa_public's
   `automate/tests/run_ooa_parity_tests.sh`, run against this repo's built `cpp/bin/ooa`.
4. **Install it** in ooa_prod: build on the workstation, test (`ctest --test-dir cpp/build`), merge to master.
5. **Keep the Python** in ooa_public as the development version and the reference for the next change.

## Development data

ooa_public reads production's data (`~/ooa_data`) and never writes it. Its own runs use `~/ooa_public_data`, which is
never replicated. Every order on either side is virtual.

## Documentation

| Where | What |
|---|---|
| ooa_prod `docs/` (here) | the essentials to build, run and maintain the production programs: install, quickstart, operations, the CLI, cores, configuration, the changelog |
| ooa_public `docs/` | the full set: overview, architecture, the models, the AI traders, the windows, the API, the journal and data formats, development, limitations and the glossary, plus copies of the essentials |

A change to an essential doc is made here and copied to ooa_public `docs/` in the same change.
