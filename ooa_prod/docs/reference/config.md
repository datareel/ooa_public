# Configuration reference

Every file and environment variable OOA reads, with its keys and defaults. Command line options are in
[../cli.md](../cli.md); the AI traders' file is in ooa_public `docs/ai_traders.md#the-traders-config`.

## Environment variables

| Variable | Default | Read by | Meaning |
|---|---|---|---|
| `OOA_DATA` | `~/ooa_data` | the scripts, ooa_ai_traders, the launcher's `{data}` | the data folder ([../operations.md](../operations.md#data-locations)) |
| `OOA_REPO` | the checkout the script is in (`~/git/ooa_prod` in the launcher) | the scripts, the launcher's `{repo}`, `ooa traders` (the prompt) | the ooa_prod checkout |
| `OOA_API_PORT` | 8787 | the windows, `ooa_engine.sh` | the engine's API port |
| `OOA_LAUNCHER_CONFIG` | `~/.config/ooa/ooa_prod_launcher.cfg` | ooa_launcher | the launcher's config file |
| `OOA_LAUNCHER_EDITOR` | none | ooa_launcher (Edit config) | the editor when `VISUAL` is not set; else the file opens with the desktop's default |
| `OOA_TRADERS_CONFIG` | demo: `automate/ooa_traders.example.json`; live: `~/.config/ooa/traders.json` | `ooa_ai_traders.sh` | the traders file |
| `OOA_TRADERS_DIR` | `$OOA_DATA/traders` | `ooa_ai_traders.sh kill / resume` | the traders' folders |
| `OOA_FEED` | `opra` | `ooa_engine.sh live`, `ooa_ai_traders.sh live` | the Alpaca feed |
| `DRSECRETS` | `~/git/osa_prod/automate/drsecrets.sh` | the live scripts | OSA's secrets loader, sourced read-only for the Alpaca keys (`news` group) |
| `APCA_API_KEY_ID`, `APCA_API_SECRET_KEY` | none | live mode | Alpaca market data keys; never printed; else the key store's `alpaca` record |
| `ANTHROPIC_API_KEY` | none | AI traders (`api`, `claude_code` with `auth: api_key`) | never printed or written; the environment, else the key store's `anthropic` record (no key file) |
| `OOA_KEYS_DB` | `~/.config/ooa/keys/ooa_keys.ehd` | every key reader, `ooa keys` | OOA's encrypted key store ([../keys.md](../keys.md)) |
| `OOA_KEYS_KEY_FILE`, `OOA_KEYS_RSA=1` (`OOA_KEYS_RSA_PASSPHRASE_FILE`), `OOA_KEYS_SMARTCARD=1` (`_SLOT`, `_CERT_ID`, `_PROVIDER`) | none | the key readers | how a program with no terminal unlocks the key store (a path or 1, never a key); else the saved `ooa keys kms` settings |
| `OOA_EPDB_AUTH_TOOL` | on the `PATH` | the key store | EPDB's `epdb_auth_tool` |
| `OOA_DRSECRETS_AI_GROUPS` | none | `ooa_cores.sh host`, `ooa_ai_traders.sh live` | the `$DRSECRETS` groups that load the AI cores' `key_env` keys (e.g. `gemini`) |
| `ANTHROPIC_BASE_URL` | `https://api.anthropic.com` | the `api` backend | another endpoint (a test server) |
| `OOA_CORES` | `$OOA_DATA/cores` | `ooa_cores.sh`, `ooa_site_publish.sh` | the cores folder ([../cores.md](../cores.md)) |
| `OOA_KEYS_REFRESH` | `automate/ooa_keys_refresh.sh` (set by `ooa_cores.sh host`) | the cores host | the program `reload-keys` reads a key from again; without it the key store |
| `OSA_DATA` | `~/osa_data` | the cores host, the AI context | OSA's data folder (bars, open interest, ideas) |
| `OSA_REPO` | `~/git/osa_prod` | `ooa_osa_news.sh` | the checkout whose `automate/osa_news.sh feed` is read |
| `OOA_OSA_NEWS_DATA`, `OOA_OSA_NEWS_VAR` | none; `OSA_V2_DATA` | `ooa_osa_news.sh` | the folder with OSA's news items, and the variable that passes it to OSA's reader; without the folder OSA's own is read. `OSA_DATA` is passed too when it has a news store |
| `OOA_NEWS` | 1 | `ooa_cores.sh host` | 0: no news beside the host |
| `OOA_NEWS_EVERY`, `OOA_NEWS_SYMBOLS` | 120; SPY,QQQ,IWM,DIA (the host asks for `ALL`) | `ooa_cores.sh host`, `ooa_osa_news.sh` | seconds between news reads; the symbols |
| `OOA_STANDALONE` | off | `ooa_cores.sh host`, `ooa cores host` | 1: no OSA on this node ([../standalone.md](../standalone.md)) |
| `OOA_OI_EVERY` | 21600 | `ooa_standalone_feeds.py` | seconds between open interest reads, standalone |
| `OOA_SITE_PUBLISH`, `OOA_SITE_EVERY` | 1; 300 | `ooa_cores.sh host`, `ooa_site_publish.sh` | the website export beside the host; its interval in seconds |
| `OOA_UPLOAD` | 0 | `ooa_site_publish.sh` | 1: upload the exports (only on the node that trades; [../website.md](../website.md)). The script's header lists the other `OOA_UPLOAD_*` settings and their defaults |
| `OOA_PACE_MS` | 20 | `ooa_cores.sh demo` | the demo's pace |
| `DRTRADE_GATE` | osa_prod `automate/drtrade_node_gate.sh` | the cron lines | the script that says which node runs OOA |
| `OOA_BACKUP_SSH` | plain `ssh` | `ooa_db_backup.sh` | the command that reaches the backup node ([../manager.md](../manager.md#replication-of-the-option-quote-database)) |
| `OOA_BACKUP_HOST`, `OOA_BACKUP_DATA`, `BWLIMIT` | set by the manager from `backup_host`; `ooa_data` there; 4000 | `ooa_db_backup.sh` | the backup's ssh name, its data folder, KiB/s for the closed days |
| `XDG_DATA_HOME` | `~/.local/share` | `ooa_desktop_files.sh` | where the menu entries and icon go |

`~/.config/ooa/ooa.env` holds these settings for the process manager, the cores host and the website publisher (never a
key).

CMake cache variables: `OOA_WX_CONFIG` (the static wxWidgets' `wx-config`; default
`~/3plibs/wxWidgets-3.3.4_epdb_rhel<N>/bin/wx-config`) and `OOA_BIN_DIR` (default `cpp/bin`).

## Fee schedule

A gxConfig file (DataReel's `name = value` format, `#` comments), given with `--fees FILE`. Dollars; any key may be
left out (its default stays). `data/samples/fees.cfg`:

    per_contract = 0.65
    min_per_order = 0
    regulatory_per_contract = 0.02
    exercise_fee = 0
    assignment_fee = 0

| Key | Default | Meaning |
|---|---|---|
| `per_contract` | 0.65 | commission per contract filled |
| `min_per_order` | 0 | the commission floor, applied on an order's first fill |
| `regulatory_per_contract` | 0 | regulatory pass-through (ORF / OCC) per contract |
| `exercise_fee` | 0 | per exercise of a long position at expiry |
| `assignment_fee` | 0 | per assignment of a short position |

A malformed value or a negative one is refused (`bad value for <key>`). Combos are charged per leg.

## Session settings

The settings a session runs with (`SessionConfig`, cpp/src/trading/session.h), set by command line options:

| Setting | Default | Option |
|---|---|---|
| starting cash | 100,000 | `--cash` |
| account type | cash | `--account cash|margin` |
| fees | the defaults above | `--fees` |
| slippage | 0 ticks of $0.01 | `--slippage` |
| cap fills by the displayed size | on | (always) |
| liquidity floor | none (0) | `--min-oi`, `--min-volume` |
| unknown open interest / volume passes the floor | no | (always no) |
| the mark model's vol | 0.30 | (fixed) |
| the risk-free rate | 0.04 | (fixed; `--rate` for `surface`, `whatif`, `attribute`) |
| invariant checks after every event | on | (always) |
| early assignment | off; p_dividend 0.90, p_deep_itm 0.20, deep time value $0.05, seed 1 | `--early-assignment P_DEEP,P_DIVIDEND,SEED` |
| dividends (early assignment) | none | `--dividends TICKER:YYYY-MM-DD:AMOUNT,...` |
| live clock | off | `ooa live`, `ooa traders live` |

The journal's `start` line records the fees, fill settings and early assignment settings the run used.

## Launcher config

`~/.config/ooa/ooa_prod_launcher.cfg` (or `$OOA_LAUNCHER_CONFIG`, or `--config=FILE`), written from
`automate/ooa_launcher.example.cfg` on the first run; the same format as osa_prod's launcher. One `[section]` per
app, in the order the tiles show; `[launcher]` holds `title`.

    [OOA Manual Trader]
    command = {repo}/cpp/bin/ooa_manual_trader
    description = Option chain, order ticket with multi-leg templates, preview ...
    group = Trade
    label = TRADE
    added = 2026-11-27

| Key | Meaning |
|---|---|
| `command` | what to run, split like a shell line (quotes around an argument with spaces); `{repo}` = `$OOA_REPO` (default `~/git/ooa_prod`), `{home}`, `{data}` = `$OOA_DATA`; a leading `~/` is the home folder |
| `description` | shown when the mouse is over the tile |
| `group` | tiles of a group share a colour (default Apps) |
| `label` | the big letters on the tile |
| `added` | the day an app joined the example: an existing config gets it once at the next start (`<config>.offered` remembers what was offered, so an app you delete stays deleted) |

Lines starting with `#` or `;` are comments. The launcher also writes `<config>.window` (its size and place) and
keeps the old file as `.bak` when it adds an app.

## Traders file

`{"traders": [...]}`, every key and default: ooa_public `docs/ai_traders.md#the-traders-config`. Two traders
with the same name are refused.

## GNOME entries

`automate/ooa_desktop_files.sh` has its list of entries inside the script (`WINDOWS`): id, name, comment, command,
categories. Its options are in [../install.md](../install.md#gnome-menu-entries).
