# Changelog

OOA was built in phases on 11/27/2026, each on its own branch stacked on the one before, pushed to the project's
private git server, each passing its gate (no compiler warnings, every test suite green) before the next started. Master was
fast-forwarded to phase 5 (9fc4ad1) and then to phase 7 (6c23938). The branches are kept.

## 2026.001-beta2 (12/24/2026)

The version is in `version.txt`. New on 12/24/2026 (commit 9f2267a):

- **The option quote database is replicated on the backup node:** today's records every minute, the closed days once a
  night with their fingerprints compared; the node that takes over builds the day from them, and `pull` brings home
  what it recorded. Off until `backup_host` is set in `ooa_manager.json` ([manager.md](manager.md)).
- **The price time of OSA's bars:** the bars' real length is used (5 minutes, not 1), so a stock price is no longer
  stamped up to 4 minutes too old; gaps and stray bars do not change the length ([cores.md](cores.md)).
- **The website export** no longer holds a rules core's own description, its reasons or its plan texts
  ([website.md](website.md)).
- **A news item counts once:** items that OSA's news feed repeats after a switch are dropped, and an AI core's context
  counts each item once.

It also has everything merged after 2026.001-beta1 (12/11/2026, fe366ef); the rows below describe the larger parts.

## Branches

| Phase | Branch | Commit | What it added | Test suites |
|---|---|---|---|---|
| 0 | phase0-skeleton | 6cabd9e | the C++17 skeleton on DataReel 7.5: OCC ids, contracts, SimClock, the event queue | 3 |
| 1 | phase1-pricing | 1624825 | BSM and Greeks, American binomial (CRR, Leisen-Reimer, cash dividends), implied vol, expiry / rate / dividend inputs | 5 |
| 2 | phase2-eod-replay | f05c85c | data sources, the DataReel chain store, orders and fills, the ledger, expiry, the journal, the CLI | 10 |
| 3 | phase3-trading-rules | 39e6c95 | Reg T margin, stops and GTC, all-or-none combos, early assignment, reports | 12 |
| 4 | phase4-live-paper | 5d8989b | Alpaca OPRA snapshots, the live clock, the HTTP JSON API, restart recovery | 13 |
| 5 | phase5-analysis-ui | 9fc4ad1 | vol surface, Greek attribution, what-if, the strategy hook, the web page | 14 |
| 6 | phase6-manual-trader | b6c8a7f | the C++ windows in osa_prod's style: launcher, Manual Trader, Portfolio, Vol Surface; preview / replace endpoints | 16 |
| 7 | phase7-ai-traders | 9f60a75 | the AI options traders: backends, risk gate, decision records, scoreboard, AI Traders window | 17 |
| 7 | phase7-ai-traders | 6c23938 | `automate/ooa_desktop_files.sh` (GNOME entries) | 17 |
| docs | docs-set | 9809ead | this documentation set | 17 |
| cores | model-cores-20261202 | ee92503 | model cores: a registry (production / candidates), one host running several cores, hot add / remove / enable / disable / edit / promote ([cores.md](cores.md)) | 17 |
| docs split | docs-split-20261202 | 62b05da | the OSA docs split: ooa_prod `docs/` keeps the build / run / maintain essentials, the full set (this folder) lives in ooa_public ([DEVELOPMENT_MODEL.md](DEVELOPMENT_MODEL.md)) | 17 |
| icons | ooa-site-style-icons-20261208 | c765ea9 | every OOA logo from the ocacore.com site style icons: docs/images/ooa_icon, the C++ window icons, the GNOME entries, the web monitor favicon, the Tk window icons (`tk_root`) | 17 |
| loss fixes | ooa-loss-fixes-20261214 | 7d882ab | the 12/14/2026 trade retrace fixes as core.json settings, each off at its legacy value: `last_entry`, `flat_by`, `tp_sl_basis`, `exit_style` mid_walk, `combo_width_cap` (fill simulator), `credit_stop_max_ratio`, `prompt_notes`; rules `daily_trend`, `require_60m` ([core_settings.md](core_settings.md)) | 23 |
| simulator findings | sim-findings-20261222 | e41c2b8 | fixes for what the offline simulator found (12/22/2026): Alpaca's quote time is kept; no fill, entry, take profit or stop on a quote older than `--max-quote-age-sec` 60 (live; replays off); a core decides on the complete poll; no same-day expiry entry after the expiry close time; the exit of a partly filled entry sells what was filled and cancels the rest; an entry still unfilled at its expiry close or `flat_by` time is cancelled; the host log says when a name's option quotes go stale and come back ([cores.md](cores.md)) | 23 |
| cores without a restart | hot-reload-20261223 | 45b18f7 | a removed or disabled core drains (no new entries, what it holds is managed to its exit) before it stops; core.json edits are checked first and refused whole when wrong; looser limits only in writing; `changes.jsonl`; `ooa cores set` and `check`; the host's own settings (`host_settings.json`, `host-set`) and keys (`reload-keys`) change while it runs; the site publisher and the manager keep their last good settings ([cores.md](cores.md)) | 23 |
| premium budget, far chain | premium-budget-20261223 | 81d5d05 | a premium budget in the risk gate (`max_period_premium`, `premium_period_months`, `max_open_premium`, `long_options_only`), kept across restarts; `far_chain`: a core's own request for options beyond the common poll | 23 |
| recovery fix | recovery-fix-20261223 | 81d5d05 | a host killed between a fill and the next snapshot: recovery compares the books with the last snapshot at the snapshot's place in the journal and replays the later fills on top (before, the core refused to start); a new core killed before its first snapshot starts from its fills | 23 |
| far quotes every poll | far-every-poll-20261223 | c0fc316 | a core's far chain is asked after every common poll (before: every second one, so its quotes were about 50 s old at a decision), on its own thread, so a slow answer never holds up the common poll | 23 |
| options database replication | options-db-replication-20261224 | 0194c55 | the option quote database on the backup node: today's records every minute, the closed days once a day, `adopt` at a takeover, `pull` at a failback (`automate/ooa_db_backup.sh`, `ooa db count` and `rebuild`, the manager's `backup_*` settings; [manager.md](manager.md)) | 25 |
| price time of OSA's bars | price-age-private-export-20261224 | 9f2267a | OSA V2 writes 5 minute bars and the poller took each for a 1 minute bar, so a stock price was stamped up to 4 minutes too old: the interval now comes from the file (one for all symbols, so gaps and stray bars do not change it), a forming bar is never stamped later than it was seen ([cores.md](cores.md)) | |
| private rules in the website export | price-age-private-export-20261224 | 9f2267a | `ooa_site.json` no longer holds a rules core's own description, its trade, run and plan exit reasons ([website.md](website.md)) | |

