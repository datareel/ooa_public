# Models and rules

This page describes how OOA prices options and how its virtual trading engine applies trading rules. It was
written from the code and the tests. The sources are `cpp/src/core/types.h`, `calendar.*` and `contract.*`;
`cpp/src/pricing/bsm.*`, `binomial.*`, `iv.*`, `inputs.*` and `vol_surface.*`; `cpp/src/trading/orders.*`,
`session.cpp`, `ticket.*` and `strategy.cpp`; `cpp/src/portfolio/margin.*`, `ledger.*` and `analytics.*`;
and `cpp/src/agents/ai_trader.cpp`. Worked examples come from the tests in `cpp/tests/` and name the test case
and file. All the tests named here passed when this page was written (`cpp/build/tests/test_*`).

Math is written in plain text. `N(x)` is the standard normal CDF, `n(x)` its density, `ln` the natural log,
`e^x` the exponential, and `max(a, b)` the larger of two values.

## 1. Units and determinism

| Quantity | Type | Unit |
|---|---|---|
| Time (`Timestamp`) | `int64` | nanoseconds since 1970-01-01 00:00:00 UTC |
| Money (`Price`) | `int64` | 1/10,000 of a dollar (`kPriceScale = 10000`, so 1 = $0.0001) |
| Strike in an OCC symbol | `int64` `strike_milli` | 1/1,000 of a dollar (`strike_milli * 10` = Price units) |
| Pricer inputs | `double` | dollars, years, decimal rates and vols (0.05 = 5%) |

OPRA quotes are in cents or nickels, so they fit Price units with no rounding. The ledger, fills, fees, margin
and buying power all use integer Price arithmetic. Only the pricers (BSM, trees, IV, surface, analytics) use
`double`. Where a model value becomes money (a model mark), it is rounded with `llround(price * 10000)`.

`cpp/CMakeLists.txt` compiles everything with `-ffp-contract=off`. This stops the compiler from fusing
multiply-adds, which would change floating-point results from one CPU or build to another. Together with integer
money and time, a seeded RNG (SplitMix64) for synthetic data and early assignment, and an event queue ordered by
(timestamp, push sequence), a replay produces a byte-identical journal on every run. The test
`replay_determinism_byte_identical` (`test_golden.cpp`) checks this: the same seed gives the same journal, and a
different seed gives a different one.

## 2. Black-Scholes-Merton

`cpp/src/pricing/bsm.h`, `bsm.cpp`. European options with a continuous dividend yield `q`.

```
d1 = (ln(S/K) + (r - q + sigma^2/2) T) / (sigma sqrt T)
d2 = d1 - sigma sqrt T

call = S e^(-qT) N(d1) - K e^(-rT) N(d2)
put  = K e^(-rT) N(-d2) - S e^(-qT) N(-d1)
```

`N(x)` is computed as `0.5 erfc(-x / sqrt 2)`.

### Greeks and their units

| Greek | Call | Put | Unit |
|---|---|---|---|
| delta | `e^(-qT) N(d1)` | `-e^(-qT) N(-d1)` | per $1 of the underlying |
| gamma | `e^(-qT) n(d1) / (S sigma sqrt T)` | same | per $1, per $1 |
| theta_per_year | `-S e^(-qT) n(d1) sigma / (2 sqrt T) - r K e^(-rT) N(d2) + q S e^(-qT) N(d1)` | `-S e^(-qT) n(d1) sigma / (2 sqrt T) + r K e^(-rT) N(-d2) - q S e^(-qT) N(-d1)` | dollars per year of calendar time |
| theta_per_day | `theta_per_year / 365` | same | dollars per calendar day |
| vega_per_point | `0.01 S e^(-qT) n(d1) sqrt T` | same | dollars per +1 vol point (sigma + 0.01) |
| rho_per_point | `0.01 K T e^(-rT) N(d2)` | `-0.01 K T e^(-rT) N(-d2)` | dollars per +1 percentage point of r |

All Greeks are per share (per one unit of the underlying). Multiply by the contract multiplier and the number of
contracts for a position.

### Edge cases

| Case | Price | Greeks |
|---|---|---|
| `T <= 0` | intrinsic `max(S - K, 0)` or `max(K - S, 0)` | all 0, except delta = +1 (call) or -1 (put) when in the money |
| `sigma <= 0`, `S <= 0` or `K <= 0` (with `T > 0`) | discounted forward intrinsic: call `max(S e^(-qT) - K e^(-rT), 0)`, put `max(K e^(-rT) - S e^(-qT), 0)` | all 0, except delta = `+e^(-qT)` or `-e^(-qT)` when that price is above 0 |

The no-arbitrage bounds the IV solver uses are the same discounted forward intrinsic (lower) and `S e^(-qT)` for a
call or `K e^(-rT)` for a put (upper).

### Worked examples (`cpp/tests/test_pricing.cpp`)

- `bsm_hull_reference`: Hull's example, S = 42, K = 40, r = 10%, sigma = 20%, T = 0.5, q = 0. Call = 4.7594,
  put = 0.8086 (Hull rounds to 4.76 and 0.81).
- `bsm_hull_greeks`: Hull's Greeks example, S = 49, K = 50, r = 5%, sigma = 20%, T = 20 weeks = 0.3846. Call price
  2.40, delta 0.522, gamma 0.066, theta_per_year -4.31 (theta_per_day -4.31 / 365 = -0.0118), vega_per_point 0.121
  (Hull's 12.1 per 1.00 of sigma), rho_per_point 0.0891 (Hull's 8.91 per 1.00 of r).
- `bsm_put_call_parity_grid`: `call - put = S e^(-qT) - K e^(-rT)` on 240 combinations of S, T, r, q and sigma.
- `bsm_greeks_match_finite_differences`: every closed-form Greek matches a finite difference of the price. Theta
  is minus the derivative with respect to time to expiry.
- `bsm_edges`: an expired 100 call with S = 110 is worth 10; a zero-vol one-year call is worth `110 - 100 e^-0.05`.

## 3. Binomial trees

`cpp/src/pricing/binomial.h`, `binomial.cpp`. These price American (or European) options. The defaults are
Leisen-Reimer with 201 steps, American exercise. The step count is at least 3.

In this build the trees are a library and are covered by tests. The session's marks, Greeks and IVs use BSM
(see sections 4 and 11), not the tree.

### Tree parameters

`dt = T / n`, `growth = e^((r - q) dt)`, `disc = e^(-r dt)`.

**CRR (Cox-Ross-Rubinstein):**

```
u = e^(sigma sqrt dt),  d = 1/u,  p = (growth - d) / (u - d)
```

**Leisen-Reimer** (Peizer-Pratt method 2 inversion). An even step count is raised to the next odd one.

