# Operations

Running OOA day to day: the scripts, live mode with Alpaca, restart recovery, where the data and logs are, and what to
do when something is off.

## Scripts

| Script | What it does |
|---|---|
| `automate/ooa_engine.sh demo [PORT]` | a held replay on synthetic quotes (created on the first run in `$OOA_DATA/demo/`) with sample positions in a margin account; API and web page on 127.0.0.1:PORT (default 8787) until Ctrl-C |
| `automate/ooa_engine.sh live TICKERS [PORT]` | live paper trading on Alpaca OPRA snapshots: loads the keys, appends to `$OOA_DATA/live/journal.jsonl` (resuming it), records `quotes_YYYYMMDD.csv`, margin account, API and web page |
| `automate/ooa_launcher.sh [--list|--check]` | the app launcher |
| `automate/ooa_ai_traders.sh demo|live|scoreboard|kill|resume` | the AI traders ([ai_traders.md](ai_traders.md)) |
| `automate/ooa_cores.sh CMD` | the model cores and their live host ([cores.md](cores.md)) |
| `automate/ooa_manager.sh ensure|start|stop|status|pause|resume|plan` | the process manager that runs the cores host on market days ([manager.md](manager.md)) |
| `automate/ooa_site_publish.sh once|export|loop` | the website export and upload ([website.md](website.md)) |
| `automate/ooa_db_backup.sh live|nightly|check|adopt|fetch|pull` | the option quote database on the backup node ([manager.md](manager.md#replication-of-the-option-quote-database)) |
| `automate/ooa_desktop_files.sh [--install|--remove]` | GNOME menu entries (dry run without an option) |

Each prints its usage when given an unknown command. Every script: [../ooa_prod/automate/README.md](../ooa_prod/automate/README.md).

## Live mode

Live mode reads Alpaca market data and trades the virtual account in real time. It needs the Alpaca data keys in
the environment:

    automate/ooa_engine.sh live SPY,QQQ

sources OSA's `drsecrets.sh news` (read-only; `$DRSECRETS` overrides the path) into its own process when
`APCA_API_KEY_ID` is not already set (without it, `ooa` reads OOA's encrypted key store, [keys.md](keys.md)), then
runs:

    ooa live --underlyings SPY,QQQ --feed opra --journal $OOA_DATA/live/journal.jsonl --resume \
             --record $OOA_DATA/live/quotes_YYYYMMDD.csv --account margin --api-port 8787 --web cpp/web

- Every 15 seconds (`--poll-seconds`) a DataReel thread pool worker polls, for each underlying, the stock snapshot
  (`/v2/stocks/<T>/snapshot`) and the option snapshots (`/v1beta1/options/snapshots/<T>`, expirations within 30
  days, paged), with DataReel's HTTPS client and the host's CA bundle.
- Records are stamped when they arrive. Poll errors are counted and the last one is kept, redacted of the keys.
- `--feed opra` needs an OPRA subscription (OSA's account has one); `indicative` is the free delayed feed.
- `--oi FILE.json` adds open interest ([reference/data_formats.md](reference/data_formats.md#open-interest-json)).
- The recording replays with `ooa run --data csv:quotes_YYYYMMDD.csv`.
- A first check: `ooa live --underlyings SPY --feed opra --polls 4 --smoke --journal /tmp/j.jsonl` buys and sells
  one near-the-money call virtually and prints the result.

The keys never appear in the journal, the recording, the logs or the screen; the live smoke run on 11/27 was checked
for that.

`ooa live` runs until it is stopped: polls after the close return the last quotes. An order does not fill on an option
quote older than `--max-quote-age-sec` (60 s; 0 turns that off). The NYSE 1:00 PM closes in `cpp/src/core/calendar.cpp`
(2026-11-27, 2026-12-24, 2027-11-26, 2028-11-24) are known: the day's close and PM settlement are at 1:00 PM. Market
holidays are not known to a session; the process manager has them ([manager.md](manager.md)).

## Restart recovery

The journal is the record of the books. `ooa recover --journal FILE` replays its money events (the deposit, fills,
combo legs, exercise, assignment, cash settlement, expiry) through the same ledger calls the session made, rebuilds
the orders still working, and compares cash and every position's quantity and basis with the journal's last
snapshot:

    $ ooa recover --journal j.jsonl
    {"snapshot_found": true, "snapshot_time": "2026-12-18T16:00:01", "matches": true, "mismatches": [], "events": 21}

`ooa live --resume` does this before it starts and refuses to run when they differ (exit 3), so a restart never
trades on books that disagree with the record. A torn last line from a crash is skipped. The new session writes a
`restart` line with the check and appends to the same journal.

## Data locations

| Path | What |
|---|---|
| `$OOA_DATA/demo/` | the demo engine: `quotes.csv`, `orders.csv`, `journal.jsonl` |
| `$OOA_DATA/live/` | live mode: `journal.jsonl` (appended), `quotes_YYYYMMDD.csv` recordings |
| `$OOA_DATA/traders/<name>/` | AI traders from `demo`: `journal.jsonl`, `decisions.jsonl`, `costs.jsonl`, `runs.log`, `playbook.md`, `lessons.jsonl`, `context/`, `KILL` |
| `$OOA_DATA/traders_live/<name>/` | the same for `live` |
| `$OOA_DATA/cores/` | the model cores, their registry, host log and settings ([cores.md](cores.md#layout)) |
| `$OOA_DATA/db/<day>/` | the cores host's recorded quotes, 90 days. Beside them: `db/.recorded/` (the days this node recorded itself) and, with a backup node, `db/.open/` (a day being received), `db/.incoming/`, `db/.replaced/` (days replaced, kept) |
| `$OOA_DATA/feed/options/` | the shared options feed and the unusual options activity ([shared_options_feed.md](shared_options_feed.md)) |
| `$OOA_DATA/news/osa/` | the news items read from OSA |
| `$OOA_DATA/website/` | the website exports and `updates.log` |
| `$OOA_DATA/etc/`, `var/`, `logs/` | the process manager's config, its state, the logs ([manager.md](manager.md#files)) |
| `~/.config/ooa/` | `ooa_prod_launcher.cfg` (+ `.offered`, `.window`, `.bak`), `traders.json`, `ooa.env` (settings only; never a key), `keys/` (the encrypted key store) |
| `~/.cache/ooa_prod_launcher/<app>.log` | the output of apps started from the launcher |
| `~/.local/share/applications/ooa_*.desktop`, `~/.local/share/icons/hicolor/scalable/apps/ooa.svg`, `~/.local/share/icons/hicolor/<size>/apps/ooa.png` | GNOME entries, after `--install` |

`$OOA_DATA` defaults to `~/ooa_data`. Journals grow by appending; nothing rotates them.

## Logs and what to look at

| Question | Where |
|---|---|
| What did the account do? | the journal (`ooa report`, `ooa positions`, the Activity tab) |
| Did the books stay consistent? | `"event": "invariant_violation"` lines in the journal (none expected); `ooa run` exits 2 when one happened |
| Are live polls working? | the end-of-run line of `ooa live` (polls, poll errors, the last error); the engine's terminal or the launcher's log |
| Why did an AI trader do (or not do) something? | its `decisions.jsonl` and `runs.log` |
| What does an AI trader cost? | its `costs.jsonl`, the scoreboard |
| Did a launcher app fail to start? | right-click its tile, or `~/.cache/ooa_prod_launcher/<app>.log` |

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| A window says "the ooa engine is not answering on 127.0.0.1:8787" | no engine on that port: start one (`automate/ooa_engine.sh demo`) or give the window `--port=N` |
| `ooa live`: "Alpaca keys are not set" | the keys are neither in the environment nor in the key store: `ooa keys source` shows where each comes from; `ooa keys set alpaca` ([keys.md](keys.md)) |
| Live: poll errors with HTTP 403 | the feed needs a subscription: try `--feed indicative` |
| An order is rejected | the journal's `rejected` line and the Preview say why: no quote for a market order, zero bid, liquidity floor, position rules, buying power, a short leg in a cash account, the contract expired ([models.md](models.md)) |
| A combo stays working | all or none: a leg has no quote or not enough displayed size, or the net is worse than the limit |
| `ooa recover` exits 3 | the journal and its last snapshot disagree (fills after that snapshot are replayed on top and are no mismatch): read the mismatches; do not `--resume` until it is understood |
| An AI trader never trades | read `decisions.jsonl`: "(no entries)" with the plan's reason, refused entries with the risk gate's reason, or a model failure; check its windows and every_min, its KILL file, the cost cap |
| An AI trader is refused (`key_file` / live key) | keys come only from the environment or the encrypted key store ([keys.md](keys.md)); remove `key_file` from its `core.json`; live trading keys are never accepted |
| The windows did not build | CMake printed "OOA C++ windows skipped": set `-DOOA_WX_CONFIG=/path/to/wx-config` |
| A launcher tile is red | hover it for the reason (a missing program: build first) |

## Checking a window without a display

[developer.md](developer.md#checking-a-window-headless) has the headless mutter recipe (never on the desktop's own
display).