The live smoke run (11/27, OPRA, after the early close): 4 polls of SPY and QQQ, no poll errors, 41,272 quote
events; a virtual BTO of the SPY 11/30 729 call filled at the 3.90 ask and the STC at the 3.84 bid; recovery
matched the journal.

## Merges not in the table above

The table lists the phases and the branches that wrote their own row. These were merged to master as well:

| Date | Commit | What it added |
|---|---|---|
| 12/02/2026 | 1642c10 | OSA's news items read into `$OOA_DATA/news/osa` (`automate/ooa_osa_news.sh`) |
| 12/03/2026 | 14adf0a | the website export, the process manager ([manager.md](manager.md)), AI policy cores, the validation data |
| 12/03/2026 | 07b5a8d | the private admin export ([website.md](website.md)) |
| 12/03/2026 | a04350c | open entries keep their management across a restart; expiry-day close |
| 12/03/2026 | 1731b2a, fddc99f | AI cores choose their own underlyings, with OSA's screener and news in the context |
| 12/03/2026 | 8340f4c, e1db634 | open interest from OSA's chain files; stock prices from OSA's bars |
| 12/03/2026 | b7ff92a, 33e9772, 9ee9e67, b7c1675 | the shared options feed, the unusual options activity, near-the-money strikes only, the slower request cycle ([shared_options_feed.md](shared_options_feed.md)) |
| 12/03/2026 | 380a5d0 | the live quote recorder |
| 12/04/2026 | fb8b2cb, fe12056 | a snapshot of every core's books every 5 minutes; a faster poller and sessions |
| 12/04/2026 | 762aebe | the standalone feeds, off ([standalone.md](../ooa_prod/docs/standalone.md)) |
| 12/06/2026 | 6e9732d, 1f02c93, a0f84dc | the AI trader looks at more names, may trade shares, and reads OSA's price history and stock signals |
| 12/09/2026 | 26ee252, 3b9c18a, 6605a26, 5a71612 | GPL v3 or later with the NOTICE terms; source code only; the scope of the license |
| 12/11/2026 | 1d75182 | the review fixes |
| 12/11/2026 | 1e4f686, fc964cd | the key store's drsecrets unlock; `test_keys` without EPDB |
| 12/11/2026 | ed8557e | NYSE early closes: settlement at 1:00 PM, the expiry-day close at 12:30, no plan after the close, the manager's stop at 1:15 PM |
| 12/14/2026 | 21a3e4c | take profit and stop judged only on real quotes; a close with no quote waits and is tried again |

## 2026-12-24 (the Python twin at ooa_prod 9f2267a, branch prod-match-20261224)

- The version is 2026.001-beta2 in both (`version.txt`), like ooa_prod; its `ooa_prod/` copy is ooa_prod 4920a49.
- Every change of the 12/14 to 12/23/2026 rows above is in the Python version too, with tests (`python/tests/
  test_production_updates.py`, `test_host_changes.py`) and new cases in the parity gates; also the NYSE early closes
  (1:00 PM: the session, the expiry close, PM settlement, no new plans after the close) and OSA's price indicators in
  the AI trader's context (`technicals`), which the twin did not have.
