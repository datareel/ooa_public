# src/core

The base types every layer uses (library `ooa_core`).

| File | What it is for |
|---|---|
| types.h | `Timestamp` (ns UTC) and `Price` (1/10,000 dollar) |
| occ.h / occ.cpp | OCC option symbols: parse and format both forms, validation, ordering |
| contract.h / contract.cpp | contract terms from the root: multiplier, American / European, physical / cash, AM / PM, the underlying |
| clock.h / clock.cpp | `SimClock`: replay jumps to the next event, live follows the wall clock |
| event_queue.h / event_queue.cpp | the time-ordered event queue (quotes, prints, orders, timers) and `run_events` |
| calendar.h / calendar.cpp | civil dates, weekdays, US Eastern time with DST, the NYSE early closes, time / date text |
| json_writer.h / json_writer.cpp | the journal's ordered JSON writer (OSA ledger spacing, exact money) and money parsing |

## Docs

- ooa_public `docs/architecture.md`
- ooa_public `docs/models.md`
