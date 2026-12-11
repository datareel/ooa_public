# Architecture

How OOA's parts fit: the layers in `cpp/src`, the one event queue and clock that drive a session, the data flow from
quotes to the journal, and the threads.

## Layers

    +------------------------------------------------------------------------------------------+
    |  interfaces   api/ooa_cli (ooa)   api/http_api (127.0.0.1 JSON + web/)   gui/ (wx windows) |
    +------------------------------------------------------------------------------------------+
    |  agents       ai_trader (strategy + risk gate)   ai_model (stub / claude_code / command / api) |
    |               scoreboard   trader_runner (replay, live fan-out)                             |
    +------------------------------------------------------------------------------------------+
    |  trading      session (the engine)   orders (fills, fees)   strategies (combos)            |
    |               strategy (hook, options read)   ticket (payoff)   report   recovery          |
    +------------------------------------------------------------------------------------------+
    |  portfolio    ledger (double entry, FIFO lots)   margin (Reg T)   analytics (attribution)  |
    +------------------------------------------------------------------------------------------+
    |  marketdata   MarketRecord + sources: CSV, synthetic, memory, Alpaca live; OI import       |
    |  store        chain_store on DataReel 7.5.2 (gxDatabase + gxBtree)                        |
    +------------------------------------------------------------------------------------------+
    |  pricing      bsm   binomial   iv   inputs (expiry cutoffs, rates, dividends)   vol_surface |
    +------------------------------------------------------------------------------------------+
    |  core         occ (OCC ids)   contract   clock (SimClock)   event_queue   calendar         |
    |               json_writer   types (Timestamp ns, Price 1/10,000 $)                         |
    +------------------------------------------------------------------------------------------+
    |  3plibs       DataReel 7.5.2 (vendored)   nlohmann/json 3.11.3                             |
    +------------------------------------------------------------------------------------------+

Each layer uses only the ones below it. The CMake libraries follow the layers: `ooa_core`, `ooa_pricing`,
`ooa_marketdata` (marketdata + store), `ooa_trading` (portfolio + trading + the HTTP API), `ooa_agents`, and
`ooa_gui` for the windows.

## One session: the event queue and the clock

A `Session` (cpp/src/trading/session.h) is one virtual account. Everything that happens to it is an event in one
time-ordered queue (cpp/src/core/event_queue.h):

| Event | Comes from |
|---|---|
| `QuoteUpdate` | an option quote from the market data source |
| `UnderlyingQuote` | a stock or index print |
| `OrderSubmit` | an orders script, the API, a window, a strategy or an AI trader |
| `Timer` | the session itself: `close:<date>` (4:00:01 PM ET), `expiry:<date>:<am|pm>` (one second after the cutoff), `cancel:<id>` |

Events come out by timestamp, and events with the same timestamp in the order they were pushed, so the same inputs
always run the same events in the same order. An event scheduled in the past runs at the current time, after what is
already queued for it.

The clock (`SimClock`, cpp/src/core/clock.h) has two modes:

- **replay**: time jumps to the next event; nothing waits. A replay of the same data gives a byte-identical journal
  (tested).
- **live**: time is the wall clock (UTC); the loop sleeps until a timer is due. The run ends when the feed ends.

## Data flow

```mermaid
flowchart LR
  subgraph sources [Market data]
    CSV[CSV replay] --> Q
    SYN[Synthetic] --> Q
    DB[(DataReel chain store)] --> Q
    ALP[Alpaca OPRA poller] --> Q
  end
  Q[Event queue] --> S[Session]
  O[Orders: script, API, windows, strategies, AI traders] --> Q
  S --> F[Fill simulator]
  F --> L[Ledger + lots]
  S --> J[(journal.jsonl)]
  S --> T[Timers: close, expiry, early assignment, margin check]
  L --> A[Account, positions, marks]
  A --> API[HTTP API / windows / CLI views]
```

1. The session pulls one market record at a time from its source and queues it; when that record has run, it pulls
   the next. Orders and timers are queued at their own times.
2. A quote updates the quote cache and works every open order on that contract (or combo leg): stops trigger, and
   the fill simulator decides a fill from the displayed bid / ask ([models.md](models.md#7-fill-model)).
3. A fill posts one balanced transaction to the ledger (cash, the position's basis, realized P&L, fees) and writes a
   `fill` line to the journal.
4. Timers expire DAY orders at the close, run the early assignment model and the margin check, write the
   `end_of_day` snapshot, and settle expiring contracts.
5. After every event the session checks its invariants (the ledger balances, the journal's cash equals the
   ledger's, orders are consistent) and journals any violation.
6. A hook after each event lets a strategy or an AI trader see the event and submit orders.

## Threads

| Thread | What runs there |
|---|---|
| main | `Session::run`: the event loop; the hook (strategies, AI traders) runs inside it |
| poller | `AlpacaLiveSource`: polls Alpaca on a DataReel `ThreadPool` worker and fills an inbox; `next()` blocks on it |
| fan-out | `FanOut` (live AI traders): copies each record to every trader's queue; each trader's session runs on its own thread |
| API | `ApiServer`: accepts connections on a `ThreadPool`; every request takes the session lock |
| model | AI backends run `claude` or an agent CLI as a child process (fork / exec, no shell, a time limit) |

The session lock (`Session::mutex()`) is held while an event is handled and while the API reads or submits. The
feed's blocking `next()` and the live clock's sleep happen outside the lock, so the API stays responsive.

## Where the code is

| Directory | What it holds |
|---|---|
| `cpp/src/core` | OCC symbols, contract terms (multiplier, exercise style, settlement, AM/PM), SimClock, the event queue, calendar and Eastern time, the journal's JSON writer, integer types |
| `cpp/src/pricing` | BSM and Greeks, binomial trees, implied vol, expiry/rate/dividend inputs, the vol surface |
| `cpp/src/marketdata` | `MarketRecord`, the CSV / synthetic / memory / Alpaca sources, open interest import |
| `cpp/src/store` | the chain store on DataReel (`quotes.gxd`, `by_contract.btx`, `by_time.btx`), the importer and DB replay |
| `cpp/src/portfolio` | the double-entry ledger, Reg T margin, attribution and what-if analytics |
| `cpp/src/trading` | the session, orders and fills, combo builders, the strategy hook and the options flow read, ticket payoff, the daily report, restart recovery |
| `cpp/src/agents` | the AI traders: model backends, the trader strategy and risk gate, the scoreboard, runners |
| `cpp/src/api` | the `ooa` command line, the HTTP JSON API |
| `cpp/src/gui` | the wxWidgets windows and launcher, `gui_common` (API client, snapshots, payoff chart), `view_common` and `launcher_config` copied from osa_prod |
| `cpp/web` | the web page the API serves |
| `cpp/prompts` | `options_plan.md`, the AI traders' instructions |
| `cpp/tests` | unit and scenario tests, `test_cli.sh`, `test_gui_start.sh` |
| `automate` | `ooa_engine.sh`, `ooa_launcher.sh`, `ooa_ai_traders.sh`, `ooa_desktop_files.sh`, the example configs |
| `python/ooa_oi` | `yahoo_oi_dump.py` (open interest from Yahoo) |
| `data/samples` | `fees.cfg`, `occ_symbols.txt` |

Each directory has a README.md with its files.