- Two later fixes of ooa_prod (12/24/2026) are in both versions, in production since 6:26 PM ET that day: the
  price time of OSA's 5 minute bars (each was taken for a 1 minute bar, so a price was stamped up to 4 minutes too old;
  [cores.md](cores.md)), and a rules core's own
  description and reasons are left out of the website export ([website.md](website.md)).
- Every parity gate passes against ooa_prod and its public copy: 10,447 core, 9,600 order and 1,533 pricing cases, 400
  sessions, 48 trader and 300 live scenarios, 166 checks of the cores host, 1,743 API requests, 0 differences; 132 Python
  tests.
- The Python version only writes OSA's watch list (`extra_symbols.txt`) when `OSA_DATA` is set by name. ooa_prod also
  writes it in the default folder. The tests and the parity gates set every data folder to a scratch path.
- Only in ooa_prod: the replication of the option quote database (`ooa db count` and `rebuild`, the manager's `backup_*`
  settings, `ooa_db_backup.sh`). The part of that change about the news is in both: an item counts once.
- A core with a `broker` block is refused by the Python version: it has no order code.
- `ooa_prod_staging_sync.sh` takes a private cuts file (`--cuts`) for what stays out of the public copy, and
  `public_release_check.sh` looks for its words.

## 2026-12-09 (public release prep, branch public-release-prep-20261209)

- DataReel 7.5.2 vendored in ooa_prod (was 7.5); the `ooa_prod/` copy resynced from that branch.
- Review fixes, in ooa_prod and the Python twins with tests: the local HTTP API answers a field of the wrong type with
  a 400 instead of stopping (the accept loop ended on the error), and its web folder serves only its own files (a
  path like `//etc/passwd` became absolute); the AI traders' risk gate counts shares against short calls once and in
  contracts (STO 2 calls on 100 shares, or a second short call, passed as covered); key redaction and the command
  placeholders cannot loop; a load-dependent snapshot test made deterministic.
- Public tree: the owner's name, the web host and git host names are out of this repo's own files (they were already
  out of the copy); `automate/public_release_check.sh` checks the whole tree for the private name list, key
  material and binaries before anything is published.

## 2026-12-03 (ooa_prod master 380a5d0)

- Python port step 2: `ooa.core` (OCC symbols, contracts, calendar and Eastern time, clock, event queue) with the
  core parity gate, 10,302 cases byte-equal with ooa_prod's C++.
- Port step 2 finished (12/04): pricing's expiry cutoff, years to expiry, dividend schedule and the vol surface
  (`ooa.pricing.vol_surface`), surface parity gate 870 cases byte-equal.
- Port step 3 (12/04): `ooa.marketdata` (records and CSV, replay sources, the seeded synthetic generator, Alpaca
  snapshot parsing, open interest imports) and `ooa.core.money`; market data parity gate 1,435 cases byte-equal.
- Port step 3 finished (12/04): `ooa.store`, the chain store on SQLite with ooa_prod's record layout, orders and
  queries; store parity gate 120 stores byte-equal against the DataReel store.
- Port step 4a (12/04): `ooa.portfolio` (the ledger and Reg T strategy-based margin), portfolio parity gate 1,000
  cases byte-equal.
- Port step 4b (12/04): `ooa.trading.orders` (orders, fills at the ask / bid, combos, stops, liquidity floor, fees),
  orders parity gate 6,600 cases byte-equal.
- Port step 4c (12/04): `ooa.trading.session` (the virtual trading engine) and `python3 -m ooa.trading.run`, with
  `ooa.core.json_writer`; session parity gate: 400 replays whose journals are byte-identical to ooa_prod's `ooa run`.
- Port step 5a (12/04): `ooa.portfolio.analytics` (model value, Greek attribution with vanna and volga, what-if
  grids), `ooa.trading.recovery` (restart recovery from the journal, `python3 -m ooa.trading.recovery`) and
  `ooa.trading.report` (`python3 -m ooa.trading.report`); analytics parity gate 3,400 cases (22,131 numbers)
  byte-equal; recovery / report gate: 2,472 runs of ooa_prod's `ooa recover` and `ooa report` on journals as written
  and damaged (cut, torn, dropped fills and settlements, changed snapshots, no start record) byte-identical in output
  and exit code.
- Port step 5b (12/04): `ooa.trading.strategy` (the strategy hook, the options read and the example flow strategy;
  `python3 -m ooa.trading.run --strategy flow[:T1,T2]`), `ooa.trading.ticket` (the payoff at the horizon) and the
  session's helpers for the windows and the API: preview, replace, the model book and its Greeks, submit / cancel
  now, snapshot now, restore after a restart, the recent journal lines. The session gate now attaches the flow
  strategy to a third of its replays (journals byte-identical); the new session helpers gate runs ooa_prod's Session
  with the same probes (in the hook and between partial runs) and restarts from cut journals: 600 runs, answers
  and journals byte-identical; the session gate's 400 replays (16,382 lines) byte-identical.
