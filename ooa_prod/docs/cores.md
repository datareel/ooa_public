# Model cores

Model cores are osa_prod's core registry (`cpp/osa_cores`, `osa_core.sh`) for OOA's AI options traders
(ooa_public `docs/ai_traders.md`). Each core is one AI trader with its own settings, model, virtual account and
records. Several cores run at the same time in one host process. You can add, remove, enable, disable, edit and
promote cores while the host runs, and no process is restarted (the owner, 12/02/2026).

Sources: `cpp/src/agents/cores.h`, `cores.cpp`, `ooa cores` in `cpp/src/api/ooa_cli.cpp`, `automate/ooa_cores.sh`.
Tests: `cores_host_hot_add_remove_update` in `cpp/tests/test_agents.cpp`, and the poller's underlyings change in
`cpp/tests/test_live.cpp`.

## Layout

The root is `$OOA_CORES`, by default `$OOA_DATA/cores` (`~/ooa_data/cores`).

| Path | What it is |
|---|---|
| `registry.json` | `{"production": "NAME"}`: the production core. Every other core is a candidate. The first core added becomes production. |
| `NAME/core.json` | the core's manifest: one trader entry (ooa_public `docs/ai_traders.md#the-traders-config`: `model`, `underlyings`, `windows`, `every_min`, `max_cost_usd_per_day`, `starting_cash`, `account_type`, `limits`) plus `enabled`, `description` and `removed`. The folder name is the core's name. |
| `NAME/...` | the core's own records: `journal.jsonl`, `decisions.jsonl`, `costs.jsonl`, `runs.log`, `playbook.md`, `lessons.jsonl`, `context/`, `KILL` |
| `_removed/NAME-YYYYMMDD-HHMMSS/` | removed cores. They are moved here and never deleted. |
| `host.json` | the running host: pid, state, the running cores and when each started, and the refused cores with the reason |
| `host.log` | every start, stop, update, refusal and removal, with the time |
| `host.lock` | one host per root (a second host on the same root refuses to start) |

Core names use letters, digits, `_` and `-` (1 to 64 characters, not starting with `_` or `-`).

## Commands

`automate/ooa_cores.sh CMD` (or `cpp/bin/ooa cores CMD --root DIR`):