```
h(z, n) = 1/2 + sign(z) * 1/2 * sqrt(1 - exp(-(z / (n + 1/3 + 0.1/(n + 1)))^2 * (n + 1/6)))

d1, d2 as in BSM, computed on S* (the escrowed spot, below)
p    = h(d2, n)
pbar = h(d1, n)
u    = growth * pbar / p
d    = (growth - p u) / (1 - p)
```

**Degenerate parameters.** If p is not strictly between 1e-12 and 1 - 1e-12, or u <= d, or d <= 0, or u is not
finite (very low vol, where the drift per step outruns the vol per step, or where the LR inversion saturates),
the tree falls back to a drift-centred CRR tree, whose p stays near 1/2:

```
u = e^((r - q) dt + sigma sqrt dt),  d = e^((r - q) dt - sigma sqrt dt),  p = (growth - d) / (u - d)
```

If `T <= 0` or `sigma <= 0`, no tree is built. The price is the BSM edge-case value, and for American exercise
it is at least the immediate payoff `max(BSM value, payoff(S))`.

### Cash dividends: the escrowed-dividend method (Hull)

Discrete cash dividends `D_i` at times `t_i` (years from now; only `0 < t_i <= T` count):

```
S* = S - sum_i D_i e^(-r t_i)                       the tree is built on S*
S*(i, j) = S* u^j d^(i - j)                         node j at step i
S(i, j)  = S*(i, j) + sum_{t_k > i dt} D_k e^(-r (t_k - i dt))   the node's real stock price
```

At expiry the payoff is taken on `S*(n, j)`. Going back, each node's value is

```
continuation = disc * (p V_up + (1 - p) V_down)
V = max(continuation, payoff(S(i, j)))   American
V = continuation                         European
```