- Port step 5c (12/04): `ooa.agents`: the model backends (stub, claude_code, command, api), the AI trader (context
  files, the options_plan/1 decision, the risk gate, take profit / stop / expiry-day close, outcomes, lessons,
  playbook, AI policy and watch list with OSA's screener ideas and news), the scoreboard, replays and
  `python3 -m ooa.agents.traders run|scoreboard|kill|resume`; `ooa.agents.njson` writes JSON the way nlohmann does
  (its grisu2 digits, which are not always the shortest). Traders gate: ooa_prod's `ooa traders run` and the
  Python on the same configs (the stub's styles and a scripted model through the command backend) write
  byte-identical trader folders (25 scenarios, 5,804 files).
- Port step 5d (12/04): model cores, `ooa.agents.cores` (the registry, the host that runs every enabled core in
  its own session thread, resumes journals, applies core.json edits, moves removed cores out) and
  `python3 -m ooa.agents.cores_cli` (list, presets, show, add, enable, disable, remove, promote, scoreboard, site,
  admin, host); `ooa.agents.site_export` (ooa_site.json and ooa_admin.json). The Python host replays recorded or
  synthetic streams; live Alpaca polling stays in ooa_prod's host until the live poller is ported (with the API
  and windows). Cores gate: the registry commands, two host runs per root (the second resumes and applies an edit) and the exports
  byte-identical with ooa_prod's.
- Port step 6a (12/04): `ooa.api.http_api` (the local HTTP JSON API: account, positions, orders, quotes, chain with IV
  and delta, vol surface, what-if, Greeks, history, attribution, activity, payoff; orders, cancels, previews and
  replaces; the web folder) and `python3 -m ooa.trading.run ... --api-port P [--web DIR] [--hold N]`;
  `ooa.trading.strategies` (verticals, straddles, strangles, condors, calendars, the legs text); the session keeps
  its end-of-day history and close states. API gate: 40 replays served by ooa_prod and by the Python, 1,417 requests
  with byte-identical HTTP responses, journals and summaries.
- Port step 6b (12/04): live data: `ooa.marketdata.alpaca_live` (the Alpaca poller: OSA's bar feed for prices,
  batched stock snapshots, the strike window widened to held strikes, requested names on the slow cycle, the shared
  options feed), `ooa.marketdata.options_activity` (unusual options activity for OSA), `ooa.store.quote_recorder`,
  the session's live clock, and the cores host polling live (`python3 -m ooa.agents.cores_cli host` without
  --data); `ooa.core.cxxsort` sorts as libstdc++'s std::sort does (ties in the same order as the C++). Live data
  gate: 60 scenarios of canned Alpaca answers and scripted clocks: every HTTP call, record, error and counter, the
  shared feed and activity files and the recorder's rows identical with ooa_prod's.
- Port step 6c (12/04): the Tk windows (`ooa.gui`: launcher, Manual Trader, Portfolio, Vol Surface, AI Traders), the
  C++ windows' layouts, columns, formats, charts and actions; `--dump` text and `--snapshot` PNGs (side by side
  with the C++ windows in ~/ooa_screenshots/python_tk on the workstation). This completes the port: every ooa_prod
  module has its Python twin in ooa_public.
- 12/04 evening: the twins of ooa_prod 762aebe (the C++ performance update, the 5-minute snapshots, the standalone
  feeds): the cores host's `--snapshot-sec 300` (snapshot_all / snapshot_due, a core busy in a model run written
  when it ends), `OOA_STANDALONE=1` / `--standalone` (its own Alpaca ideas, news and open interest; no OSA bars), the
  poller's once-a-poll bars read and latest.json, the invariant check only after a change, and the API refusing
  requests that are not this host's own (403: Host, Origin, Content-Type). Gates re-run on the new C++: session
  helpers 200, API 20 replays (833 requests with the 403 cases), traders 7 (a third standalone), cores 36 checks,
  live data 60: all identical. ooa_standalone_feeds.py itself is Python (in the ooa_prod/ staging copy).

- Website: the production core posts its trades, results, validation and confidence to https://ocacore.com/options/,
  with the private admin export for the admin page and User Login ([website.md](website.md)).
- Process manager `ooa_manager` (cron ensure, DRCM gate, 9:30 AM to 4:15 PM ET) ([manager.md](manager.md)).
- AI policy cores: the AI writes its plan, its risk policy and its watch list (any underlyings, up to 40), learns from
  its closed trades; OSA's screener and news as ideas; restart-safe entries; expiry-day close ([cores.md](cores.md)).
- No duplicate data feeds: underlying prices from OSA's bar feed, open interest from OSA's chain files, the shared
  options feed and unusual options activity for OSA, near-the-money strike window kept wide enough for held legs
  ([shared_options_feed.md](shared_options_feed.md)).
- The quote recorder: one sample a minute into a DataReel chain store per day, 90 days, replayable.

