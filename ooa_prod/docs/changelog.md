# Changelog

OOA was built in phases on 11/27/2026, each on its own branch stacked on the one before, pushed to the project's
private git server, each passing its gate (no compiler warnings, every test suite green) before the next started. Master was
fast-forwarded to phase 5 (9fc4ad1) and then to phase 7 (6c23938). The branches are kept.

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
| docs | docs-set | (this branch) | this documentation set | 17 |
| cores | model-cores-20261202 | (this branch) | model cores: a registry (production / candidates), one host running several cores, hot add / remove / enable / disable / edit / promote ([cores.md](cores.md)) | 17 |
| personal core | personal-rules-core-20261208 | (this branch) | the `rules` backend and the personal rules core: fixed rules, no AI (internal: a stub in the public copy); `technicals` in the context ([personal_core.md](personal_core.md)) | 17 |
| docs split | docs-split-20261202 | (this branch) | the OSA docs split: ooa_prod `docs/` keeps the build / run / maintain essentials, the full set moves to ooa_public `docs/` ([DEVELOPMENT_MODEL.md](DEVELOPMENT_MODEL.md)) | 17 |
| icons | ooa-site-style-icons-20261208 | (this branch) | every OOA logo from the ocacore.com site style icons: docs/images/ooa_icon, the window icons (embedded PNGs), the GNOME entries, the web monitor favicon ([images/](images/README.md)) | 17 |
| release prep | public-release-prep-20261209 | (this branch) | DataReel 7.5.2 vendored (was 7.5); review fixes: the local API answers a wrong-typed JSON field with a 400 instead of stopping, its web folder serves only its own files, the risk gate counts shares against short calls once and in contracts, key redaction cannot loop; a flaky snapshot test made deterministic | 18 |
| no plain keys | no-plain-keys-20261210 | (this branch) | keys only from the environment (the encrypted secrets store): no key file is read (`key_file` refused), no live trading or broker key accepted, the website upload key only through an ssh-agent; AGENTS.md: an AI agent never adds either | 18 |
| key store | no-plain-keys-20261210 | (this branch) | `ooa keys`: OOA's encrypted key store (an EPDB database, the default) with password, key file, RSA, smart card, command and KMS / vault (aws, gcp, azure, vault) unlock; keys from the environment first, then the store; `ooa keys exec` for scripts ([keys.md](keys.md)) | 20 |
| safeguards | no-plain-keys-20261210 | (this branch) | the 12/10 live keys and safeguards handoff: agent rules (never read a key value; the end user's changes with warnings, [ai/changes-on-your-end.md](ai/changes-on-your-end.md); no broker order without the person's words), no telemetry, trade-only broker keys, the standalone feeds on Alpaca's paper host, "live" = live data with virtual fills, `automate/count_lines.py` | 20 |
| no password file | no-plain-keys-20261210 | (this branch) | owner 12/10: `--password-file` / `OOA_KEYS_PASSWORD_FILE` removed (refused with a message); the owner exception record and its switch removed (the handoff: published code accepts the user's live keys from the encrypted store); `keys::live_key()` stays the broker code's entry point | 20 |

The live smoke run (11/27, OPRA, after the early close): 4 polls of SPY and QQQ, no poll errors, 41,272 quote
events; a virtual BTO of the SPY 11/30 729 call filled at the 3.90 ask and the STC at the 3.84 bid; recovery
matched the journal.

## Details

The notes written as each phase finished (the guides in ooa_public `docs/` are the current description).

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
