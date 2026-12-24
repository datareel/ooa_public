# Known limitations and roadmap

What OOA does not do yet, or does approximately, and what could come next. Each item says where it lives.

## Approximations

| Item | What OOA does | Where |
|---|---|---|
| Trading calendar | no exchange holidays: every weekday is a session, closing at 4:00 PM ET, or at 1:00 PM on the built-in NYSE early closes (2026-11-27, 2026-12-24, 2027-11-26, 2028-11-24). Only the process manager knows the holidays | core/calendar, pricing/inputs, the session's close timer |
| AM settlement | SPX / NDX / RUT / DJX / VIX monthlies settle on the last underlying print at or before 9:30 AM ET, not the special opening quotation | trading/session.cpp settle_expiry |
| Time zone | US Eastern with the post-2007 DST rule only | core/calendar |
| Aggressor side | each live snapshot's latest trade against its latest quote (at or above the ask = buyer, at or below the bid = seller), not the quote at the trade's time | marketdata/alpaca.cpp |
| Open interest | Alpaca snapshots have none; a JSON import (from Yahoo through yfinance) fills it | marketdata/oi_import, python/ooa_oi |
| Implied vol of American options | the chain, surface and marks use BSM (European) IV on the out-of-the-money side; the American IV solver exists but is not used there | pricing/vol_surface, the API |
| Model marks | a contract without a two-sided quote is marked with BSM at a fixed 30% vol, flagged "model" | trading/session.cpp mark |
| Market hours | live polls after the close return the last quotes; an order does not fill on an option quote older than `--max-quote-age-sec` (60 s; 0 turns that off) | live mode |
| Fill cost on the scoreboard | assumes a multiplier of 100 | agents/scoreboard |
| Dividends | cash dividends drive only the early assignment model; they are not paid on share positions | trading/session.cpp |
| Pricing inputs in the session | marks, Greeks and the surface use BSM at a flat 4% rate with no dividend yield; the binomial tree, rate curve and dividend schedule are library code the session does not use yet | trading/session.cpp, pricing/ |
| No price at expiry | an option whose underlying has no print at all expires worthless (journaled with a note) | trading/session.cpp settle_expiry |
| Margin calls | a margin call is journaled (`margin_call`); nothing is liquidated | trading/session.cpp margin_check |
| VIX margin | VIX / VIXW are cash-settled index roots but not on the broad-index list, so naked VIX options use the 20% rate | portfolio/margin.cpp |
| Holidays on the close timer | end-of-day snapshots are written on every weekday a position is open, market holidays included (12/25, 1/1) | trading/session.cpp schedule_expiry |
| Resumed journals | a resumed session writes a second `start` line (the configured cash) before its `restart` line; recovery uses the first | trading/session.cpp, recovery.cpp |
| The local API | one worker serves connections one after another | api/http_api.cpp |
| Synthetic data | a random walk with BSM quotes at one vol and a daily lean in volume: for tests and demos, not a measure of an edge | marketdata/market_data.cpp |

## Not built

- Trade-by-trade aggressor tagging from Alpaca option trades with the quote at each trade (the handoff's "bought vs
  sold" read).
- Open interest change, Level 2 tape side and short interest as inputs (the AI traders see them as "unknown").
- Fitting the options inputs into a forecast (OSA plans this for its cones).
- Order routing to any broker (by design: virtual only).
- TLS on the local API (it binds 127.0.0.1 only).

## From OSA's AI traders, not ported

- the nightly self-tune of settings (`agent_self_tune_any`, any setting)
- screener suggestions and the trader's own pick list (`today_picks`)
- `kill_if_net_negative_days` (the scoreboard writing KILL after losing days)
- promotion of a trader to paper or live with safety limits (OSA's is manual and by profitability only)

## Ideas

- An exchange holiday calendar in the session; the AM settlement opening quotation.
- An American-exercise IV option for the surface and marks.
- Using recorded live data (`quotes_YYYYMMDD.csv`) as a replay library for the AI traders.
- The handoff's next step: measure whether the options reads add an edge before trusting them.