## Details

The notes written as each phase finished (the guides in this folder are the current description).

### Phase 0: the C++17 skeleton (11/27/2026)

Open Options Analysis starts with a virtual options trader. Phase 0 is the base everything else sits on: one
contract id, one clock and one event queue, so a recorded session replays exactly.

What is built (`cpp/src/core`):

- **OccSymbol** (`occ.h`): root, expiry, call/put, strike (thousandths of a dollar). Parses the 21-character OCC
  form (`AAPL  250117C00190000`) and the compact form Alpaca uses (`AAPL250117C00190000`), formats both, rejects bad
  lengths, characters, dates (Feb 30, non-leap Feb 29) and strikes.
- **Contract** (`contract.h`): multiplier, exercise style (American/European), settlement (physical/cash).
  `default_contract()` makes the index roots (SPX, SPXW, XSP, NDX, RUT, VIX, ...) European and cash settled, and
  everything else American and physical; an adjusted root (`AAPL1`) keeps `AAPL` as the underlying.
- **SimClock** (`clock.h`): replay mode jumps to the next event and never goes backward; live mode follows the wall
  clock (UTC) and sleeps until an event's time. The wall clock and sleep are injectable for tests.
- **EventQueue** (`event_queue.h`): quote updates, order submissions and timers in one queue ordered by
  (timestamp, push sequence), so events at the same time run in the order they were queued. `run_events()` drives
  the clock; an event scheduled in the past runs at now, after what is already queued.
- Time and prices are integers (ns UTC; 1/10,000 dollar) for exact replays.

Tests (`cpp/tests`, 18 cases): OCC round trips and malformed input, contract defaults, queue order and
determinism (a shuffled 200-event session with handler-scheduled events gives the same trace twice), clock modes,
and DataReel 7.5 (a gxDatabase record and a gxBtree of 600 OCC keys that walks in OCC order).

Build: see `cpp/README.md`. Virtual only: no broker connection and no keys in Phase 0.

### Phase 1: pricing (11/27/2026)

`cpp/src/pricing` (see its README.md): Black-Scholes-Merton with closed-form Greeks; an American binomial tree (CRR
and Leisen-Reimer) with a continuous yield and escrowed cash dividends; implied volatility (Newton on vega with a
Brent fallback, Brent for American); expiry cutoffs in Eastern time with the AM/PM settlement flag now on
`Contract` (`settle_time`); a rate curve and a dividend schedule. Core gained `calendar.h` (civil dates, weekday,
US Eastern time with DST).

Tests: test_pricing (14 cases: Hull's 4.76/0.81 BSM example, Hull's Greeks example, the 5-step American put 4.49
and the cash dividend put 4.44, parity on 240 points, IV round trips on 350 points) and test_calendar (5 cases).

### Phase 2: EOD replay MVP (11/27/2026)

A whole virtual trading session replays from recorded or synthetic quotes, deterministically.

- **Market data** (`src/marketdata`): `MarketDataSource` with `CsvReplaySource` (CSV, format in market_data.h),
  `SyntheticSource` (seeded random walk + BSM-priced quotes; own RNG so it is identical on every platform),
  `VectorSource` (in memory) and `DbReplaySource` (the store).
- **Chain store** (`src/store`): DataReel 7.5 `gxDatabase` records with two `gxBtree` indexes, by (OCC id or
  ticker, time, seq) and by (time, seq); importer, latest quote at a time, chain snapshot, time-ordered replay.
- **Orders and fills** (`src/trading/orders.h`): single leg BTO/STO/BTC/STC, market or limit, DAY; states
  New/Accepted/Rejected/PartiallyFilled/Filled/Cancelled/Expired. Fills buy at the ask and sell at the bid (never
  the mid), with slippage ticks, a displayed-size cap and a liquidity floor (open interest, volume) for opening
  orders; market orders are rejected with no quote or a zero bid. Fees from a gxConfig file (data/samples/fees.cfg).
- **Ledger** (`src/portfolio`): double-entry in integer Price units (cash, positions at cost, capital, realized,
  fees), FIFO lots, realized P&L; positions marked to the mid, or to a BSM model price flagged "model".
- **Session** (`src/trading/session.h`): cash account buying power (short puts cash secured, short calls covered),
  DAY orders expire at the close, expiry processing (auto-exercise / assignment at $0.01 in the money, 100 shares per
  contract; index options cash settle; OTM expire worthless), end-of-day snapshots, invariants after every event.
- **Journal**: JSONL in OSA's ledger shape (`{"time": <ET>, "event": ..., ...}`, Python json.dumps spacing), every
  order, fill and lifecycle event, with the order's `decision` inputs.
