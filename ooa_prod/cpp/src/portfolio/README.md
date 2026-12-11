# src/portfolio

`ledger.h`: double-entry bookkeeping in integer Price units (cash, pos:<instrument>, capital, realized, fees), FIFO lots per instrument, realized P&L, `check()` for the invariants.

`margin.h`: Reg T / CBOE strategy-based margin (naked, spreads, condors, straddles, covered calls, stock) for margin accounts.

`analytics.h`: Greek P&L attribution (parts + residual = total) and what-if scenario grids on the BSM model.

## Docs

- ooa_public `docs/models.md`
