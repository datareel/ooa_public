# Glossary

| Term | Meaning in OOA |
|---|---|
| AM / PM settlement | when an expiring contract's value is fixed: the 4:00 PM ET close (PM: equities, ETFs, SPXW, NDXP, RUTW, XSP) or the opening of the expiration day (AM: SPX, NDX, RUT, DJX, VIX monthlies) |
| Aggressor side | whether the last trade hit the bid (a seller) or lifted the ask (a buyer); OOA tags live snapshots B / S / M |
| American / European | exercise any day up to expiry (equity options, OEX) / only at expiry (cash-settled index options) |
| Basis | what the open lots of a position cost (a short's basis is minus its proceeds) |
| BTO / STO / BTC / STC | buy to open, sell to open, buy to close, sell to close |
| Buying power | cash account: cash - put collateral - cash held for working orders; margin account: equity - long option value - initial requirement - held for working orders |
| Combo | a multi-leg order (vertical, straddle, strangle, iron condor, calendar) filled all or none at the net of its legs |
| Context / decision | what an AI trader is shown (`options_context/1`) and what it answers (`options_plan/1`) |
| Credit / debit | a combo's net: received (credit, a negative limit) or paid (debit, a positive limit) |
| Decision record | the inputs and reasons kept with an order in the journal (`decision`), and an AI trader's decisions.jsonl |
| Engine | an `ooa run` or `ooa live` process serving the API that the windows talk to |
| Equity | cash + the market value of every position at its mark |
| Escrowed dividend | the binomial tree's treatment of cash dividends: the tree runs on the price less the dividends' present value |
| Excess | margin account: equity - long option value - maintenance requirement; below zero is a margin call |
| FIFO lots | positions are kept as lots; a closing trade closes the oldest first, which sets realized P&L |
| Fill cost | what fills paid away from the mid (half the spread or more) plus fees |
| Flow read | `options_read()`: call / put volume, ratio, put share, near-the-money and near-expiry volume, busiest strikes, and the tag (heavy_calls, heavy_puts, balanced, thin) |
| Golden scenario | a test of a whole session whose cash, positions and P&L were computed by hand |
| Intrinsic value | call: max(S - K, 0); put: max(K - S, 0) |
| Invariants | the checks after every event: the ledger balances, the journal's cash equals the ledger's, orders are consistent |
| Journal | the session's JSONL record of every order, fill and lifecycle event |
| KILL file | a trader's switch: while `<folder>/KILL` exists it does not run or open positions |
| Liquidity floor | the minimum open interest and volume an opening order's contract needs |
| Mark | a position's price for valuation: the quote's mid, else a BSM model price ("model"), else the last trade |
| OCC symbol | the option id: root, YYMMDD, C or P, strike x 1000 in 8 digits |
| OPRA | the consolidated US options feed Alpaca's `opra` snapshots come from |
| Price unit | 1/10,000 of a dollar: OOA's integer money |
| Reg T | the strategy-based margin rules OOA's margin accounts follow (naked, spreads, condors, straddles, covered calls, stock) |
| Replay / live | the clock jumps from event to event / follows the wall clock |
| Risk gate | an AI trader's limits, checked before each entry is submitted |
| Scoreboard | the AI traders compared: P&L, win rate, drawdown, fill cost, AI cost, net |
| Session | one virtual account and its event loop, ledger and journal |
| Slippage | ticks added to the ask (buys) or taken off the bid (sells) beyond the quote |
| Snapshot | the journal's `snapshot` / `end_of_day` line: the account and every position |
| Stub model | the AI traders' rules-only backend: no AI, no cost |
| Total variance | IV squared times time to expiry; the vol surface interpolates it across expiries |
| Virtual | every order is simulated; no order reaches a broker |