- **CLI** (`cpp/bin/ooa`): synth, import, clock, quote, chain, order, run, account, positions, pnl.

    ooa synth --out /tmp/syn.csv --days 5
    ooa import --csv /tmp/syn.csv --db /tmp/ooadb
    ooa order --orders /tmp/orders.csv 2026-12-07T10:00 BTO SYN261211C00100000 2 --decision "why=test"
    ooa run --data db:/tmp/ooadb --orders /tmp/orders.csv --journal /tmp/j.jsonl --fees data/samples/fees.cfg
    ooa positions --journal /tmp/j.jsonl

Gate: golden scenarios with hand-computed cash/positions/P&L (long call exercised, short put assigned, partial fill
then cancel, rejections, liquidity floor, DAY expiry, index cash settlement, OTM expiry, covered call), ledger
invariants after every event, byte-identical journals for the same input (memory vs CSV vs DataReel store, and
reruns). ctest: 10 suites.

Simplifications (documented, to revisit): expiry settles on the last underlying print at or before the cutoff (AM
settlement really uses the opening prints); early closes and holidays are not modeled; an order at the same
timestamp as a quote sees the quote before it.

### Phase 3: trading rules (11/27/2026)

- **Reg T margin** (`src/portfolio/margin.h`, `--account margin`): naked calls/puts by the CBOE formula (premium +
  max(20% x S - OTM, 10% x S or K); 15% for broad indexes), vertical and calendar spreads at their max loss (debit
  spreads 0), iron condors at the larger side, straddles/strangles (larger requirement + the other premium),
  covered calls 0, stock 50% initial / 25% (long) or 30% (short) maintenance. Buying power = equity - long option
  value - initial requirement - working orders; every opening order is checked against buying power after it
  fills; a `margin_call` event when equity - long options < maintenance at a close.
- **Orders**: stop (buy when the ask reaches the stop, sell when the bid does), stop limit, GTC; multi-leg combos
  (verticals, straddles, strangles, iron condors, calendars: `src/trading/strategies.h`) filled all or none at
  the net of the legs' ask/bid, with a net limit (debit > 0, credit < 0); short-leg combos need a margin account.
- **Early assignment** (`--early-assignment P_DEEP,P_DIVIDEND,SEED`, `--dividends T:DATE:AMT`): at each close,
  short American options in the money are assigned contract by contract with a seeded RNG: p_dividend for a call
  whose time value is below a dividend going ex the next weekday, p_deep_itm when the time value is below $0.05.
- **Snapshots and reports**: an end-of-day snapshot every weekday close while positions are open; `ooa report`
  prints equity, realized/unrealized P&L, fees and fills per day, the change, the largest drawdown and the order
  outcomes.

Gate: margin golden tests (naked put 1700, naked call 1100/3100, SPX 15% 72000, spreads 500/1000/0, calendar 0,
condor 1000, straddle 2600, strangle 1200, covered call 0 + stock 5000/2500, short stock 5000/3000), session tests
with hand-computed buying power (8289.35), a margin call (excess -12103.25), stops, GTC, all-or-none combos,
early assignment before a dividend (cash 110004.35) and a seeded deterministic assignment run, the daily report.
ctest: 12 suites.

### Phase 4: live paper trading (11/27/2026)

- **Alpaca OPRA snapshots** (`src/marketdata/alpaca.h`): the option snapshots and the underlying's stock
  snapshot, polled on a DataReel `ThreadPool` worker over DataReel's `gxsHTTPClient` (the same endpoints and query
  as osa_prod's options_flow / alpaca_contracts), paged, pushed into the session's event queue. Keys only from
  `APCA_API_KEY_ID` / `APCA_API_SECRET_KEY` (`source automate/drsecrets.sh news`), sent as headers, never
  printed or written; poll errors are redacted. Each record is stamped when it was received.
- **Aggressor side**: each snapshot's latest trade against its latest quote (`B` at/above the ask, `S` at/below the
  bid, `M` between), on the live records (an approximation: the latest quote, not the quote at the trade).
- **Open interest**: Alpaca has none; `--oi FILE.json` loads it (`src/marketdata/oi_import.h`), and
  `python/ooa_oi/yahoo_oi_dump.py` writes that file from Yahoo with yfinance (a Yahoo session in C++ is not
  practical).
- **Live clock**: `SessionConfig::live` runs the same engine on the wall clock; the run ends when the feed does.
- **HTTP JSON API** (`src/api/http_api.h`): account, pnl, positions, orders, clock, quote, chain; POST order
  (single or legs) and cancel; static files for the UI. Plain HTTP bound to 127.0.0.1 (a local monitor over
  virtual orders).
- **Restart recovery** (`src/trading/recovery.h`, `ooa recover`, `ooa live --resume`): the journal is replayed
  through the same ledger calls (deposit, fills, combo legs, exercise / assignment / cash settlement / expiry), the
  working orders are rebuilt, and the books must match the last snapshot exactly before a resumed session starts.
- **CLI**: `ooa live --underlyings SPY,QQQ --journal J --record R.csv [--api-port P] [--polls N | --minutes M]
  [--smoke] [--resume]`, `ooa recover --journal J`. A recorded CSV replays with `ooa run --data csv:R.csv`.

