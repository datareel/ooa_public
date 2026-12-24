# Connecting market data

Rules: [AGENTS.md](../../AGENTS.md) section 1 (rule 2: keys). References: [../operations.md](../operations.md#live-mode),
[../cli.md](../cli.md), [../shared_options_feed.md](../shared_options_feed.md), [../standalone.md](../standalone.md).

OOA reads market data only; every order is virtual. The connections, from none to the most:

| Source | Keys | Use it for |
|---|---|---|
| synthetic quotes (`ooa synth`, `--data synthetic`) | none | builds, tests, demos |
| a CSV file or the DataReel chain store (`--data csv:FILE`, `--data db:DIR`) | none | replays of recorded days |
| Alpaca option and stock snapshots (OPRA or the indicative feed) | Alpaca market data keys | live paper trading, the cores host |
| OSA on the same node (bars, news, screener, daily chain files) | none (files) | prices, news and ideas without a second feed |
| standalone feeds (Alpaca news, most actives, option contracts) | the same Alpaca keys | a node without OSA |
| open interest JSON (`--oi FILE`, `python/ooa_oi/yahoo_oi_dump.py`) | none | open interest when the feed has none |

## 1. Replays (no keys)

    cpp/bin/ooa synth --out /tmp/syn.csv --days 5 --seed 3
    cpp/bin/ooa import --csv /tmp/syn.csv --db /tmp/ooa_db
    cpp/bin/ooa run --data db:/tmp/ooa_db --journal /tmp/j.jsonl --account margin
    cpp/bin/ooa report --journal /tmp/j.jsonl

The CSV layout is ooa_public `docs/reference/data_formats.md` (quotes CSV). A live run's `--record FILE.csv` writes
the same layout, so a recorded day replays exactly.

## 2. Alpaca keys

OOA needs Alpaca **market data** keys (a free or paid Alpaca account; OOA never calls the trading endpoints). It
reads `APCA_API_KEY_ID` and `APCA_API_SECRET_KEY` from the environment, else from the `alpaca` record of OOA's
encrypted key store. The person types the values; the agent never types, prints or stores a key. Keys are never
kept in a plain text file (not in `ooa.env`, not in a `chmod 600` file). Ways the person can do it:

- **OOA's encrypted key store (the default):** `cpp/bin/ooa keys init`, then `cpp/bin/ooa keys set alpaca`; for the
  process manager and the cores host, an unlock with no terminal (KMS, vault, a command, an RSA key or a key file):
  [keys.md](keys.md);
- a node's own secrets loader: the live scripts source `$DRSECRETS` (`news` group) when it exists and the keys are
  not already set;
- in the shell that starts OOA, typed and kept in memory only: `read -rs APCA_API_KEY_ID; export APCA_API_KEY_ID`
  (and the same for the secret).

Use data-only keys. OOA as shipped trades a virtual account and needs no trading key (section 1 of [AGENTS.md](../../AGENTS.md)); a broker key, when the person makes one, should be trade-only with withdrawals and transfers off.

Check without showing them:

    cpp/bin/ooa keys source APCA_API_KEY_ID APCA_API_SECRET_KEY

## 3. A live check

    cpp/bin/ooa live --underlyings SPY --journal /tmp/live_check.jsonl --feed indicative --polls 2

It prints the polls, poll errors and events. HTTP 403 on `--feed opra` means the account has no OPRA subscription:
use `--feed indicative`. Live data comes only in market hours (9:30 AM to 4:00 PM ET); outside them the chain is
the last one of the day. The keys never appear in the journal, the recording, the logs or the screen.

Then a live engine with the API and the windows:

    automate/ooa_engine.sh live SPY,QQQ        # journal $OOA_DATA/live/journal.jsonl, recording quotes_YYYYMMDD.csv

## 4. OSA on the same node

When Open Stock Analysis runs on the node, OOA reads its files instead of paying for a second feed: the stock price
from OSA's live bars (`$OSA_DATA/market/feed/<day>/bars.jsonl`), open interest from OSA's daily chain files,
OSA's news and screener as ideas for the AI cores ([../cores.md](../cores.md)). `OSA_DATA` defaults to `~/osa_data`.
OOA only reads OSA's files, but for one small list it keeps there: the cores' underlyings
(`$OSA_DATA/market/inputs/extra_symbols.txt`), so OSA's feed and profiles cover them.

OOA in turn writes every complete options poll to the shared options feed (`$OOA_DATA/feed/options/`) with the
unusual options activity OSA reads; other programs can ask for more tickers with request files ([../shared_options_feed.md](../shared_options_feed.md)).

## 5. Standalone (no OSA on the node)

`OOA_STANDALONE=1` in `~/.config/ooa/ooa.env` (restart the process manager after changing it), or
`ooa cores host --standalone`. OOA then takes stock prices from Alpaca snapshots and runs
`automate/ooa_standalone_feeds.py` for Alpaca news, ideas and open interest ([../standalone.md](../standalone.md)).
Every call is a read-only GET with the same keys.

## 6. Open interest

Alpaca's snapshots carry no open interest. On a shared node it comes from OSA's chain files, standalone from
Alpaca's option contracts. For a single run, `python/ooa_oi/yahoo_oi_dump.py` (needs `yfinance`) writes a JSON file
for `ooa live --oi FILE`. Without open interest, the liquidity floor treats it as unknown (refused unless
`allow_unknown_liquidity`).

## 7. Done when

The live check shows polls and no poll errors, the cores host's `host.log` shows the poller started, and
`$OOA_DATA/feed/options/latest.json` updates every poll.
