# src/trading

`orders.h`: orders and states, `FeeSchedule` (gxConfig file), `FillConfig`, `simulate_fill()` (ask/bid only, slippage, size cap) and `liquidity_floor()`.
`session.h`: the engine (event queue + clock + ledger + journal): validation and cash-account buying power, fills on each quote, DAY expiry, option expiry (exercise, assignment, cash settlement), marks, snapshots, invariants after every event; the orders script format. Virtual only.

`strategies.h`: combo builders (vertical, straddle, strangle, iron condor, calendar) and the legs text format.
`report.h`: the daily report from a journal (`ooa report`).
Phase 3 adds stop / stop limit / GTC orders, all-or-none combos, margin accounts and the early assignment model to the session.

`recovery.h`: rebuild the books and working orders from a journal and check them against its last snapshot (`ooa recover`, `ooa live --resume`).

`strategy.h`: the strategy hook (`Strategy`, `StrategyContext`, `attach_strategy`), OSA-style `options_read()`, and the example `FlowStrategy`.
`venue.h`: the order venue hook (`OrderRouter`, `Venue`, a factory registry). A session with a router sends its accepted option orders there instead of simulating fills, and takes fills back through `external_fill()` / `external_end()`. No venue is built in; virtual is the default.

## Docs

- ooa_public `docs/models.md`
- ooa_public `docs/reference/journal.md`