Gate: offline tests (test_live: snapshot parsing and paging with canned answers, OI import, key redaction, a
live-clock session on the poller with the API served over a real loopback socket, the API router, recovery that
rebuilds cash/positions/P&L/fees exactly, resumes a working GTC order and catches a tampered snapshot); the
network test is skipped when the keys are absent. Live smoke (11/27, after the early close, OPRA feed): 4 polls of
SPY and QQQ, 0 poll errors, 41,272 quote events recorded; a virtual BTO of the SPY 11/30 729 call filled at the
3.90 ask and the STC at the 3.84 bid (-6.00, fees 1.30); `ooa recover` matched the journal's snapshot.

Known limits: early closes (11/27 closed at 1:00 PM) and holidays are not modeled; a market order after the close
fills on the last quote.

### Phase 5: analysis and the web UI (11/27/2026)

- **Vol surface** (`src/pricing/vol_surface.h`, `ooa surface`, `GET /api/surface`): IV by strike for each expiry
  from two-sided mids (out-of-the-money side; BSM as the European approximation), linear in log-moneyness within an
  expiry, total variance linear in time across expiries (flat vol beyond the ends), and a calendar arbitrage check.
- **Greek P&L attribution** (`src/portfolio/analytics.h`, `ooa attribute`): delta, gamma, vega, theta, rho, vanna,
  volga and a residual that makes the parts sum to the model's total exactly; small moves leave a small residual.
- **What-if scenarios** (`ooa whatif`, `GET /api/whatif`): the book repriced on a grid of spot shifts (percent)
  and vol shifts (points), some days forward.
- **Strategy hook** (`src/trading/strategy.h`): a C++ `Strategy` receives every event and places virtual orders
  through a `StrategyContext`; `attach_strategy()` works for replay and live (`--strategy flow[:T1,T2]`). The
  example `FlowStrategy` uses OSA-style options reads (`options_read()`: call/put volume, ratio, put share,
  near-the-money volume, busiest strikes, heavy_calls / heavy_puts / balanced / thin, the near-expiry read) and
  records every read in each order's decision (open interest change, tape side and short interest are "unknown"
  until OOA has them).
- **Web UI** (`cpp/web/index.html`): account cards, positions, the chain (bid/ask/volume/IV by strike for an
  expiry) with the smile, the what-if grid and the orders, refreshed every 5 seconds from the API. Serve it with
  `ooa live ... --api-port 8787 --web cpp/web` or over a replay with `ooa run ... --api-port 8787 --web cpp/web
  --hold 0`, then open http://127.0.0.1:8787/?u=SPY. No external scripts or fonts.

Gate: test_analysis (a known skewed surface recovered from BSM-priced quotes within 2e-4 of its vols, total
variance interpolation 0.285774 at t = 0.3 between 0.20 and 0.30 smiles, flat extrapolation, the calendar check;
attribution parts + residual = total to 1e-9, residual under 1% of the total for a 1-day / 1.5% / 1-point move,
portfolio sums; what-if signs; the options read tags; the flow strategy's entry with its decision record and its
+50% exit; the surface / what-if endpoints and the UI page), plus CLI checks of surface, whatif, attribute, run
--strategy and the API/UI over HTTP. ctest: 14 suites, 0 compiler warnings.

### Phase 6: C++ windows and the app launcher (11/27/2026)

The same way osa_prod builds its windows: wxWidgets 3.3.4 (the static EPDB build, `~/3plibs/wxWidgets-3.3.4_epdb_rhel10`,
or `-DOOA_WX_CONFIG=`), the launcher copied from osa_prod's `cpp/osa_launcher` (tiles from a plain text config,
`automate/ooa_launcher.example.cfg` -> `~/.config/ooa/ooa_prod_launcher.cfg`), and osamon's view helpers copied to
`cpp/src/gui/view_common.*` (colours, cards, messages). Nothing links into OSA's programs. The windows talk to a
running ooa engine over its 127.0.0.1 API, so every order goes through the engine's order manager, fill simulator
and journal (virtual only).

- `automate/ooa_engine.sh demo` (a held replay on synthetic quotes with sample positions, margin account) or
  `automate/ooa_engine.sh live SPY,QQQ` (Alpaca OPRA, keys via drsecrets.sh news); API on 127.0.0.1:8787.
