# Data formats

The files OOA reads and writes besides the journal ([journal.md](journal.md)): market data CSV, orders scripts, open
interest JSON, the samples, and the DataReel chain store.

## Quotes CSV

Written by `ooa synth` and `ooa live --record`, read by `ooa run --data csv:`, `ooa import` and
`ooa traders run --data csv:` (cpp/src/marketdata/market_data.h). A header line is required; lines starting with
`#` are comments. Rows must be in time order (a row earlier than the one before stops the source with an error).

    time,kind,symbol,bid,ask,last,bid_size,ask_size,volume,open_interest
    1796653800000000000,U,SYN,0,0,100,,,,
    1796653800000000000,O,SYN261211C00090000,9.84,10.24,10.04,50,50,10,1000

| Column | Meaning |
|---|---|
| `time` | Eastern `2026-12-07T09:30:00`, UTC `...Z`, a date, or integer ns since the epoch (what the writers use) |
| `kind` | `O` an option quote (symbol = an OCC id, either form) or `U` an underlying print (symbol = the ticker) |
| `bid`, `ask`, `last` | decimal dollars; empty = 0. An underlying needs `last` (or a two-sided bid / ask, whose mid is used) |
| `bid_size`, `ask_size`, `volume`, `open_interest` | integers; empty = unknown |

A crossed quote (bid above ask) or a negative price is refused. Live records also carry the last trade's size and its
aggressor side, which the CSV does not keep.

## Orders script

Written by `ooa order`, read by `ooa run --orders` (cpp/src/trading/session.h). A header line, `#` comments.

    time,intent,symbol,qty,type,limit,tif,tag,decision,stop
    1796655600000000000,BTO,SYN261211C00100000,2,market,,DAY,,why=first trade,
    1796657400000000000,COMBO,BTO:SYN261218C00100000*1|STO:SYN261218C00105000*1,1,limit,1.2,DAY,,,

| Column | Meaning |
|---|---|
| `time` | when the order is submitted (as above) |
| `intent` | `BTO`, `STO`, `BTC`, `STC`, or `COMBO` |
| `symbol` | an OCC id; for `COMBO` the legs `INTENT:SYMBOL*RATIO` joined by `|` |
| `qty` | contracts (combos: number of combos) |
| `type` | `market`, `limit`, `stop`, `stop_limit` (empty: limit when a limit is given) |
| `limit` | dollars; for a combo the net per share, a debit positive and a credit negative |
| `tif` | `DAY` (default) or `GTC` |
| `tag` | free text kept with the order |
| `decision` | `key=value;key=value`: the inputs recorded with the order in the journal |
| `stop` | the stop price (stop and stop limit) |

An order with the same time as a quote runs before that quote and sees the quote before it.

## Open interest JSON

Alpaca's option snapshots carry no open interest. `ooa live --oi FILE.json` sets it from a file
(cpp/src/marketdata/oi_import.h), in any of these shapes (keys are normalized to the compact OCC form):

    {"AAPL250117C00190000": 1234, ...}
    {"calls": [{"contractSymbol": "...", "openInterest": 1234}], "puts": [...]}
    [ <either of the above>, ... ]

`python/ooa_oi/yahoo_oi_dump.py TICKER ... --out FILE.json [--expiries 4]` writes the first shape from Yahoo option
chains (needs the yfinance package; open interest changes once a day, so one run before the open is enough).

## Samples

| File | What |
|---|---|
| `data/samples/fees.cfg` | a typical retail fee schedule ([config.md](config.md#fee-schedule)) |
| `data/samples/occ_symbols.txt` | OCC symbols in both forms (test data) |

## OCC symbols

`ROOT` (1-6 characters, A-Z and 0-9) + `YYMMDD` + `C` or `P` + the strike x 1000 in 8 digits. The 21-character
form pads the root with spaces (`AAPL  250117C00190000`); the compact form does not (`AAPL250117C00190000`, as
Alpaca writes). OOA reads both and writes the compact form in journals and APIs. An adjusted root with a trailing
digit (`AAPL1`) keeps the ticker without it as its underlying; `SPXW`, `NDXP`, `RUTW` and `VIXW` settle on `SPX`,
`NDX`, `RUT` and `VIX` (cpp/src/core/occ.h, contract.cpp).

## The chain store

`ooa import` writes a DataReel 7.5.2 store in a folder (cpp/src/store/chain_store.h):

| File | What |
|---|---|
| `quotes.gxd` | gxDatabase: one fixed-size record per market record (symbol, underlying, time, sequence, bid, ask, last, sizes, volume, open interest, kind) |
| `by_contract.btx` | gxBtree keyed by (symbol, time, sequence): the padded 21-character OCC id, or `=` + the ticker for an underlying |
| `by_time.btx` | gxBtree keyed by (time, sequence) for replay in time order |

The sequence is the import count, so records with the same time replay in import order. The records use native
types (the 64-bit engine, native types, as osa_prod builds DataReel): read the store on the kind of host that wrote
it. Queries: the latest quote of a contract at a time, an underlying's chain at a time, a time range
(`ooa quote`, `ooa chain`, `ooa clock`, `ooa run --data db:`).
