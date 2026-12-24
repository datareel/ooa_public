# ooa_public: Open Options Analysis, the Python development version

<img src="docs/images/ooa_icon/ooa-icon.svg" alt="OOA" width="96" height="96">

ooa_public is the Python development version of OOA (Open Options Analysis), an options research and virtual
trading system. The production version is ooa_prod, in C++17 on DataReel 7.5.2. Development is done here in Python,
which is quicker to change and needs no compile; finished code is ported to C++ in ooa_prod and proven against the
Python first. The same split as OSA's osa_public and osa_prod. Every order is virtual: no order reaches a broker.
Research from public market data, not financial advice.

| | |
|---|---|
| Version | 2026.001-beta2 (12/24/2026; [changes](docs/changelog.md)) |
| Status | every ooa_prod module has its Python twin, at ooa_prod 4920a49, each held to ooa_prod by a parity gate |
| Language | Python 3 (Tk windows) |
| Production version | ooa_prod (C++), offline copy in [ooa_prod/](ooa_prod/README_ooa_prod.md) |
| Reads / Writes | reads `~/ooa_data` (never writes it); writes `~/ooa_public_data` |
| Branch | `master` |

## Documentation

AI agents (and people who work with one): start with [AGENTS.md](AGENTS.md); the task guides for builds, setup,
data connections and the AI trader backends are in [ooa_prod/docs/ai/](ooa_prod/docs/ai/README.md), indexed by
[llms.txt](llms.txt) and gathered in [llms-full.txt](llms-full.txt).

[docs/README.md](docs/README.md) is the index of the full set. [docs/DEVELOPMENT_MODEL.md](docs/DEVELOPMENT_MODEL.md)
explains the split, the port order and the parity gate.

## Directories

| Directory | What it is for |
|---|---|
| automate/ | the scripts: the staging sync, the doc link check, and `tests/` (unit tests, parity gates) |
| bash/ | environment setup and small helpers |
| bin/ | reserved (empty) |
| cpp/ | C++ helpers the Python needs (none yet; the production C++ is in ooa_prod/) |
| data/ | templates and samples, no live data |
| docs/ | the full OOA documentation set |
| ooa_prod/ | the offline PROD staging copy of ooa_prod (nothing runs from it) |
| python/ | the Python development version, package `ooa` |

## Keeping the PROD copy up to date

    automate/ooa_prod_staging_sync.sh          # dry run
    automate/ooa_prod_staging_sync.sh --run    # replace ooa_prod/ and stage it; commit by hand
    automate/tests/run_ooa_prod_staging_sync_tests.sh
    automate/public_release_check.sh           # before anything is published: no private names, keys or binaries
    python3 automate/ooa_doc_links.py

## License

Copyright (C) 2026 DataReel Software Development. OOA is free software under the GNU General Public License version 3
or (at your option) any later version ([LICENSE](LICENSE)), with the additional terms in [NOTICE](NOTICE): not
financial advice, keep the notices, mark modified versions, and no rights to the names and logos. DataReel 7.5.2
(vendored in the ooa_prod/ copy) is LGPL v3 or later ([COPYING.LESSER](COPYING.LESSER)); the other components are
listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). Each source file carries the GPL header with
`SPDX-License-Identifier: GPL-3.0-or-later` (vendored `3plibs/` files keep their own). Every OOA window has
Help > Legal Notices (NOTICE) and Help > About OOA.

This repository, including its ooa_prod/ folder (the cleaned copy of the OOA production source), is the official
OOA source distribution, and only the source code in it is open source under the GPL. Provider data, model core
rules and settings, derived algorithmic code that is not in the distribution, database content, reports and keys
are not part of it and stay private to DataReel Software Development; the data, rules and trading methods any other
user or entity creates with the code stay private to them (see "Scope of this license" in [NOTICE](NOTICE)).

OOA is released as source code only: no binaries are distributed.