- `automate/ooa_launcher.sh`: tiles for the Manual Trader, Portfolio, Vol Surface, the web monitor and the engines.
- **ooa_manual_trader**: the chain (bid/ask, sizes, volume, OI, IV, delta for calls and puts by strike; click a
  bid to sell, an ask to buy), the ticket (legs, quantity, market/limit/stop/stop limit, DAY/GTC, templates:
  vertical, straddle, strangle, iron condor, calendar), Preview (estimated fills at bid/ask, fees, cash, buying
  power and requirement before/after, the book's Greeks after, max profit/loss, breakevens, the payoff chart),
  Submit with a confirmation, working orders (cancel, modify = cancel/replace), positions (close), activity.
- **ooa_portfolio**: account cards, positions with Greeks and book totals, daily P&L with an equity line,
  Greek attribution since the last close, the book's payoff.
- **ooa_vol_surface**: smiles by expiry with the calendar check, the book's what-if grid (spot x vol, days forward).
- New API endpoints: POST /api/preview, POST /api/replace; GET /api/greeks, /api/history, /api/attribution,
  /api/activity, /api/payoff; /api/chain adds IV and delta. Payoff math: `src/trading/ticket.h`.
- Each window takes `--port=N`, `--underlying=T` and `--snapshot=FILE` (the window's pixels to a PNG, then exit).
  Headless check: `dbus-run-session -- mutter --headless --wayland --virtual-monitor 1600x1000 -- <script that
  sets GDK_BACKEND=x11 and runs the window>` (Xwayland; a pure Wayland grab comes out blank).

Tests: test_ticket (payoff math for long calls, verticals, condors, straddles, calendars; preview, replace and the
window data endpoints with hand-checked values) and test_gui_start (each window's --help, the launcher's --list /
--check on the example). ctest: 16 suites.

### Phase 7: AI options traders (11/27/2026)

osa_prod's AI trader cores (`cpp/osa_trader/agent*.h`, `prompts/trade_plan_blank.md`, `osa_core_scoreboard`) ported to
options on the Phase 5 strategy hook (`cpp/src/agents`). Each trader is a Strategy in its own Session: its own
virtual account, journal and folder (`<out>/<name>/`: journal.jsonl, decisions.jsonl, costs.jsonl, runs.log,
playbook.md, lessons.jsonl, context/, KILL). Orders go only through that session (order manager, fill simulator,
journal). Virtual only.

- **Cadence** (as OSA's cores): every `every_min` inside `windows` (ET) on the underlying's prints; skipped when the
  KILL file exists (its first line is the reason) or today's AI cost reached `max_cost_usd_per_day`.
- **Context** (`options_context/1`): account, limits, positions, each underlying's price, the OSA-style options
  flow read and the near-the-money chain (bid, ask, IV, delta, OI, volume), recent decisions, report card,
  playbook, lessons. **Decision** (`options_plan/1`, `cpp/prompts/options_plan.md`, the goal first as OSA's prompt):
  entries (single or multi-leg, qty, net limit, take profit / stop loss %, "[method] reason"), exits, playbook,
  lessons.
- **Backends** (`ai_model.h`, the same as OSA's): `stub` (deterministic rules: directional / premium / naked; no
  cost, tests and demos), `claude_code` (headless `claude -p`, tools limited to the run folder and the one decision
  file, fork/exec, no shell, time limit; auth cli or ANTHROPIC_API_KEY), `command` (any agent CLI with
  {prompt_file} {context_file} {decision_file}; its key from key_env / key_file into its environment only), `api`
  (Anthropic Messages over DataReel's HTTPS client; ANTHROPIC_API_KEY or an owner-only key file). Keys are never
  logged, printed, written or put in argv.
- **Risk gate per trader** (`risk_check`): max contracts per order, max open contracts, max daily loss, max margin %
  of equity after the trade, the liquidity floor per opening leg, no naked shorts unless allowed (each short leg
  needs a long of the same type expiring no earlier in the same order), plus the engine's own checks (preview).
  Refusals are recorded with the reason.
- **Decision records**: decisions.jsonl (each run: context file, the plan, each entry accepted / refused and why,
  exits, cost) and each order's `decision` in the journal (trader, backend, model, run, method, reason, spot, the
  options read, context file).
- **Exits**: take profit / stop loss on the entry's net premium, one day before the first expiry, or plan exits;
  long legs with no bid are left to expire.
- **Scoreboard** (`scoreboard.h`, `ooa traders scoreboard`): P&L, win rate, max drawdown, fill cost (spread paid
  away from the mid + fees), AI cost and net after it, runs, refused entries, status.
- **Run**: `automate/ooa_ai_traders.sh demo` (the example traders, `automate/ooa_traders.example.json`, over the demo
  quotes), `... live` (enabled traders of `~/.config/ooa/traders.json` on one Alpaca poller fanned out to each
  trader's session), `... kill NAME [REASON]` / `resume NAME`. The Claude trader in the example is off until enabled.
- **Window**: `ooa_ai_traders` (scoreboard, decisions, playbook, Kill / Resume); launcher tiles AI, AIRUN, AILIVE.
- The synthetic quotes now give each day's option flow a lean (calls 4x, puts 4x, or even) from their own seed, so
  the flow strategies have something to read; the price path is unchanged.

Tests: test_agents (every risk limit, the liquidity floor, the stub's plans, a whole run with decision records and a
take-profit exit, the naked trader refused, the kill switch, the daily AI cost cap with a fake command-backend agent
that gets its key only in its environment, owner-only key files, the traders config). ctest: 17 suites.
