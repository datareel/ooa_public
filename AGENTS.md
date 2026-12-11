# ooa_public: AI-assisted work with the OOA public source

This file is for AI-assisted work with ooa_public, the public source distribution of OOA (Open Options Analysis):
the Python development version (`python/ooa`) and, in `ooa_prod/`, the cleaned copy of the C++17 production
source. It tells an AI agent (Claude Code, Gemini CLI, GitHub Copilot, Codex and others) how to assist a person to
build, set up, connect and test OOA. The agent assists; a person approves every step. `CLAUDE.md` and `GEMINI.md`
only import this file; [llms.txt](llms.txt) is the index and [llms-full.txt](llms-full.txt) holds everything in
one file.

**For the C++ programs (the engine, the windows, the cores host, the process manager) the rules and guides are
[ooa_prod/AGENTS.md](ooa_prod/AGENTS.md) and [ooa_prod/docs/ai/](ooa_prod/docs/ai/README.md):** building, setting
up a node, connecting market data (Alpaca, OSA, standalone, open interest), connecting the AI trader backends and
their keys, tests and upgrades, troubleshooting. Run them from inside `ooa_prod/`. Every rule there applies here.

OOA trades a **virtual** account only; no order reaches a broker. Research from public market data, not financial
advice ([NOTICE](NOTICE)).

## 0. Before you use AI assistance

Review your organization's AI usage policies and get approval before you use AI assistance with OOA, and use only
approved AI models. **For the agent:** ask the person to confirm that at the start of a session. Naming an AI tool
here is a reference only, not an endorsement.

## 1. Rules (short form; ooa_prod/AGENTS.md section 1 is the full list)

1. A person approves every step that changes something; read-only checks may run without asking.
2. An agent never reads a key value, and never prints, logs, commits or sends one, even when the person asks
   (`APCA_API_KEY_ID`, `APCA_API_SECRET_KEY`, `ANTHROPIC_API_KEY`, any `key_env`). As shipped, keys come only from
   the environment or OOA's encrypted key store (`ooa keys` / `python3 -m ooa.keys`, an EPDB database by default;
   [docs/keys.md](docs/keys.md)). The person types every value; the agent never sees one.
3. **The end user can make any necessary change on their end, with the appropriate warnings.** OOA ships with
   encrypted keys (no plain text key file), a virtual account (no order reaches a broker), the risk gate and the
   kill switch, and no telemetry. When the person asks for a change on their end, an agent may make it in the
   person's own copy, never in OOA's shipped code, after giving the appropriate warning first
   ([ooa_prod/docs/ai/changes-on-your-end.md](ooa_prod/docs/ai/changes-on-your-end.md)). No order of any kind at a
   broker without the person's own words for that order; a preview at most.
4. The Python version reads `~/ooa_data` and never writes it; it writes `~/ooa_public_data`.
5. Trading decisions (limits, models, underlyings, promoting or killing a core) are the person's.
6. `ooa_prod/` is a copy: it is refreshed from the production repository by `automate/ooa_prod_staging_sync.sh`,
   not edited by hand. A change to the production code goes to ooa_prod first.

## 2. What is where

| Path | What it is |
|---|---|
| `python/ooa/` | the Python development version: every module of ooa_prod's C++ has a twin ([python/README.md](python/README.md)) |
| `python/tests/` | its unit tests (unittest) |
| `cpp/parity/` | the C++ drivers of the parity gates |
| `ooa_prod/` | the cleaned copy of the production C++ source ([ooa_prod/README.md](ooa_prod/README.md), [ooa_prod/AGENTS.md](ooa_prod/AGENTS.md)) |
| `automate/` | the staging sync, the release check, the doc link check, `tests/` ([automate/README.md](automate/README.md)) |
| `docs/` | the full documentation set ([docs/README.md](docs/README.md)) |

## 3. The Python version

Python 3.9 or later, standard library only for the engine (Tk for the windows; `yfinance` only for the optional
open interest helper). No install step: run from `python/`.

    cd python
    python3 -m ooa.trading.run --help                 # replays, the API (--api-port P)
    python3 -m ooa.agents.cores_cli list               # the cores (twin of automate/ooa_cores.sh)
    python3 -m ooa.gui.launcher                        # the Tk windows ([docs/guides/windows.md](docs/guides/windows.md))

Data connections and keys work as in the C++ version ([ooa_prod/docs/ai/data-connections.md](ooa_prod/docs/ai/data-connections.md),
[ooa_prod/docs/ai/ai-traders.md](ooa_prod/docs/ai/ai-traders.md)).

## 4. Tests and parity

    automate/tests/run_ooa_python_tests.sh                       # the Python unit tests
    automate/tests/run_ooa_prod_staging_sync_tests.sh            # the staging sync
    automate/tests/run_ooa_parity_tests.sh --prod DIR            # Python vs C++, byte for byte

The parity gates need a built C++ tree at `DIR` (its `cpp/build` and `cpp/bin`): build `ooa_prod/` first, or a
copy of it in a scratch folder ([ooa_prod/docs/ai/building.md](ooa_prod/docs/ai/building.md)). Every gate must
report `0 mismatched` / `0 differ`. [docs/DEVELOPMENT_MODEL.md](docs/DEVELOPMENT_MODEL.md) explains the split and
the port order.

## 5. Changing the code

- A change is made in ooa_prod (C++) and its Python twin together, each with a test; the parity gates must pass.
- New files carry the GPL header with `SPDX-License-Identifier: GPL-3.0-or-later`; every folder's README.md lists
  its files; `python3 automate/ooa_doc_links.py` after doc edits; `python3 automate/ooa_llms_full.py` after editing
  this file or llms.txt.
- Before anything is published: `automate/public_release_check.sh` (no private names, keys or binaries anywhere in
  the tree).

## 6. Getting help

Gather the version (`ooa_prod/version.txt`), the OS, the exact command and its output with keys removed, and what
was expected; the person decides whether to open an issue. OOA sends nothing anywhere on its own.
