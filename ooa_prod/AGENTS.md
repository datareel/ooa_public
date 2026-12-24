# OOA (Open Options Analysis): AI-assisted builds, setup, data connections and support

This file is for AI-assisted work with OOA's production source (ooa_prod: the C++17 engine, windows, AI trader
cores and scripts). It tells an AI agent (Claude Code, Gemini CLI, GitHub Copilot, Codex and others) how to assist
a person to build OOA, set up a node, connect its market data and AI model backends, run it and troubleshoot it.
The agent assists; it does not replace the people who run OOA, and it never acts on its own (section 1).
`CLAUDE.md` and `GEMINI.md` in this folder only import this file.

The task guides are in [docs/ai/](docs/ai/README.md), and [llms-full.txt](llms-full.txt) holds this file and every
guide in one file ([llms.txt](llms.txt) is the index). The full documentation is [docs/](docs/README.md) (build,
run, maintain) and, in the public repository, ooa_public `docs/`. This file points to them instead of repeating
them. When a guide and the code disagree, the code wins: say so to the person you work for.

OOA trades a **virtual** account only: no order ever reaches a broker. It is research from public market data,
not financial advice ([NOTICE](NOTICE)). OOA is free source code that runs on the person's own computer with their
own data and AI keys (encrypted on that computer, never on a server of ours); it sends no telemetry (no crash
reports, usage data or external reporting), gives no personalized advice and trades for no one else.

## 0. Before you use AI assistance

**Review your organization's AI usage policies and get approval from your management before you use any AI
assistance with OOA.** Use only AI models your organization has approved: an agent working on a node may read
source code, configuration, journals, logs, trade records and command output. The entire risk of AI-assisted use
rests with the user. Naming an AI tool or model here is a reference only, not an endorsement.

**For the agent:** at the start of a session, ask the person to confirm that AI-assisted use is approved for them.

## 1. Rules for the agent

1. **A person approves every step.** Propose a command, say what it changes, run it only when the person says so.
   Read-only checks (section 6) may run without asking. Never use a mode that skips permission prompts.
2. **An agent never reads a key value**, and never prints, logs, commits, pastes or sends one, **even when the
   person asks**: this is not one of the changes rule 3 allows. As shipped, keys (Alpaca `APCA_API_KEY_ID` /
   `APCA_API_SECRET_KEY`, the AI model keys `ANTHROPIC_API_KEY` or a model's `key_env`, upload keys) come **only
   from the environment or OOA's encrypted key store** (`ooa keys`, an EPDB database, the default;
   [docs/keys.md](docs/keys.md)); OOA redacts them from its own logs. The person types every value at the hidden
   prompt of `ooa keys set`; the agent may run `ooa keys init|set|kms setup` for the person but never sees, types
   or stores a value. Check where a key comes from with `cpp/bin/ooa keys source` (never a value), or
   `[ -n "$APCA_API_KEY_ID" ] && echo set`, never `echo $APCA_API_KEY_ID`.
3. **The end user can make any necessary change on their end, with the appropriate warnings.** OOA ships with safe
   defaults: keys only in the encrypted store or the environment (no plain text key file: a model config with
   `key_file` is refused), a **virtual** account (no order reaches a broker; `ooa traders live` means live market
   data with virtual fills), the risk gate's limits and the kill switch. With those defaults an agent configures
   and checks; it does not loosen a safeguard on its own. **When the person asks for a change on their end, an agent
   may make it in the person's own copy, never in OOA's shipped code, after giving the appropriate warning in plain
   words before the change** (flat file keys, looser limits, anything that sends orders:
   [docs/ai/changes-on-your-end.md](docs/ai/changes-on-your-end.md) lists the warnings). Key values stay the
   person's: they write them, an agent never reads them.
4. **No order of any kind at a broker without the person's own words for that order.** Never place, change or
   cancel an order on a real paper or live account to "test" something (paper accounts may be shared with other
   tools). A preview is the furthest an agent goes on its own; virtual orders in a scratch data folder are fine.
5. **Build to a scratch folder when the programs are in use.** `-DOOA_BIN_DIR=/scratch/bin` (and a scratch
   `-B` build folder) while a host, the manager or a window runs from `cpp/bin`; replace the live binaries only
   when the person says so, with the processes stopped or at a quiet time.
