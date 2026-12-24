# The ooa command line

`cpp/bin/ooa` runs every OOA function without the windows: synthetic data, the DataReel store, orders scripts,
replays, live paper trading, reports, recovery, analysis and the AI traders. The source is
`cpp/src/api/ooa_cli.cpp`; its header comment lists the same commands. Outputs below are copies of real runs
(trimmed where marked).

## Conventions

| | |
|---|---|
| TIME | Eastern time `2026-12-07T10:00` or `2026-12-07T10:00:00`, UTC `...Z`, a date (`2026-12-07` = Eastern midnight), or integer ns since the epoch |
| Money | decimal dollars (`1.20`, `-0.50`) |
| Symbols | OCC option ids in either form (`SYN261218C00100000` or `SYN   261218C00100000`), tickers for underlyings |
| Options | `--name value`; an option with no value is a flag |
| Exit codes | 0 success, 1 usage or data error, 2 a run saw an invariant violation, 3 `recover` found a mismatch |

## Market data

### synth

Writes seeded synthetic quotes (a random walk of the underlying, BSM-priced option quotes every 30 minutes from 9:30
to 16:00, a daily lean in the option flow) to a CSV file. Test data, not market data.

    ooa synth --out FILE.csv [--underlying SYN] [--spot 100] [--vol 0.3] [--days 5] [--seed 1]
              [--start 2026-12-07] [--expiries 2026-12-11,2026-12-18] [--strikes 90,95,100,105,110]

    $ ooa synth --out syn.csv --days 5 --seed 3
    wrote 1365 records to syn.csv

### import

Imports a CSV file (format (ooa_public `docs/reference/data_formats.md#quotes-csv`)) into the DataReel chain store in a folder
(created when missing).

    $ ooa import --csv syn.csv --db db
    imported 1365 records (store now 1365)

### db

    ooa db count --db DIR
    ooa db rebuild --from QUOTES.GXD[,QUOTES.GXD] --db NEWDIR

`count` prints the records of the chain store and of its index, and exits 0 when they are equal. `rebuild` makes a new store with
its indexes from the record files of one or more others.

### clock

With `--db`, the store's first and last record; without, the wall clock in Eastern time.

    $ ooa clock --db db
    replay span: 2026-12-07T09:30:00 ET .. 2026-12-11T16:00:00 ET (1365 records)

### quote / chain