A continuous yield `q` enters only through `growth` (and LR's d1, d2).

### Tree Greeks

- **delta** from step 1: `(V(1,1) - V(1,0)) / (S(1,1) - S(1,0))`, using the nodes' real stock prices.
- **gamma** from step 2: `((V22 - V21)/(S22 - S21) - (V21 - V20)/(S21 - S20)) / ((S22 - S20) / 2)`.
- **theta_per_day** = price with one calendar day less to expiry and to every dividend (dividends that would fall at
  or before now are dropped) minus today's price. `theta_per_year = 365 * theta_per_day`. Both are 0 when
  `T <= 1/365`.
- **vega_per_point** = `(P(sigma + 0.01) - P(max(sigma - 0.01, 1e-6))) / ((sigma_up - sigma_down) / 0.01)`.
- **rho_per_point** = `(P(r + 0.01) - P(r - 0.01)) / 2`.

### Worked examples (`cpp/tests/test_pricing.cpp`)

- `binomial_hull_american_put`: Hull's American put, S = 50, K = 50, r = 10%, sigma = 40%, T = 5 months. A 5-step
  CRR tree gives 4.49. CRR with 500 steps gives 4.283 (Hull's value). LR with 201 steps gives 4.284.
- `binomial_hull_cash_dividend`: Hull's dividend example, S = 52, K = 50, r = 10%, sigma = 40%, T = 5 months,
  a $2.06 dividend in 3.5 months, 5-step CRR, escrowed dividend. The American put is 4.44.
- `binomial_converges_to_bsm_european`: European trees match BSM (CRR 2000 steps within 5e-3, LR 201 steps within
  1e-4), and the tree Greeks match the BSM Greeks within 2e-3.
- `early_exercise_premium_deep_itm_put`: S = 60, K = 100, T = 1, r = 5%, sigma = 25%. The American put is exactly
  40 (exercise now); the European put is below 40. An American call with no dividends equals the BSM call.
- `american_call_dividend_early_exercise`: a deep in-the-money call (S = 100, K = 70) just before a $5 dividend is
  worth more than 0.50 above the European value.

## 4. Implied volatility

`cpp/src/pricing/iv.h`, `iv.cpp`.

| Option | Default |
|---|---|
| `sigma_min` | 0.001 |
| `sigma_max` | 5.0 |
| `price_tol` | 1e-8 dollars (American: at least 1e-7) |
| `max_iter` | 100 |

### European (BSM): `bsm_implied_vol`

1. **BadInput** if S, K or T is not positive or the price is not finite.
2. **BelowIntrinsic** if price < discounted forward intrinsic - tol. **AboveUpperBound** if price >
   `S e^(-qT)` (call) or `K e^(-rT)` (put) + tol.
3. Bracket: `f(sigma) = BSM(sigma) - price`. If `f(sigma_max) < -tol`: **AboveUpperBound** (sigma set to
   sigma_max). If `f(sigma_min) > tol`: **BelowMinVol** (sigma set to sigma_min).
4. Newton from the caller's sigma if it is above 0, or else from the Brenner-Subrahmanyam estimate
   `sigma0 = sqrt(2 pi / T) * price / S`, clamped to the bracket. Each step narrows the bracket (`f > 0` moves
   the top down, `f < 0` moves the bottom up) and tries `sigma - f / vega`, where vega is per 1.00 of sigma.
5. If the Newton step leaves the bracket, vega is below 1e-10, or more than 20 iterations have passed, Brent's method
   finishes on what is left of the bracket (`used_brent = true`). Brent stops when `|f| <= price_tol` or the
   interval is within `2e-15 |sigma| + 1e-12`.
6. **NoConvergence** if neither converges in `max_iter`.

### American: `american_implied_vol`

The tree's vega is a finite difference, so this solver uses Brent's method on the bracket and skips Newton.
BelowIntrinsic is checked against `max(S - K, 0)` or `max(K - S, 0)` for an American option (the discounted
forward intrinsic for a European tree), and AboveUpperBound against S (call) or K (put).

### Statuses

`ok`, `below_intrinsic`, `above_upper_bound`, `below_min_vol`, `no_convergence`, `bad_input` (the strings from
`to_string(IvStatus)`).

### Tests (`cpp/tests/test_pricing.cpp`)

- `iv_round_trip_grid`: 350 cases (7 strikes x 5 expiries x 5 vols x call/put, S = 100, r = 4%, q = 1%). Every
  case with at least $0.0001 of time value solves back to its vol within 1e-5. Cases with less time value are
  skipped because the vol cannot be identified.
- `iv_statuses`: for a call with S = 100, K = 80, T = 0.5, r = 5%, a price of 15 is below `S - K e^-rT = 21.98`
  (BelowIntrinsic), 100.5 is above S (AboveUpperBound), NaN is BadInput, and T = 0 is BadInput.
- `iv_american_round_trip`: American puts with a $1 dividend solve back within 1e-5. A price of 19 for a K = 120
  put at S = 100 is BelowIntrinsic.

## 5. Time to expiry and settlement

### Eastern time and DST

`cpp/src/core/calendar.*`. The options clock is US Eastern time with the US daylight saving rule in force since
2007. EDT (UTC-4) runs from the second Sunday of March at 2:00 AM to the first Sunday of November at 2:00 AM; EST
(UTC-5) applies the rest of the year. The 1:00-2:00 AM hour on the November change day is ambiguous, and OOA never
schedules anything in it. Dates before 2007 are not supported. Test `eastern_time_and_dst` (`test_calendar.cpp`):
in 2026, DST runs from March 8 to November 1; 4:00 PM ET on July 1 is 20:00 UTC, and on December 1 it is 21:00 UTC.

### Contract terms and settlement time

`cpp/src/core/contract.*`, `default_contract()`:

| Roots | Exercise | Settlement | Settle time | Underlying |
|---|---|---|---|---|
| SPX, NDX, RUT, DJX, VIX | European | cash | AM (opening print) | itself |
| SPXW, NDXP, RUTW, VIXW | European | cash | PM | SPX, NDX, RUT, VIX |
| XSP, XEO | European | cash | PM | itself (XSP is 1/10 of SPX) |
| OEX | American | cash | PM | itself |
| anything else (equities, ETFs) | American | physical (100 shares) | PM | the root, with a trailing digit removed (`AAPL1` -> `AAPL`) |

All of these get a multiplier of 100 (shares, or dollars per index point). A caller with better data, such as an
adjusted contract after a split, sets the fields itself.

### Expiry cutoff and time to expiry

`cpp/src/pricing/inputs.*`:

```
expiry_cutoff = 9:30 AM ET on the expiration date   (AM settled)
              = 4:00 PM ET on the expiration date   (PM settled)

years_between(a, b) = (b - a) / (365 * 86400 * 1e9)       ACT/365, in ns
T = years_to_expiry(now, contract) = max(0, years_between(now, expiry_cutoff))
```

T is calendar time and counts nights, weekends and holidays. It is not trading time. Test `expiry_cutoffs`
(`test_calendar.cpp`) checks these: AAPL and SPXW cut off at 21:00 UTC on 2026-12-18, SPX at 14:30 UTC, and from
9:30 AM ET on 12/11 to 4:00 PM ET on 12/18 is `(7 * 24 + 6.5) / (365 * 24)` years.

An order on a contract is rejected once `now >= expiry_cutoff` ("contract expired").

### Rate curve and dividend schedule

- `RateCurve`: a flat rate, or zero rates at tenors interpolated linearly in tenor, flat beyond the first and last
  tenor. `discount(t) = e^(-rate(t) t)`. An empty curve has rate 0. Test `rate_curve`: with points (0.25, 4%),
  (1.0, 5%) and (2.0, 4.5%), the rate is 4.5% at 0.625 years, 4.75% at 1.5 years, and 4% before 0.25 years.
- `DividendSchedule`: cash dividends by ex-date. `times(now, until)` returns those with `now < ex_date <= until`
  as years from now, in date order, for the tree. `dividends_pv(divs, r, from, to) = sum D_i e^(-r t_i)` over
  `from < t_i <= to`. Test `dividend_schedule`.

### What the session actually uses

The session prices with a flat rate (`SessionConfig.rate`, default 0.04) and `q = 0`. It does not use the rate
curve, the dividend schedule or the tree. Its only dividend input is `SessionConfig.dividends` (ticker, ex-date,
amount), which is used for early assignment (section 10). Dividends are not paid to or charged on share positions.

### Simplifications

- There are no exchange holidays: every weekday is a session with a 4:00 PM ET close. On the built-in NYSE early
  closes (2026-11-27, 2026-12-24, 2027-11-26, 2028-11-24) the close and PM settlement are at 1:00 PM. An expiration
  date is taken from the OCC symbol as given.
- AM settlement uses the last underlying print the session has seen before the expiry timer, which fires one second
  after 9:30 AM ET. This is not the exchange's special opening quotation (SOQ). The journal records the time of the
  print it used (`settlement_price_time`).
- Real AM-settled monthlies stop trading the day before expiration. OOA accepts orders on them until the 9:30 AM
  cutoff.

## 6. Volatility surface

`cpp/src/pricing/vol_surface.*`. One surface per underlying, built from the latest quotes.

### Build

For each quote with both a bid and an ask above 0, on the requested underlying (by `default_contract`, so SPXW
quotes go into the SPX surface), with `T > 0`:

```
F   = S e^((r - q) T)
mid = (bid + ask) / 2
```

- Only the out-of-the-money side is used: puts with `K < F`, calls with `K >= F`.
- The IV is the BSM implied vol of the mid. This is a European approximation for American equity options. On the
  OTM side the early exercise premium is small. Quotes whose IV does not solve with status `ok` are skipped.
- Points are grouped by expiry and sorted by strike. Each point stores `k = ln(K / F)`.

### Interpolation

- **Within an expiry (smile):** IV is linear in log-moneyness `k` between neighbouring strikes, and flat beyond the
  lowest and highest strike.
- **Across expiries:** total variance `w = sigma^2 T` is linear in T at the same `k`, where `k = ln(K / F(T))`
  uses the forward at the queried T:

```
w(k, T) = w_a(k) + (w_b(k) - w_a(k)) (T - T_a) / (T_b - T_a)
sigma(K, T) = sqrt(max(w, 0) / T)
```

- **Before the first expiry or after the last:** the first or last smile's vol at `k` (flat vol extrapolation).
  For `T <= 0`, the first smile's vol at the strike.

### Calendar check

`calendar_check()` returns "" when total variance never falls with T. For each pair of neighbouring expiries and
each strike point of the later smile, it requires `w_later(k) + 1e-12 >= w_earlier(k)`. Otherwise it reports the
first violation found.

### Worked examples (`cpp/tests/test_analysis.cpp`)

- `total_variance_interpolation`: two flat smiles, 0.20 at T = 0.1 and 0.30 at T = 0.5.
  `w_a = 0.20^2 * 0.1 = 0.004`, `w_b = 0.30^2 * 0.5 = 0.045`. At T = 0.3 (halfway):
  `w = 0.004 + (0.045 - 0.004) * 0.5 = 0.0245`, so `sigma = sqrt(0.0245 / 0.3) = 0.285774`. At T = 0.05 the vol is
  0.20 and at T = 2.0 it is 0.30. In a smile with 0.30 at K = 90, 0.25 at K = 100 and 0.22 at K = 110 (F = 100),
  the vol halfway in k between 90 and 100 is 0.275. At K = 70 it is 0.30 and at K = 130 it is 0.22. Lowering one
  later-expiry vol to 0.05 trips the calendar check.
- `surface_recovers_a_known_smile`: quotes priced from `sigma(k, T) = 0.20 + 0.05 T - 0.10 k` with a 1-cent market
  give back that vol within 2e-4 at every point. Puts lie below the forward and calls at or above it.

## 7. Fill model

`cpp/src/trading/orders.h`, `orders.cpp`, and `session.cpp` (`validate`, `validate_combo`, `work`,
`work_combo`). Fills are simulated against the displayed quote. A fill is never at the mid.

### Order checks at submission (`validate`)

- The quantity must be positive. The time in force is DAY or GTC. A limit or stop price, when required, must be
  positive. The contract must be valid and not past its expiry cutoff.
- **Market orders** are rejected with no quote ("no quote (market order)"), a buy with no ask ("no ask (market
  order)"), or a sell with a zero bid ("zero bid (market order)"). A limit order with no quote is accepted and
  waits.
- **Liquidity floor** (`FillConfig.min_open_interest`, `min_volume`): this applies to opening orders (BTO, STO)
  only. The order is rejected when open interest or the day's volume is below the floor. An unknown value (-1)
  fails the floor unless `unknown_passes` is set. Closing orders (BTC, STC) are never held back by the floor.
- **Position rules:** BTO is refused on a short position ("close it with BTC") and STO on a long one ("close it
  with STC"). STC needs `long - working closes >= qty`, and BTC needs `short - working closes >= qty`.
- **Buying power:** see section 8.

### Single-leg fill (`simulate_fill`)

```
slip = slippage_ticks * tick              (tick default $0.01, slippage default 0)
buy:  price = ask + slip;  limit: no fill if ask > limit, else price = min(ask + slip, limit)
sell: price = bid - slip;  limit: no fill if bid < limit, else price = max(bid - slip, limit)
      no fill if the sell price is <= 0
qty = remaining, capped by the displayed size (ask size for a buy, bid size for a sell) when
      cap_by_displayed_size is on (default) and the size is known (>= 0)
```

A partial fill leaves the order PartiallyFilled. It keeps working on later quotes until it fills, is
cancelled, or expires. Each fill's price, fee, the bid and ask at the time, and the position after the fill go to
the journal (`fill`; see [reference/journal.md](reference/journal.md)).

Tests (`test_trading.cpp`):

- `buys_at_ask_sells_at_bid_never_mid`: on a 2.00 x 2.10 quote, a buy fills at 2.10 and a sell at 2.00.
- `slippage_and_limits`: with 2 ticks of slippage, a buy fills at 2.12 and a sell at 1.98. A 2.11 buy limit fills
  at 2.11 (capped). A 2.05 buy limit does not fill ("ask above limit"). A 1.99 sell limit fills at 1.99. A market
  sell on a 0.01 bid does not fill (0.01 - 0.02 <= 0).
- `size_cap_by_displayed_size`: 25 wanted with 7 shown on the ask fills 7. An unknown size (-1) fills all 25.

Test `partial_fill_then_cancel` (`test_golden.cpp`): BTO 5 with a 2.10 limit, and 3 shown at the 2.10 ask. Three
fill with fees of 3 x 0.65 = 1.95. The ask moves to 2.20, over the limit, so nothing more fills. While the
order works, the reserve for the other 2 is `2 x 210 + 2 x 0.65 = 421.30`. The 11:00 cancel leaves 3 filled, 2
unfilled and nothing reserved. Cash is `100000 - 630 - 1.95 = 99368.05`.

### Stops (`stop_triggered`)

- A buy stop triggers when `ask > 0` and `ask >= stop`.
- A sell stop triggers when `bid > 0` and `bid <= stop`.
- Once triggered, a stop works as a market order and a stop limit as a limit order. The trigger is journaled
  (`stop_triggered`). Stops are single leg only.

Test `stop_and_stop_limit_orders` (`test_rules.cpp`):

- A sell stop at 1.50 triggers on a 1.40 x 1.50 quote and fills at the 1.40 bid.
- A buy stop at 3.00 triggers on 3.00 x 3.10 and fills at the 3.10 ask.
- A buy stop limit with a 3.00 stop and a 3.05 limit triggers on 3.00 x 3.10. It waits because the ask is over the
  limit, then fills at 3.05 on a 2.95 x 3.05 quote.
- Realized P&L on the stopped-out call is `(1.40 - 2.10) x 100 = -70`.

### Time in force

A DAY order expires at the close timer, 4:00:01 PM ET on its day (one second after the close, so prints stamped
16:00:00 are seen first). A GTC order survives the close. Tests `day_limit_order_expires_at_close` and
`gtc_survives_the_close`.

### Multi-leg (combo) orders: all or none (`simulate_combo`)

- Every leg is priced at its own ask (buy legs) or bid (sell legs), with slippage applied against the trader.
- The order fills only if every leg has a quote, a positive ask (buys) or bid (sells), a price above 0 after
  slippage, and enough displayed size for `remaining * ratio` on every leg. Otherwise nothing fills.
- The net price per combo, per share, is:

```
net = sum over buy legs (price * ratio) - sum over sell legs (price * ratio)
```

  `net > 0` is a debit and `net < 0` a credit. A limit combo fills only when `net <= limit`. A credit limit is
  negative: a limit of -1.50 means "a credit of at least 1.50".
- A combo needs two or more legs with positive ratios. Stop types are refused. In a cash account, a combo with a
  short leg (STO or BTC) is refused ("multi-leg orders with short legs need a margin account").
- Each leg is booked as its own trade. Each leg pays its own fee, computed as a first fill, so a per-order
  minimum applies to every leg.

Tests (`test_rules.cpp`):

- `vertical_spread_all_or_none`: BTO the 100 call at the 4.10 ask and STO the 105 call at the 2.00 bid, for a net
  debit of 2.10, 2 combos. The first quote shows only 1 on the 105 bid, so nothing fills. When 5 show, both combos
  fill at 10:30. Cash = `100000 - 2 x 210 - 4 x 0.65 = 99577.40`. The margin requirement is 0 (debit spread).
- `iron_condor_credit_limit`: buy the 90 put at 0.60, sell the 95 put at 1.20, sell the 110 call at 1.00, buy the
  120 call at 0.20: `net = 0.60 - 1.20 - 1.00 + 0.20 = -1.40`. That is worse than the -1.50 limit, so the order
  waits. When the 110 call bid rises to 1.10, net = -1.50 and it fills. Cash = `100000 + 150 - 4 x 0.65 =
  100147.40`. Requirement = `max(5, 10) x 100 = 1000`.

### Fees

`FeeSchedule`, loaded from a gxConfig file of `name = value` lines in dollars:

```
fill_fee(n, first) = max(per_contract * n, min_per_order if first fill) + regulatory_per_contract * n
```

| Field | Default | Charged |
|---|---|---|
| `per_contract` | $0.65 | every fill |
| `min_per_order` | 0 | commission floor on an order's first fill only |
| `regulatory_per_contract` | 0 | every fill (ORF/OCC pass-through) |
| `exercise_fee` | 0 | physical exercise of a long option |
| `assignment_fee` | 0 | physical assignment of a short option, including early assignment |

Cash-settled index options pay no exercise or assignment fee. Test `fee_schedule_from_config` (`test_trading.cpp`)
uses per_contract 0.50, min 1.00 and regulatory 0.03. One contract on the first fill costs `max(0.50, 1.00) + 0.03
= 1.03`. On a later fill it costs `0.50 + 0.03 = 0.53`. Four contracts on a first fill cost `max(2.00, 1.00) + 0.12
= 2.12`.

## 8. Accounts and buying power

`cpp/src/trading/session.cpp` (`account`, `collateral`, `reserve_for`, `validate`, `margin_bp_after`) and
`cpp/src/portfolio/margin.*`. `SessionConfig.account_type` is `cash` (default) or `margin`. All orders are option
orders. Shares appear only through exercise and assignment.

### Common definitions

```
market_value(position) = qty * mark * multiplier          (shorts are negative)
equity = cash + sum market_value                           (all positions)
unrealized(position) = market_value - basis
```

### Cash account

- **Long options** are paid in full. A buy reserves `qty * price * multiplier + fees` while it works. The price
  is the limit for a limit or stop-limit order. For a stop it is `max(stop, ask) + slip`, and otherwise
  `ask + slip`.
- **Cash-secured puts:** an STO put reserves, and while open holds as collateral, `strike * multiplier *
  contracts`. The premium received does not reduce the collateral. Closing with BTC releases it (the buying power
  check for that BTC adds it back).
- **Covered calls:** an STO call needs long shares of the underlying of at least `(short calls already open +
  working STO calls + this order) * multiplier`. Otherwise: "naked short call not allowed in a cash account".
- **Combos:** long legs only. The reserve is the estimated net debit plus the buy legs' fees.

```
collateral   = sum over short puts of strike * multiplier * contracts
buying_power = cash - collateral - reserved (working orders)
```

An order is refused when what it needs is more than the buying power ("insufficient buying power (need X, have
Y)").

Test `short_put_is_assigned` (`test_golden.cpp`): STO 1 95 put at the 1.50 bid. Cash = `100000 + 150 - 0.65 =
100149.35`, collateral = `95 x 100 = 9500`, buying power = `100149.35 - 9500 = 90649.35`. Test
`covered_call_after_exercise`: after exercise leaves 200 shares, STO 2 calls is covered and a third is refused.

### Margin account: Reg T / CBOE strategy-based

`compute_margin()` works per underlying, in Price units. For options, initial and maintenance are the same.
"Premium" below is the option's current mark per share (the mid when two-sided), not the sale price. `S` is the
underlying's spot (an SPXW position uses the SPX spot), `K` the strike, and `m` the multiplier.

| Position | Requirement per contract |
|---|---|
| Long option | paid in full; no loan value (its value is excluded from buying power) |
| Naked short call | `(premium + max(A S - max(K - S, 0), 0.10 S)) m` |
| Naked short put | `(premium + max(A S - max(S - K, 0), 0.10 K)) m` |
| `A` | 20% for equities, ETFs and VIX; 15% for broad-based index roots SPX, SPXW, XSP, NDX, NDXP, RUT, RUTW, DJX, OEX, XEO |
| Vertical or calendar spread (short paired with a long of the same type expiring the same day or later) | call: `max(K_long - K_short, 0) m`; put: `max(K_short - K_long, 0) m`; a debit spread is 0 |
| Iron condor / butterfly (a call spread and a put spread of the same expiry) | the larger of the two spreads' requirements |
| Short straddle / strangle (a naked call with a naked put) | the larger naked requirement + the other leg's premium x m |
| Covered call (short call against `m` long shares) | 0 (the stock carries its own margin) |
| Long stock | 50% of market value initial, 25% maintenance |
| Short stock | 50% initial, 30% maintenance |

On short stock: `margin.h` describes it as Reg T's 150%. The code charges 50% because the short sale proceeds
are already in cash and the short's market value is subtracted from equity. That comes to the same thing.

Integer division in Price units rounds the percentages down to $0.0001.

**Pairing** is greedy and deterministic. Positions are expanded to single contracts. Shorts are taken in contract
order, and each is paired with the unused long of the same type, expiring no earlier, that gives it the smallest
risk. Ties go to the lower strike, then the earlier expiry. Spreads of one expiry, keyed by the short leg's
expiry, are then combined: the largest call spread with the largest put spread, and so on, into condors. Unpaired
short calls are ranked by requirement, largest first, and long shares cover them in that order. Leftover naked
calls and naked puts are paired, largest with largest, into straddles or strangles. Whatever remains is charged
as naked.

**Buying power and margin calls** (`Session::account()`):

```
initial      = option requirement + stock initial
maintenance  = option requirement + stock maintenance
excess       = equity - long option value - maintenance
margin_call  = excess < 0
buying_power = equity - long option value - initial - reserved
```

A new opening order or BTC is checked by recomputing buying power as if the order had filled completely at its
estimated price. That means cash after the premiums and fees, positions after the trade (marked as now), and the
requirement after the trade, minus other working orders' reserves. If the result is below 0 the order is
refused: "insufficient buying power (margin: short X)". A BTC that leaves buying power no worse than now is always
allowed. At each 4:00 PM close, a margin account is checked. The journal gets `margin_call` when an account goes
into a call and `margin_call_met` when it comes out. The engine does not liquidate positions.

### Worked examples: `cpp/tests/test_margin.cpp`

S = 100 and m = 100 unless stated. Results are `option_requirement`.

| Test | Position | Arithmetic | Result |
|---|---|---|---|
| `naked_short_put` | short 95 put, premium 2.00 | `0.20 x 100 - 5 OTM = 15` vs `0.10 x 95 = 9.50` -> `(15 + 2) x 100` | 1700 |
| `naked_short_put` | short 70 put, premium 0.10 | `20 - 30 < 0` vs `0.10 x 70 = 7` -> `(7 + 0.10) x 100` | 710 |
| `naked_short_put` | 3 short 95 puts | `3 x 1700` | 5100 |
| `naked_short_call` | short 110 call, premium 1.00 | `20 - 10 = 10` vs `0.10 x 100 = 10` -> `(10 + 1) x 100` | 1100 |
| `naked_short_call` | short 90 call (ITM), premium 11 | `20 - 0 = 20` vs 10 -> `(20 + 11) x 100` | 3100 |
| `broad_index_uses_15_percent` | short SPXW 5800 put, premium 20, SPX = 6000 | `0.15 x 6000 - 200 = 700` vs `0.10 x 5800 = 580` -> `(700 + 20) x 100` | 72000 |
| `vertical_spreads` | short 95 put, long 90 put | width `5 x 100` | 500 |
| `vertical_spreads` | 2 short 105 calls, 2 long 110 calls | `2 x 5 x 100` | 1000 |
| `vertical_spreads` | long 100 call, short 105 call (debit) | long strike below short | 0 |
| `vertical_spreads` | short 110 call (12/18), long 120 call (12/11) | the long expires first: naked | 1100 |
| `calendar_spread` | short 100 call (12/18), long 100 call (1/15) | width 0 | 0 |
| `iron_condor_takes_the_larger_side` | 90/95 put spread (5), 110/120 call spread (10) | `max(500, 1000)` | 1000 |
| `short_straddle` | short 100 call and 100 put at 3.00 | each `(20 + 3) x 100 = 2300`; `2300 + 300` | 2600 |
| `short_straddle` | short 110 call at 1.00, short 90 put at 1.00 | call 1100; put `max(20 - 10, 9) + 1 = 11` -> 1100; `1100 + 100` | 1200 |
| `covered_call_and_stock` | short 110 call + 100 shares | covered: 0; stock initial `10000 / 2 = 5000`, maintenance `10000 / 4 = 2500` | 0 |
| `covered_call_and_stock` | 2 short 110 calls + 150 shares | one covered, one naked | 1100 |
| `covered_call_and_stock` | short 100 shares | initial 5000, maintenance `0.30 x 10000 = 3000` | (stock only) |

### Worked examples: whole sessions, `cpp/tests/test_rules.cpp`

`margin_naked_put_buying_power`: a $10,000 margin account. STO 1 95 put at the 2.00 bid with S = 100. The mark is
the mid, 2.05.

```
cash        = 10000 + 2.00 x 100 - 0.65                 = 10199.35
equity      = 10199.35 + (-1 x 2.05 x 100)              = 9994.35
requirement = (2.05 + max(20 - 5, 9.50)) x 100          = 1705
buying pwr  = 9994.35 - 0 (long options) - 1705 - 0     = 8289.35
```

A second order for 6 more is refused. Worked through `margin_bp_after`: cash after `10199.35 + 6 x 200 - 6 x 0.65 =
11395.45`, market value `-7 x 205 = -1435`, initial `7 x 1705 = 11935`, so buying power after = `11395.45 - 1435 -
11935 = -1974.55`, below 0.

`margin_call_when_the_underlying_falls`: STO 5 of the same puts.

```
cash        = 10000 + 5 x 200 - 5 x 0.65                = 10996.75
at entry:  initial 5 x 1705 = 8525;  buying power 10996.75 - 1025 - 8525 = 1446.75 (fits)
XYZ falls to 80, the put marks 15.10 (15.00 x 15.20):
requirement = 5 x (15.10 + max(0.20 x 80 - 0, 0.10 x 95)) x 100 = 5 x (15.10 + 16) x 100 = 15550
equity      = 10996.75 - 5 x 15.10 x 100                = 3446.75
excess      = 3446.75 - 0 - 15550                       = -12103.25  -> margin_call
```

One `margin_call` event is journaled at that day's close.

## 9. Ledger

`cpp/src/portfolio/ledger.*`. Double-entry bookkeeping in integer Price units. Debits are positive, and every
transaction's postings sum to exactly zero. An unbalanced transaction throws.

| Account | Meaning | Sign |
|---|---|---|
| `cash` | cash balance | debit |
| `pos:<instrument>` | cost basis of the open lots (a short's basis is minus its proceeds) | debit |
| `capital` | deposits | credit (negative) |
| `realized` | realized P&L | credit (a gain is negative; `realized_pnl()` returns it with gains > 0) |
| `fees` | fees paid | debit |

An instrument is `O:<compact OCC id>` (an option) or `S:<ticker>` (shares).

`trade(qty, unit, fee)`, where qty is signed (+ buy, - sell) and unit is the price per share:

```
closes lots of the opposite sign first in, first out:
  for each closed part of a lot:  realized += sign(lot) * take * (unit - lot.unit) * multiplier
  basis   -= sign(lot) * take * lot.unit * multiplier
the rest opens a new lot at unit
cash posting = -(qty * unit * multiplier) - fee
postings: cash, pos:<instrument> (basis change), realized (-realized), fees (+fee)
```

A trade can go through zero. A buy larger than a short position covers the short and opens a long with the rest.

Tests (`test_ledger.cpp`):

- `fifo_lots_and_realized_pnl`: buy 2 at 1.00 and 3 at 2.00, then sell 3 at 2.50. The sale closes the 2 at 1.00
  (+300) and 1 at 2.00 (+50), so realized = 350, with 2 left at a basis of 400. Cash = `10000 - 200 - 600 + 750 -
  5.20 = 9944.80`.
- `short_lots_and_flip_through_zero`: short 100 shares at 50 (basis -5000). Buying 150 at 45 covers the short
  (+500) and opens 50 long at 45 (basis 2250).

### Invariants checked after every event

With `SessionConfig.check_invariants` on (the default), `Session::check()` runs after every event:

1. `Ledger::check()`: every transaction balances; each account's balance equals the sum of its postings; all
   balances sum to zero; each `pos:` account equals its lots' `qty * unit * multiplier`; no empty lots; no mixed
   long and short lots in one instrument.
2. Journal cash (the running sum of every `cash` field written to the journal) equals ledger cash.
3. Orders: `0 <= filled <= quantity`; no negative reserve; no reserve left on an order that has ended; a Filled
   order has `filled == quantity`.
4. The equity identity: `cash + sum(basis of open positions) = capital + realized - fees`.

A failure is kept in `violations()` and journaled as `invariant_violation`. The session keeps running. Every golden
and rules test requires `violations()` to be empty.

## 10. Expiry, exercise, assignment and settlement

`cpp/src/trading/session.cpp`: `schedule_expiry`, `settle_expiry`, `settle_contracts`, `early_assignments`.

### Timers

When an opening fill happens, the session schedules:

- an expiry timer one second after the contract's cutoff (9:30:01 AM or 4:00:01 PM ET), one per (date, AM/PM);
- a close timer at 4:00:01 PM ET on every weekday from now to expiry. At each close the session expires DAY
  orders, runs early assignment (if enabled), runs the margin check (margin accounts), and writes the
  `end_of_day` snapshot.

### At expiry (`settle_expiry`)

1. Working orders on the expiring contracts expire first, including any combo with an expiring leg.
2. For each open position expiring at this date and settle time, the settlement price `s` is the latest underlying
   print the session holds.

```
intrinsic = max(s - K, 0)  (call)   or   max(K - s, 0)  (put)
```

3. If `intrinsic >= $0.01`, the option is exercised automatically (long), assigned (short) or cash settled:
   - **Cash settlement** (index options): the option is closed at its intrinsic value. Cash = `qty * intrinsic *
     multiplier`. No fee.
   - **Physical** (equities, ETFs): the option is closed at its intrinsic value, and then
     `shares = qty * multiplier * (+1 call, -1 put)` trade at `s` with the exercise fee (long) or the assignment fee
     (short). The two trades net to paying or receiving the strike.
4. Otherwise the option is closed at 0 (`expired_worthless`). If the session has no underlying price at all, the
   option also expires worthless, with the note "no settlement price: expired worthless". This applies even if the
   option would have been in the money.

There are no contrary exercise instructions and no "do not exercise" requests. Every option at least $0.01 in the
money is exercised or assigned.

### Worked examples (`cpp/tests/test_golden.cpp`)

`long_call_held_to_itm_expiry_is_exercised`: BTO 2 XYZ 12/18 100 calls at the 2.10 ask. XYZ prints 104.50 at the
close on expiry day.

```
buy:        cash -= 2 x 2.10 x 100 + 2 x 0.65            -420.00 - 1.30
exercise:   close the calls at 4.50 intrinsic           +2 x 4.50 x 100 = +900   (realized (4.50 - 2.10) x 200 = 480)
            buy 200 shares at 104.50                    -20900
cash        = 100000 - 420 - 1.30 + 900 - 20900          = 79578.70   (net: the 20000 strike)
shares 200, basis 20900;  equity = 79578.70 + 20900      = 100478.70 = 100000 + 480 - 1.30
```

`short_put_is_assigned`: STO 1 95 put at the 1.50 bid. XYZ settles at 92.

```
sell:       cash += 150 - 0.65                            100149.35   (collateral 9500 while open)
assignment: close the put at 3.00 intrinsic              -300          (realized 150 - 300 = -150)
            buy 100 shares at 92                         -9200
cash        = 100149.35 - 300 - 9200                      = 90649.35   (net: the 9500 strike)
shares 100, basis 9200;  equity = 90649.35 + 9200        = 99849.35 = 100000 - 150 - 0.65
```

`index_option_cash_settles`: BTO 1 SPXW 6000 call at 10.00. SPX settles at 6012.34, so cash rises by
`12.34 x 100 = 1234` and realized = 234. Cash = `100000 - 1000 - 0.65 + 1234 = 100233.35`.

`otm_long_expires_worthless_and_buying_power`: 3 calls bought at 2.10 expire with XYZ at 99.99. Realized = -630.

### Early assignment (`early_assignments`)

This is off by default (`EarlyAssignmentConfig.enabled = false`). When on, it runs at each weekday close. For
each short American option that does not expire that day, whose underlying has a price, and that is at least $0.01
in the money:

```
time_value = max(mark - intrinsic, 0)          (mark per section 11)
next       = the next weekday after today
p = p_dividend   (default 0.90)  if a call, and a dividend for the underlying goes ex on `next`, and time_value < its amount
p = p_deep_itm   (default 0.20)  else if time_value < deep_time_value (default $0.05)
each short contract is assigned if rng.uniform() < p     (rng = SplitMix64(seed), default seed 1)
```

Assigned contracts settle like a physical assignment, at the current spot and with the assignment fee. They are
journaled as `early_assignment` with the reason and the probability. The RNG is seeded once per session, so the
same configuration and data give the same assignments. Test `early_assignment_is_seeded` (`test_rules.cpp`)
sells 20 deep in-the-money puts (time value 0.03) and p = 0.5, and gets the same journal twice with seed 11.

`early_assignment_before_a_dividend` (`test_rules.cpp`): a margin account with p_dividend = 1. STO 1 90 call at
the 10.05 bid with S = 100. The mark is 10.10, so time value = 0.10, below the 0.50 dividend going ex the next day.
The call is assigned at the close.

```
sell:       cash += 1005 - 0.65                           101004.35
assignment: close the call at 10.00 intrinsic            -1000         (realized 1005 - 1000 = 5)
            sell 100 shares at 100                       +10000        (short 100 shares)
cash        = 100000 + 1004.35 + 9000                     = 110004.35
```

Without the dividend, and with p_deep_itm = 0, there is no assignment.

Real early assignment depends on what other holders do. OOA's model is a fixed probability per contract per close.

## 11. Marks, P&L, Greeks, attribution and scenarios

### Marks (`Session::mark`)

| Source | When | Value |
|---|---|---|
| `mid` | the quote has bid > 0 and ask > 0 | `(bid + ask) / 2`, rounded down to $0.0001 by integer division |
| `model` | otherwise, if the underlying has a price | BSM with `r = SessionConfig.rate` (0.04), `q = 0`, `sigma = model_vol` (0.30), rounded to $0.0001 |
| `last` | otherwise, if the quote has a last price | the last price |

With no source the mark is 0. Shares are marked at the underlying's last print. The account summary sets
`model_marks = true` when any option position is not marked at the mid.

Position P&L: `unrealized = qty * mark * multiplier - basis`, and realized P&L comes from the ledger. The daily
report's equity curve takes equity at each `end_of_day` snapshot. In test `daily_report` (`test_rules.cpp`), equity
after BTO 2 at 2.10 marked at 2.05 is `100000 - 421.30 + 2 x 2.05 x 100 = 99988.70`, and the max drawdown is
`99988.70 - 99883.05 = 105.65`.

### Book Greeks (`model_book`, `greeks`)

Each option position's IV is the BSM implied vol of its mark (European, q = 0, flat rate), falling back to
`model_vol` when that does not solve. The book's Greeks are BSM Greeks times `qty * multiplier`: delta, gamma,
theta per day and vega per point. Stock adds `qty` to delta.

### Greek P&L attribution (`cpp/src/portfolio/analytics.*`)

The attribution runs from state 0 to state 1, where a state is (spot, vol, T, r, q). The Greeks are taken at
state 0, and `n = qty * multiplier`:

```
dS = S1 - S0,  dvol = vol1 - vol0,  dt = T0 - T1 (years passed),  dr = r1 - r0

delta    = n * delta0 * dS
gamma    = n * 1/2 * gamma0 * dS^2
vega     = n * vega0 * dvol                 (vega0 per 1.00 of vol = vega_per_point * 100)
theta    = n * theta_per_year0 * dt
rho      = n * rho0 * dr                    (rho0 per 1.00 of r = rho_per_point * 100)
vanna    = n * d(vega)/dS * dS * dvol       (central difference, h = S0 * 1e-4)
volga    = n * 1/2 * d(vega)/dvol * dvol^2  (central difference, h = 1e-4)
total    = model value(state 1) - model value(state 0)
residual = total - (delta + gamma + vega + theta + rho + vanna + volga)
```

The parts always sum to the total exactly, because the residual takes whatever is left. A stock position is all
delta: `qty * dS`. The `/api/attribution` endpoint attributes each position from its state at the last
`end_of_day` snapshot to now. It reports rho + vanna + volga together as `other` (see
[reference/api.md](reference/api.md)).

Test `attribution_sums_to_total` (`test_analysis.cpp`): 3 long calls, 2 short puts and 200 shares. Spot moves 100 ->
101.5, vol 0.30 -> 0.31, one day passes. The residual is within 1% of the total (+0.05). A long call shows
delta > 0, gamma > 0, vega > 0 and theta < 0. The stock's delta is `200 x 1.5 = 300`.

### What-if scenarios (`what_if`)

Every position is repriced with BSM on a grid of spot and vol shifts at `days` forward:

```
S' = S * (1 + spot_pct / 100)
vol' = max(vol + vol_points / 100, 1e-4)
T' = max(T - days / 365, 0)
pnl = model value(S', vol', T') - model value(now)
```

The HTTP default grid is spot -10, -5, 0, 5, 10 and vol -5, 0, 5. Test `what_if_scenarios`: a long straddle gains
on big moves either way and with vol, and loses after 30 days of decay.

### Payoff at the horizon (`cpp/src/trading/ticket.*`)

This is used by the order preview and the Manual Trader window.

- The horizon is the first expiry among the legs.
- Legs expiring then are worth their intrinsic value. Later legs (a calendar's far leg) are valued with BSM at
  their IV, `r`, and `t_after = (days from the horizon to their expiry) / 365`. Stock is worth the price.
- `P&L(S) = sum over legs of qty * multiplier * (value(S) - entry)`, where entry is the price paid or received per
  share.
- `summarize()` evaluates the curve on an even grid plus every strike. It reports the largest profit and loss in
  the range, and breakevens from linear interpolation where the P&L changes sign. Profit is flagged unbounded when
  the net count of calls and shares (`qty * multiplier`) is positive, and loss when it is negative.
- The order preview scans from 0.6x to 1.4x of the range spanned by the strikes and the spot, in 300 steps. Leg
  entry is the limit, the stop, or the ask or bid with slippage. Each leg's IV is implied from its mark, falling
  back to `model_vol`.

Tests (`test_ticket.cpp`): a long 100 call at 2.10 has max loss -210, unbounded profit and a breakeven of 102.10. A
100/105 bull call spread for 2.10 has max profit `(5 - 2.10) x 100 = 290` and max loss -210. A 90/95/110/120 iron
condor for a 1.50 credit has max profit 150, max loss `(10 - 1.50) x 100 = -850` and two breakevens. A short
straddle has unbounded loss.

## 12. The options flow read and the AI risk gate

### Options flow read (`cpp/src/trading/strategy.cpp`, `options_read`)

This is a port of OSA's per-stock flow read. It is computed from the session's latest quote of each contract of
an underlying. It uses only quotes with volume > 0 that expire between 0 and `max_days` (default 30) calendar
days from today (ET).

| Field | Definition |
|---|---|
| `call_volume`, `put_volume` | sum of the quotes' day volume |
| `call_put_ratio` | calls / puts (99 if there are calls and no puts; 0 if neither) |
| `put_share` | puts / (calls + puts) |
| `ntm_calls`, `ntm_puts` | volume at strikes within 10% of the spot, expiring within 14 days |
| `top_call`, `top_put` | the contract with the most volume on each side |
| `near_*` | the same volumes, ratio and tag for expiries within 7 days, plus the busiest near contract and its distance from the spot in percent |
| `tag`, `near_tag` | `thin` if calls + puts < 500; `heavy_calls` if calls >= 3 x max(puts, 1); `heavy_puts` if puts >= 3 x max(calls, 1); else `balanced` |

Open interest change, tape side (buy or sell initiated) and short interest are not available. The example
strategy records them as `unknown`. Volume is cumulative day volume as quoted, with no trade direction. In
synthetic data the flow is made up: `SyntheticSource` raises volume by 10 per step, and on each day, chosen by its
own seeded RNG, multiplies call volume by 4, put volume by 4, or neither.

Test `options_read_tags` (`test_analysis.cpp`): XYZ at 101 with 900 + 400 calls and 200 puts expiring in 4 days
(a 5000-lot beyond 30 days is ignored). Calls = 1300, puts = 200, ratio 6.5, tag `heavy_calls` (near tag too), top
call the 100 call, ntm calls 1300. `read_tag(100, 100)` is `thin`, `(400, 600)` is `balanced`, and `(200, 900)` is
`heavy_puts`.

The example `FlowStrategy` is for research only. It buys one near-the-money contract of the nearest expiry more
than 2 days out when both tags agree (`heavy_calls` -> a call, `heavy_puts` -> a put). It sells at +50% or -50% of
the entry price, or one day before expiry, and holds one position per underlying.

### AI traders' risk gate (`cpp/src/agents/ai_trader.cpp`, `risk_check`)

Every entry an AI trader proposes must pass these checks, in order, before it is submitted. The first failure is
the refusal reason.

| Check | Default limit |
|---|---|
| quantity > 0 | |
| contracts in the order (`qty x ratio`, all legs) <= `max_contracts_per_order` | 10 |
| open option contracts + this order's opening contracts <= `max_open_contracts` | 40 |
| no new opening order once equity < day's starting equity - `max_daily_loss` | $2,000 |
| no naked shorts unless `allow_naked_shorts`: for each STO leg, BTO legs of the same type expiring no earlier must cover the STO legs of that type and expiry; for calls, every 100 shares held count as one covering leg | off |
| liquidity floor on every opening leg: a quote must exist; open interest >= `min_open_interest`, volume >= `min_volume`; unknown values fail unless `allow_unknown_liquidity` | 100, 10, off |
| the engine's own checks (`Session::preview`) pass | |
| requirement after the trade (initial margin; collateral in a cash account) / equity <= `max_margin_pct` | 50% |

Traders run in margin accounts by default. The rest (schedule, context, the plan format, exits and kill switch)
is in [ai_traders.md](ai_traders.md).

## Not verified

- The degenerate low-vol fallback in the binomial tree (section 3) is read from the code only. No test exercises it
  directly.
- The CRR 500-step value 4.283 and the LR value 4.284 are checked by the test to within 2e-3, so the third decimal
  is not exact.
- The -1974.55 shortfall for the second order in `margin_naked_put_buying_power` was worked out by hand from
  `margin_bp_after`. The test asserts only that the order is rejected for insufficient margin buying power.
