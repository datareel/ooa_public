# src/pricing

Option pricing in double precision (built with `-ffp-contract=off`, so results repeat bit for bit). Units: dollars,
years, rates and vols as decimals.

| File | What it is for |
|---|---|
| bsm.h | Black-Scholes-Merton with a continuous dividend yield: price and closed-form Greeks (delta, gamma, theta per year and per day, vega per vol point, rho per rate point), no-arbitrage bounds |
| binomial.h | American/European binomial tree: CRR and Leisen-Reimer (Peizer-Pratt 2; odd steps), continuous yield and discrete cash dividends (escrowed dividend, Hull); delta/gamma from the tree's nodes, theta/vega/rho by repricing; falls back to a drift-centred CRR tree when parameters are degenerate (very low vol) |
| iv.h | implied volatility: Newton-Raphson on vega inside a shrinking bracket with Brent fallback (BSM), Brent on the tree (American); bounds 0.001-5.0; statuses ok / below_intrinsic / above_upper_bound / below_min_vol / no_convergence / bad_input |
| inputs.h | expiry cutoff (4:00 PM ET, 1:00 PM on a NYSE early close, or 9:30 AM ET for AM-settled index monthlies: `Contract::settle_time`), years to expiry (ACT/365) from a SimClock time, `RateCurve` (flat or linear in zero rate), `DividendSchedule` (cash dividends by ex-date) |

Known limits: the early closes are a built-in list (`core/calendar.cpp`) and holidays are not known; Eastern time uses the post-2007 DST rule.

Tests: `cpp/tests/test_pricing.cpp` (Hull reference values, put-call parity grid, Greeks vs finite differences,
tree convergence to BSM, American >= European, early exercise, IV round trips and statuses) and
`cpp/tests/test_calendar.cpp` (calendar, Eastern time, cutoffs, rate curve, dividends).

`vol_surface.h`: IV by strike per expiry from quotes, total-variance interpolation across expiries, calendar check.

## Docs

- ooa_public `docs/models.md`