The latest quote of one contract (or an underlying's print), or of every contract of an underlying, at or before
`--at` (default: the latest).

    $ ooa quote --db db SYN261218C00100000 --at 2026-12-08T12:00
    2026-12-08T11:40:00  SYN   261218C00100000  bid 1.11 x 50  ask 1.16 x 50  last 1.14  vol 50  oi 1000

    $ ooa chain --db db SYN --at 2026-12-08T10:00
    2026-12-08T09:30:00  SYN  96.97
    2026-12-08T09:30:00  SYN   261211C00090000  bid 6.87 x 50  ask 7.15 x 50  last 7.01  vol 10  oi 1000
    ...

## Orders scripts

### order

Appends one checked order to an orders script (format (ooa_public `docs/reference/data_formats.md#orders-script`)), creating it with
its header line.

    ooa order --orders FILE TIME INTENT SYMBOL QTY [LIMIT] [--tag T] [--decision "k=v;k=v"]
              [--type market|limit|stop|stop_limit] [--stop PRICE] [--tif DAY|GTC]
    ooa order --orders FILE TIME COMBO "BTO:SYM*1|STO:SYM*1" QTY [NET]

INTENT is BTO, STO, BTC or STC. LIMIT makes a limit order. For COMBO, NET is the net limit per share: a debit is
positive, a credit negative. The decision pairs are recorded with the order in the journal.

    $ ooa order --orders o.csv 2026-12-07T10:00 BTO SYN261211C00100000 2 --decision "why=first trade"
    queued BTO 2 SYN261211C00100000 at 2026-12-07T10:00:00 ET
    $ ooa order --orders o.csv 2026-12-07T10:30 COMBO "BTO:SYN261218C00100000*1|STO:SYN261218C00105000*1" 1 1.20
    queued COMBO 1 BTO:SYN261218C00100000*1|STO:SYN261218C00105000*1 at 2026-12-07T10:30:00 ET

## Replay

### run

Replays market data through a session with an orders script, writing the journal.

    ooa run --data csv:FILE|db:DIR|synthetic[:SEED] --journal OUT [--orders FILE]
            [--account cash|margin] [--cash 100000] [--fees FILE] [--slippage TICKS]
            [--min-oi N] [--min-volume N] [--until TIME]
            [--early-assignment P_DEEP,P_DIVIDEND,SEED] [--dividends TICKER:YYYY-MM-DD:AMOUNT,...]
            [--strategy flow[:T1,T2]]
            [--api-port P --web DIR [--hold SECONDS]]

| Option | Meaning |
|---|---|
| `--data` | `csv:FILE`, `db:DIR` (the chain store) or `synthetic[:SEED]` (with the `synth` options) |
| `--account` | `cash` (default) or `margin` (Reg T) |
| `--fees` | a fee schedule file ([format](reference/config.md#fee-schedule)); default $0.65 per contract |
| `--slippage` | ticks ($0.01 each) added to the ask on buys, taken off the bid on sells |
| `--min-oi`, `--min-volume` | the liquidity floor for opening orders |
| `--until` | stop the replay at this time (the books as of then) |
| `--early-assignment` | turn on the early assignment model: the probability for deep in-the-money shorts, for calls before a dividend, the RNG seed |
| `--dividends` | cash dividends by ex-date, for the early assignment model |
| `--strategy flow` | attach the example options-flow strategy, optionally to some tickers |
| `--api-port`, `--web`, `--hold` | serve the API (and the web page) on 127.0.0.1 over the finished replay; `--hold 0` keeps serving until Ctrl-C (this is what `ooa_engine.sh demo` runs) |

    $ ooa run --data db:db --orders o.csv --journal j.jsonl --account margin
    events 1379, orders 2, cash 99622.4, equity 99622.4, realized -375, unrealized 0, fees 2.6

### account / positions / pnl

The journal's last snapshot (the end of the run, or the last close).

    $ ooa positions --journal j2.jsonl
    as of 2026-12-09T11:40:00 ET (snapshot)
      O:SYN261211C00100000     qty      2  basis          268  mark      0.47 (mid)  value           94  unrealized       -174
      O:SYN261218C00100000     qty      1  basis          153  mark     1.415 (mid)  value        141.5  unrealized      -11.5
      O:SYN261218C00105000     qty     -1  basis          -46  mark      0.25 (mid)  value          -25  unrealized         21

    $ ooa account --journal j.jsonl
    as of 2026-12-18T16:00:01 ET (snapshot)
      cash           99622.4
      collateral     0
      reserved       0
      buying_power   99622.4
      market_value   0
      equity         99622.4
      initial_requirement 0
      maintenance_requirement 0
      excess         99622.4
      margin_call    false

`pnl` prints realized, unrealized, fees and whether any mark came from the model instead of a two-sided quote.

### report

One row per close, the change, the largest drawdown of daily equity and the order outcomes.

    $ ooa report --journal j.jsonl
    date               equity     realized   unrealized       fees  fills margin
    2026-12-07        99793.4            0         -204        2.6      2
    ...
    2026-12-18        99622.4         -375            0        2.6      0
    start 100000  final equity 99622.4  change -377.6  max drawdown 183  fills 2
    orders: filled 2

### recover

Rebuilds the books from a journal and checks them against its last snapshot ([operations.md](operations.md#restart-recovery)).
Exit 3 when they differ.

    $ ooa recover --journal j.jsonl
    {"snapshot_found": true, "snapshot_time": "2026-12-18T16:00:01", "matches": true, "mismatches": [], "events": 21}
    cash 99622.4, positions 0, working orders 0, realized -375

## Analysis

### surface

The implied vol surface of an underlying from the store at a time: IV by strike for each expiry (the
out-of-the-money side) and the calendar arbitrage check. `--rate` (default 0.04).

    $ ooa surface --db db SYN --at 2026-12-08T12:00
    SYN spot 97.89 at 2026-12-08T12:00:00 ET
    2026-12-11  t 0.0087  forward 97.92
        P     95.00  k -0.0303  iv 0.2998
        C    100.00  k +0.0210  iv 0.2993
    ...
    calendar check: ok

### whatif

The journal's positions (as of its end: stop a replay with `--until` to look at an earlier book), with spot and IV
from the store at `--at`, repriced on a grid of spot shifts (percent, `--spot -10,-5,0,5,10`) and vol shifts (points,
`--vol -5,0,5`), `--days` forward.

    $ ooa whatif --db db --journal j2.jsonl --days 1
    3 positions, 1 days forward; P&L by spot shift (rows) and vol shift (columns, points)
                     -5.0          0.0          5.0
      -10.0%      -210.41      -209.85      -208.28
       -5.0%      -203.22      -194.70      -184.03
       +0.0%       -83.24       -47.93       -14.69
       +5.0%       868.21       859.02       853.77
      +10.0%      2008.71      1990.74      1973.32

### attribute

Greek P&L attribution of the journal's positions between two times (other = rho + vanna + volga).

    $ ooa attribute --db db --journal j2.jsonl --from 2026-12-08T10:00 --to 2026-12-09T11:40
    position                      total      delta      gamma       vega      theta      other   residual
    O:SYN261211C00100000          54.00      54.75      29.90       0.15     -20.78       0.11     -10.13
    O:SYN261218C00100000          56.50      54.41      12.59      -0.24      -8.98      -0.06      -1.22
    O:SYN261218C00105000         -12.00     -11.90      -4.55      -0.03       3.20      -0.02       1.29
    total                         98.50      97.27      37.93      -0.12     -26.56       0.04     -10.06

## Live

### live

Virtual trading on live Alpaca market data snapshots ([operations.md](operations.md#live-mode)): "live" is the
data; the fills are virtual and no order reaches a broker. Needs the Alpaca data keys `APCA_API_KEY_ID` and
`APCA_API_SECRET_KEY` from the environment or OOA's encrypted key store ([keys.md](keys.md)); they are never printed.

    ooa live --underlyings SPY,QQQ --journal FILE [--resume] [--record FILE.csv] [--feed indicative|opra]
             [--poll-seconds 15] [--polls N] [--minutes M] [--api-port P] [--web DIR] [--oi FILE.json]
             [--account cash|margin] [--cash N] [--fees FILE] [--strategy flow[:T1,T2]] [--smoke]
             [--strike-pct 15] [--max-quote-age-sec 60]

| Option | Meaning |
|---|---|
| `--feed` | `indicative` (default) or `opra` (OSA uses opra) |
| `--resume` | rebuild the books from the journal first and append to it; refuses when the check fails |
| `--record` | append every record to a CSV that `ooa run --data csv:` can replay |
| `--polls`, `--minutes` | stop after N polls or M minutes (default: until Ctrl-C) |
| `--oi` | open interest by OCC symbol from a JSON file (format (ooa_public `docs/reference/data_formats.md#open-interest-json`)) |
| `--strike-pct` | poll only the strikes within +/- this percent of the underlying's price (default 15; 0: every strike) |
| `--max-quote-age-sec` | see [cores](#cores) |
| `--smoke` | a check: one virtual BTO of a near-the-money call after the first full chain, and an STC two polls later |

It prints polls, poll errors, events, orders and the account at the end; the last poll error (redacted) when there
was one.

## AI traders

### traders

    ooa traders run --config FILE.json --data csv:FILE|db:DIR|synthetic[:SEED] --out DIR [--until TIME] [--prompt FILE] [--fees FILE]
    ooa traders live --config FILE.json --out DIR [--polls N] [--minutes M] [--feed opra] [--poll-seconds 15] [--strike-pct 15] [--max-quote-age-sec 60] [--prompt FILE]
    ooa traders scoreboard --dir DIR
    ooa traders kill NAME --dir DIR [--reason TEXT]
    ooa traders resume NAME --dir DIR

`run` replays the data once per enabled trader, each in its own account and folder under `--out`, then prints the
scoreboard; `live` runs them together on one Alpaca poller. **"live" means live market data with virtual fills**: no
order reaches a broker, and no trading key is used. `--prompt` defaults to
`$OOA_REPO/cpp/prompts/options_plan.md`. `kill` writes the trader's KILL file, `resume` removes it. Details:
ooa_public `docs/ai_traders.md`.

    $ ooa traders kill stub_premium --dir ~/ooa_data/traders --reason "pausing"
    stub_premium: killed (no runs, no new entries; open positions are still managed)

### cores

    ooa cores list|presets|scoreboard [--root DIR]
    ooa cores site [--out DIR] [--max-trades N] [--max-runs N] | admin [--data DIR] [--out DIR] [--root DIR]
    ooa cores add NAME [--preset P [--presets FILE] | --file core.json] [--underlyings A,B] [--cash N] [--description T] [--disabled] [--root DIR]
    ooa cores set NAME key=value ... [--allow-looser] [--root DIR]
    ooa cores check [NAME] [--file core.json] [--root DIR]
    ooa cores show|enable|disable|remove|promote NAME [--root DIR]
    ooa cores host-show | host-set key=value ... [--allow-looser] | reload-keys [--root DIR]
    ooa cores host [--root DIR] [--feed opra] [--poll-seconds 15] [--rescan-sec 5] [--snapshot-sec 300] [--minutes M] [--polls N] [--prompt FILE] [--strike-pct 15]
                   [--request-poll-seconds 240] [--request-strike-pct 0] [--request-ttl-min 45] [--max-quote-age-sec 60]
                   [--shared-feed DIR|off] [--osa-data DIR] [--osa-bars DIR|off] [--db DIR|off] [--db-keep-days 90] [--db-min-free-gb 50] [--standalone]
    ooa cores host --data csv:FILE|db:DIR|synthetic[:SEED] [--pace-ms N] [--root DIR]

Model cores: several cores (AI or fixed rules) in one host, added, removed, edited and promoted while it runs (no
restarts). `--root` defaults to `$OOA_DATA/cores`. Details: [cores.md](cores.md). `site` and `admin` write the website
exports ([website.md](website.md)).

| `host` option | Meaning |
|---|---|
| `--shared-feed` | where every poll is written for other programs (default `$OOA_DATA/feed/options`; [shared_options_feed.md](shared_options_feed.md)) |
| `--osa-data` | OSA's data folder, for open interest and prices (default `$OSA_DATA`, else `~/osa_data`) |
| `--osa-bars` | OSA's live bar feed (default `<osa-data>/market/feed`); `off`: every stock price from Alpaca |
| `--db`, `--db-keep-days`, `--db-min-free-gb` | the quote recorder's folder (default `$OOA_DATA/db`), the days kept, the free space it leaves |
| `--standalone` | no OSA files; the same as `OOA_STANDALONE=1` ([standalone.md](standalone.md)) |

`--max-quote-age-sec N` (default 60, `0`: off; also on `ooa live` and `ooa traders live`): the oldest option quote,
by the exchange's own time, that an order fills on, an entry is made on or a take profit / stop is judged on. Stock
prices get 3 times as long (they may be OSA's bars). Replays (`--data`) do not use it.

    $ ooa cores add spy_premium --preset stub_premium --underlyings SPY
    spy_premium: added (candidate); a running host starts it at its next rescan

## Keys

### keys

    ooa keys init|list|set NAME|rm NAME|check [NAME...]|info|path|source [VAR...]
    ooa keys exec [--vars A,B] [--stdin] -- PROGRAM ARGS
    ooa keys kms setup --provider aws|gcp|azure|vault|command ... | status | test | remove | providers
    ooa keys smartcard add [--smartcard-cert-id ID] [--smartcard-slot N] [--smartcard-provider MODULE]
    options: [--keys-db FILE] [--key-file FILE | --rsa-key [--rsa-passphrase-file FILE] |
             --smartcard [...] | --unlock-command "PROGRAM ARGS"] [--no-kms] [--epdb-auth-tool PATH] [--yes]

OOA's encrypted key store (an EPDB database, `~/.config/ooa/keys/ooa_keys.ehd`). `source` tells where each key comes
from (the environment or the database), never a value; `exec` runs a program with the named keys (default the
Alpaca pair): with `--stdin` as one JSON line `{"keys": {NAME: VALUE}}` on its standard input and in no process's
environment (prefer it: any process of the same user can read another's environment), else in its environment. Every option and provider: [keys.md](keys.md).

    $ ooa keys source APCA_API_KEY_ID
    APCA_API_KEY_ID  set (the keys database: alpaca username)

## Scripts

`automate/` wraps the common runs ([operations.md](operations.md#scripts)): `ooa_engine.sh demo|live`,
`ooa_ai_traders.sh demo|live|scoreboard|kill|resume`, `ooa_cores.sh list|add|remove|host|...`,
`ooa_manager.sh ensure|start|stop|status|pause|resume|plan` ([manager.md](manager.md)), `ooa_site_publish.sh`, `ooa_launcher.sh`,
`ooa_desktop_files.sh`. Every script: [../automate/README.md](../automate/README.md).
