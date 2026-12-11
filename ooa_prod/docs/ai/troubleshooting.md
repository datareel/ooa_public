# Troubleshooting

Rules: [AGENTS.md](../../AGENTS.md) section 1. Full table: [../operations.md](../operations.md#troubleshooting).

## 1. Read-only checks first

    cat version.txt cpp/3plibs/datareel/version.txt
    ls -l cpp/bin
    automate/ooa_manager.sh status
    automate/ooa_cores.sh list
    tail -n 50 "${OOA_DATA:-$HOME/ooa_data}/cores/host.log"
    tail -n 20 "${OOA_DATA:-$HOME/ooa_data}/cores/NAME/runs.log"
    cpp/bin/ooa recover --journal "${OOA_DATA:-$HOME/ooa_data}/cores/NAME/journal.jsonl"
    curl -s http://127.0.0.1:8787/api/account        # an engine's API, when one runs

## 2. By area

| Area | Symptom | What to check |
|---|---|---|
| build | "OOA C++ windows skipped" | no static wxWidgets: `-DOOA_WX_CONFIG=` or build without the windows |
| build | OpenSSL or zlib not found | the `-devel` / `-dev` packages (building.md) |
| tests | a suite fails | run that suite alone for the failed checks; a failure on a clean checkout is a stop-and-report |
| data | "Alpaca keys are not set" | not in the environment and not readable from the key store: `cpp/bin/ooa keys source` (keys.md section 4) |
| data | HTTP 403 on polls | no OPRA subscription: `--feed indicative` |
| data | no quotes outside market hours | expected: snapshots are the day's last chain |
| cores | a core never trades | its `decisions.jsonl` (no entries and why, refused entries, model errors), its `windows`, `every_min`, `KILL`, the cost cap |
| cores | a core is refused at start | `host.log` has the reason (a broken `core.json`, a bad name) |
| keys | `ooa keys source` says missing, locked or not found | [keys.md](keys.md) section 4 |
| model | "refused: key_file is not allowed" or "names a live trading key" | the core names a `key_file` or a live key's `key_env`: remove `key_file` and load the key into `key_env` from the encrypted secrets store; live keys are never accepted |
| model | timeouts | `timeout_sec` in the model block; the model's own status |
| books | `ooa recover` exits 3 | the journal and its last snapshot disagree: stop, read the mismatches, do not `--resume` |
| windows | "engine is not answering on 127.0.0.1:8787" | no engine on that port, or another `--port` |

## 3. Stop and ask

Stop and hand over to the person when a journal does not recover, an invariant violation appears in a journal
(`"event": "invariant_violation"`), a test fails on a clean checkout, the same step fails twice, or anything asks
for a password or a key. Give them the version, the command, its full output with keys removed, and what was
expected (AGENTS.md section 7).