| Command | What it does |
|---|---|
| `list` | each core's role, enabled, running (from a live host's `host.json`), backend, model and underlyings |
| `presets` | the presets: the trader names in `automate/ooa_traders.example.json` (`--presets FILE` for another file) |
| `add NAME [--preset P] [--file core.json] [--underlyings A,B] [--cash N] [--description T] [--disabled]` | a new core from a preset (by default the preset named NAME) or a manifest file |
| `show NAME` | its `core.json` |
| `enable NAME`, `disable NAME` | set `enabled` |
| `remove NAME` | mark it removed. A running host stops it and then moves its folder to `_removed/`. With no host running, the folder is moved at once. The production core cannot be removed: promote another core first. |
| `promote NAME` | make it the production core (only the registry changes; nothing restarts) |
| `scoreboard` | the production core's name and every core's scoreboard (ooa_public `docs/ai_traders.md#the-scoreboard`) |
| `site` | the website export of the production core (docs/website.md) |
| `host` | the host, live on Alpaca snapshots (`--feed opra`, `--poll-seconds 15`, `--rescan-sec 5`, `--snapshot-sec 300` (a snapshot of every core's books, for the website; 0 off), `--minutes N`, `--polls N`, `--fees FILE`, `--prompt FILE`). The wrapper loads the Alpaca keys through `drsecrets.sh`. |
| `demo` (wrapper) | the host over synthetic quotes, paced, in `$OOA_DATA/cores_demo` |
| `reload` (wrapper) | send SIGHUP to the running host, which rescans at once |

`ooa cores host --data csv:FILE|synthetic[:SEED] --pace-ms N` runs the host over recorded or synthetic data. Use it
for tests and demos.

## The host

The host feeds one market data stream to every running core. Each core has its own Session on its own thread, the
same as `traders live`. Every `--rescan-sec` seconds, and at once on SIGHUP, it compares the root with the running
cores:

- **A new enabled core starts.** If the core's folder already has a journal (it ran before), its books are
  recovered from that journal (ooa_public `docs/reference/journal.md`). If the journal does not recover, the
  core is refused and the reason goes to `host.log` and `host.json`. The other cores are not affected.
- **A disabled or removed core stops.** Its session takes the records already fed to it and writes its final
  snapshot. A removed core is then moved to `_removed/`.
- **An edited `core.json` is applied to the running trader in place,** with no restart. This covers the model,
  underlyings, windows, `every_min`, the cost cap, the context sizes and the limits. The core's open entries stay
  under take profit / stop loss management, and its playbook and lessons are kept. `starting_cash` and
  `account_type` belong to the account, so they apply only to a new core.
- **A manifest that does not parse, or one with no underlyings, is refused.** This is logged once until it changes.
  The other cores keep running.
- **Open interest from OSA (12/03/2026).** Alpaca's live snapshots carry no open interest. The live host loads it
  from OSA's daily option chain files (`$OSA_DATA/all_stocks/<SYM>/<SYM>_options_*.csv`, the newest per name) for
  the polled underlyings at the start, when the list changes and every 30 minutes (`--osa-data DIR`). OSA writes
  those files for its stock universe (about 170 names), not for the ETFs (SPY, QQQ, IWM): those stay unknown (-1).
- **No duplicate price feed (12/03/2026).** OSA streams live minute bars to `$OSA_DATA/market/feed/<day>/bars.jsonl`;
  the poller takes each underlying's price from there (a bar no more than 3 minutes old) and asks Alpaca for a stock
  snapshot only for a name OSA is not streaming. Option quotes still come from Alpaca's option snapshots: OSA has no
  live option feed. `--osa-bars off` turns it off. The host's last line counts the prices taken from OSA.
- **The quote recorder (12/03/2026).** The live host keeps one sample a minute in a DataReel chain store per US
  Eastern day, `$OOA_DATA/db/<YYYY-MM-DD>/` (`src/store/quote_recorder.h`): every polled underlying's price, the 8
  strikes on each side of the price of each name's first 4 expirations (45 days), and every contract the cores
  hold. 90 days are kept on each node (`--db-keep-days`), it stops writing under 50 GB free (`--db-min-free-gb`),
  and `--db off` turns it off. It is not replicated (DRCM's flat file list excludes `db/`). Replay a recorded day:
  `ooa cores host --root DIR --data db:$OOA_DATA/db/2026-12-04 --pace-ms 0`.
- **The poller follows the cores' underlyings.** Live, after each rescan the Alpaca poller's underlyings are set to
  the union of the running cores' underlyings, starting with the next poll.

SIGINT or SIGTERM stops the host. Every core writes its final snapshot, `host.json` says `stopped`, and the
scoreboard is printed.

The kill switch (`KILL` in a core's folder) and the daily cost cap work per core, as for any trader. A killed core
keeps running, and its open positions are still managed.

## AI policy cores

A core with `"ai_policy": true` in its `core.json` (the `ai_options` preset has it) writes its own trading plan
and manages its own risk as it learns, with one goal: to make money (the owner, 12/03/2026):

- **The plan:** its playbook (`playbook.md`) and lessons, rewritten by the model as it goes, as every AI core.
- **The risk:** the plan's `policy` (max contracts per order and open, max daily loss, max margin use, the liquidity
  floor, notes) is saved to `policy.json` (history `policy.jsonl`) and is the core's risk gate from that plan on,
  in place of `limits` (which are only its starting values). A policy out of range is refused and logged in the
  run's decision record; the last good one stays. `allow_naked_shorts` is never the policy's: short legs stay
  covered unless a person allows naked shorts in `core.json`. Each entry's take profit and stop are the model's too.
- **The learning:** every closed entry goes to `outcomes.jsonl` (method, entry, exit value at the last mark, the
  estimated P&L, why it closed, hours held), and each run's context has the latest 20 and a tally by method
  (`your_results`).

- **The watch list (12/03/2026, the owner: "the AI cores should have no restrictions"):** the plan's
  `underlyings` (any US tickers with listed options, up to 40: what one live poller can follow) replace the core's
  list at once and are kept in `policy.json`; the host's poller follows the union of the running cores' lists from
  the next rescan, so a new name can be traded from the next run. The context has ideas (`market_candidates`: OSA's
  SIP day trade top 10, the biggest gainers, the most traded option underlyings, read only from `$OSA_DATA` or
  `~/osa_data`) and OSA's news (`news`: the 20 most mentioned tickers of the last 6 hours with up / down ratings, and
  the latest headlines of the names watched), which `automate/ooa_cores.sh host` refreshes from OSA's news database
  every `OOA_NEWS_EVERY` (120) seconds (`automate/ooa_osa_news.sh`, every symbol). The website only shows trades.
- **Shares (12/06/2026, the owner: "that should be left for the AI trader to decide"):** a plan entry may trade
  the underlying's stock instead of options: `{"stock": "NVDA", "intent": "BUY", "qty": 100, "limit": 181.5,
  "take_profit_pct": 20, "stop_loss_pct": 10, "reason": "[method] why"}` (intents BUY, SELL, SHORT, COVER; market
  without `limit`). It fills at the ask (buy) or the bid (sell), or the last price plus / minus half a spread of
  max(1 cent, 0.05%) when the feed has no stock quote, under Reg T margin; a cash account cannot sell short. An
  opening order is an entry managed like an options entry (take profit, stop loss, plan exits by `S:TICKER` or the
  ticker, restored after a restart). Shares held cover short calls, 100 a contract (covered calls pass the naked
  short check). The policy adds `max_shares_per_order` (1000), `max_stock_pct` (a stock position's value after the
  trade, percent of equity: 50) and `allow_short_stock` (off). Each underlying in the context has `stock` (bid,
  ask, last, position).
- **Price history (12/06/2026, the owner: a trader watching a stock run up for weeks starts buying puts, or calls
  after a long slide, e.g. PLTR from the 160s to the low 100s, then over 200):** each underlying in the context has
  `history` from OSA's daily bars (`$OSA_DATA/all_stocks/<SYM>/<SYM>_bars_*.csv`, the newest): the moves over 5, 10,
  20 and 60 trading days, the up / down day streak, the 20-day high and low and the distance from them, RSI 14, the
  50 and 200 day averages and OSA's trend and its age. It is absent standalone or when OSA has no bars for the name.
  The prompt asks the model to weigh fading an extended multi-week move against chasing it.
- **OSA's stock signals (12/06/2026, the owner: "options chains is a lead indicator for trading stocks and stock
  prices are a leading indicator for trading options"):** no market data calls, OSA's files only
  (`cpp/src/agents/osa_signals.cpp`). Each underlying in the context gets `intraday` (today's session from OSA's market
  feed 5 minute bars, `$OSA_DATA/market/feed/<day>/bars.jsonl`: the move since yesterday's close and the open, the last
  30 / 60 minutes, VWAP and the price against it, the day's range, volume), `short_interest` (OSA's profile table
  `$OSA_DATA/market/inputs/inputs.json`: Yahoo's short percent of float and days to cover, reported twice a month) and
  `flow_side` (the underlying's option volume by each contract's last trade against its quote: at or over the ask
  bought, at or under the bid sold, so covered calls and other premium selling are not read as bullish; tags
  call_buying / call_selling / put_buying / put_selling). A name with no `all_stocks` bars (SPY, QQQ) gets its
  `history` from the feed's daily bars (RSI and the averages computed). The live host writes the cores' underlyings to
  `$OSA_DATA/market/inputs/extra_symbols.txt`, so OSA's feed (batched bar requests) and profile table follow them.
  Standalone, none of these.

The kill switch, the daily AI cost cap, virtual fills and the website export stay outside the AI's reach.

## Differences from OSA's cores

- Every OOA core is virtual (OOA never reaches a broker). So promote only changes the label: there are no live or
  paper gates, no broker scrub, and no flat-before-promote check.
- OOA has no presets file of its own. The presets are the traders of `automate/ooa_traders.example.json`.
- OOA has no scheduled promotions and no market-state scoreboard split yet.


## The personal rules core

`personal_rules` (preset `personal_options`, 12/08/2026) is a fixed-rules core with backend `rules` and no AI cost. Its
rules and settings: [personal_core.md](personal_core.md). They are internal to ocacore (personal 12/09): the public copy of
this source carries a stub that trades nothing.

## Restarts

A core that starts again (the process manager stops the host every evening and starts it every market morning;
also disable / enable, remove / re-add, a new host) gets its books back from its journal, and its open entries
are rebuilt from `journal.jsonl` and `decisions.jsonl` (legs, size, entry net, take profit and stop), so their
management resumes; `runs.log` says "restored N open entries". Before 12/03/2026 that management was lost.
Entries close on their first expiry day from 15:30 ET (a 0 or 1 day trade still gets its last day).