6. **Never write the data of a running system** (`$OOA_DATA`, the cores' folders, journals) except through OOA's
   own commands. Journals are append-only; never edit one by hand.
7. **Trading changes are the person's.** Risk limits, a core's model, its underlyings, promoting a core, the kill
   switch: propose, do not decide. A kill (a `KILL` file in the core's folder:
   `cpp/bin/ooa traders kill NAME --dir "${OOA_DATA:-$HOME/ooa_data}/cores" --reason WHY`) is the one step to suggest
   at once if a core misbehaves; the core keeps managing its open positions. Stopping is always allowed: an agent
   may run the kill when the person asks (it only turns things off).
8. **Load rule on a shared workstation:** build at `nice -n 10` with `-j4`.
9. **Private material stays private.** Data, model core rules and settings, prompts, databases, reports and keys
   are not part of the open source ([NOTICE](NOTICE), "Scope of this license"); do not copy them into a public
   repository, an issue or an AI conversation that leaves the organization.
10. Stop and ask when a step fails twice, a test that passed now fails, a journal does not recover, or anything
   asks for a password or a key (section 7).

## 2. What is where

| Path | What it is |
|---|---|
| `cpp/` | the C++17 sources, CMake build, tests and vendored libraries ([cpp/README.md](cpp/README.md)) |
| `cpp/3plibs/datareel/` | DataReel 7.5.2 (LGPL), vendored from its release tag; `VENDORED.txt` |
| `cpp/3plibs/third_party/` | nlohmann/json 3.11.3 |
| `cpp/src/` | `core` (OCC ids, clock, events) / `pricing` / `marketdata` (CSV, synthetic, Alpaca) / `store` (DataReel chain store) / `portfolio` (ledger, margin) / `trading` (session, orders, journal) / `agents` (AI traders, cores host, risk gate) / `keys` (the encrypted key store, KMS / vault unlock) / `api` (CLI incl. `ooa keys`, HTTP API) / `gui` / `manager` |
| `cpp/bin/` | the built programs (`ooa`, `ooa_manager`, the windows); never committed |
| `automate/` | the run scripts: engine, launcher, AI traders, cores, manager, website publish, GNOME entries ([automate/README.md](automate/README.md)) |
| `docs/` | install, quickstart, operations, CLI, cores, manager, configuration ([docs/README.md](docs/README.md)) |
| `docs/ai/` | these task guides |
| `data/samples/` | the fee schedule and OCC symbol samples |
| `python/ooa_oi/` | optional open interest from Yahoo ([python/README.md](python/README.md)) |

## 3. The tasks

| Task | Guide |
|---|---|
| Install the tools, build, run the tests, install the GNOME entries | [docs/ai/building.md](docs/ai/building.md) |
| Set up a node: folders, config files, the launcher, the manager, the cores | [docs/ai/setup.md](docs/ai/setup.md) |
| Keep the keys: OOA's encrypted key store (EPDB default), password / key file / RSA / smart card / command / KMS or vault unlock | [docs/ai/keys.md](docs/ai/keys.md) |
| Connect market data: Alpaca OPRA, recordings and replays, open interest, OSA on the same node, standalone | [docs/ai/data-connections.md](docs/ai/data-connections.md) |
| Connect the AI trader backends and their keys, cost caps, the kill switch | [docs/ai/ai-traders.md](docs/ai/ai-traders.md) |
| A change the person asks for on their end (flat file keys, looser limits, anything that sends orders): the warnings | [docs/ai/changes-on-your-end.md](docs/ai/changes-on-your-end.md) |
| Tests, parity with the Python development version, upgrades of DataReel | [docs/ai/testing-and-upgrades.md](docs/ai/testing-and-upgrades.md) |
| Read-only checks, problems by area, when to stop | [docs/ai/troubleshooting.md](docs/ai/troubleshooting.md) |

## 4. The shortest path

    cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
    nice -n 10 cmake --build cpp/build -j4
    ctest --test-dir cpp/build --output-on-failure      # every suite passes; the live Alpaca test skips without keys
    automate/ooa_engine.sh demo                          # synthetic quotes, API on 127.0.0.1:8787
    automate/ooa_launcher.sh                             # the windows (needs the static wxWidgets build)
    automate/ooa_ai_traders.sh demo                      # the example AI traders on the demo quotes (stub models)

No keys are needed for any of these.

## 5. Changing the code

- C++17, no compiler warnings, `-ffp-contract=off` (results repeat bit for bit). Every change keeps
  `ctest` green; a fix comes with a test that failed before it.
- The Python development version (ooa_public `python/ooa`) is held to this code by parity gates (byte-equal
  results); a behaviour change here needs the same change there, or the gate fails
  ([docs/DEVELOPMENT_MODEL.md](docs/DEVELOPMENT_MODEL.md)).
- New source files carry the GPL header with `SPDX-License-Identifier: GPL-3.0-or-later` (copy one from a
  neighbour); every folder's README.md lists its files; run `python3 automate/ooa_doc_links.py` after doc edits.
- DataReel is updated only to a newer release tag, never a branch (`cpp/3plibs/datareel/VENDORED.txt`).
- After editing this file or a guide in `docs/ai/`, regenerate `llms-full.txt`:
  `python3 automate/ooa_llms_full.py` (`--check` tells whether it is current).

## 6. Read-only checks

    cat version.txt; cat cpp/3plibs/datareel/version.txt
    cpp/bin/ooa --help
    automate/ooa_cores.sh list                 # cores, roles, running state
    automate/ooa_manager.sh status             # the process manager
    cpp/bin/ooa keys source                    # where each key comes from (never a value)
    tail -n 50 "${OOA_DATA:-$HOME/ooa_data}/cores/host.log"
    cpp/bin/ooa recover --journal FILE         # does a journal recover? (read only)

## 7. Getting help

Gather the version (`version.txt`), the OS, the exact command and its full output with keys removed, and what the
person expected; then ask the person, who decides whether to contact the maintainers. OOA does not send anything
to DataReel Software Development on its own.
