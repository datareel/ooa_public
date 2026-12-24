# ooa_prod: Open Options Analysis

<img src="docs/images/ooa_icon/ooa-icon.svg" alt="OOA" width="96" height="96">

Open Options Analysis (OOA) is a C++17 options research and virtual trading system built on DataReel 7.5.2: option
pricing, replay and live (Alpaca OPRA) market data, virtual orders with realistic fills, cash and Reg T margin
accounts, a JSONL journal with restart recovery, C++ windows with an app launcher in osa_prod's style, and model
cores: AI options traders in the style of OSA's AI trader cores and fixed-rules cores with no AI. Every order is virtual; no order reaches a broker. Research from
public market data, not financial advice.

    cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release && cmake --build cpp/build -j4
    ctest --test-dir cpp/build --output-on-failure
    automate/ooa_engine.sh demo        # an engine on synthetic quotes, API on 127.0.0.1:8787
    automate/ooa_launcher.sh           # the windows
    automate/ooa_ai_traders.sh demo    # the AI traders on the demo quotes


## Documentation

AI agents (and people who work with one): start with [AGENTS.md](AGENTS.md) and the task guides in
[docs/ai/](docs/ai/README.md) for builds, setup, data connections and the AI trader backends; [llms.txt](llms.txt)
is the index and [llms-full.txt](llms-full.txt) has AGENTS.md and those guides in one file.

ooa_prod's [docs/](docs/README.md) hold the essentials to build, run and maintain it: start with
[docs/install.md](docs/install.md) and [docs/quickstart.md](docs/quickstart.md); every command is in
[docs/cli.md](docs/cli.md). The full set (overview, architecture, models, AI traders, windows, API) is in
ooa_public `docs/`, with the Python development version ([docs/DEVELOPMENT_MODEL.md](docs/DEVELOPMENT_MODEL.md)).

| Folder | What it is for |
|---|---|
| cpp/ | the C++ engine, windows, tests and the vendored libraries ([cpp/README.md](cpp/README.md)) |
| automate/ | the engine, launcher, cores, process manager, website publish, AI traders and GNOME entry scripts, example configs ([automate/README.md](automate/README.md)) |
| docs/ | the build, run and maintain essentials (the full set is in ooa_public) |
| data/samples/ | a fee schedule and OCC symbol samples |
| python/ooa_oi/ | open interest from Yahoo (optional) |
| site/ | PRIVATE: ooa_prod's own code, examples and docs; never copied into ooa_public or its ooa_prod/ copy |

## License

Copyright (C) 2026 DataReel Software Development. OOA is free software under the GNU General Public License version 3
or (at your option) any later version ([LICENSE](LICENSE)), with the additional terms in [NOTICE](NOTICE): not
financial advice, keep the notices, mark modified versions, and no rights to the names and logos. The vendored
DataReel 7.5.2 is LGPL v3 or later ([COPYING.LESSER](COPYING.LESSER)); the other components are listed in
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). Each source file carries the GPL header with
`SPDX-License-Identifier: GPL-3.0-or-later` (vendored `3plibs/` files keep their own). Every OOA window has
Help > Legal Notices (NOTICE) and Help > About OOA.

Only the source code in the official ocacore source distribution is open source under the GPL. Provider data, model
core rules and settings, derived algorithmic code that is not in the distribution, database content, reports and
keys are not part of it and stay private to DataReel Software Development; the data, rules and trading methods any
other user or entity creates with the code stay private to them (see "Scope of this license" in [NOTICE](NOTICE)).

OOA is released as source code only: no binaries are distributed. The programs are built from source on
each node's own build host.
