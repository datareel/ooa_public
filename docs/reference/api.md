# API reference

The engine serves a small HTTP/1.1 JSON API over a running session: account, positions, orders, quotes, the
chain, the vol surface, Greeks and what-if views, and virtual order entry. The OOA windows and the web UI use it.
This page reflects `cpp/src/api/http_api.cpp` and `http_api.h`, with the order rules from
`cpp/src/trading/session.cpp`. Every example below was captured from `automate/ooa_engine.sh demo` on 11/27/2026.

## Starting a server

The API is started by `ooa run` or `ooa live` with `--api-port`:

| Command | What it serves |
|---|---|
| `ooa run --data SRC ... --api-port P [--web DIR] [--hold SECONDS]` | the replay while it runs, then the finished session for `--hold` seconds (0 = until Ctrl-C or SIGTERM) |
| `ooa live ... --api-port P [--web DIR]` | the live paper trading session |
| `automate/ooa_engine.sh demo [PORT]` | `ooa run` on synthetic SYN quotes with three sample orders on a margin account, `--hold 0` |
| `automate/ooa_engine.sh live TICKERS [PORT]` | `ooa live` on Alpaca OPRA snapshots |

`ooa_engine.sh` uses port `$OOA_API_PORT`, default 8787, and data under `$OOA_DATA`, default `~/ooa_data`.
`--api-port 0` takes any free port; the command prints the one it got:

```
API on http://127.0.0.1:33145/
```

## Basics

- **Binding.** The server listens on 127.0.0.1 only (`ApiServer::start` defaults the bind address to
  `127.0.0.1`, and the CLI does not pass another). It is plain HTTP, no TLS: it is a local monitor and every order
  it takes is virtual.
- **Virtual orders.** `POST /api/order` goes into the same session as the replay or live feed: the session's order
  manager validates it, the fill simulator works it against the session's quotes, and every step is written to
  the session's journal (see [journal.md](journal.md)). Nothing goes to a broker.
- **Threading and locking.** One DataReel `ThreadPool` worker runs the accept loop and serves connections one at a
  time on that thread. Every GET reads the session under its mutex (`Session::mutex()`). `POST /api/order`,
  `/api/cancel` and `/api/replace` call `submit_now`, `cancel_now` and `replace_now`, which take the same lock.
  In a live session they also move the session clock up to the wall clock first. In a replay the order is stamped
  with the session's current time. `POST /api/preview` runs under the lock and changes nothing.
- **Money.** Money is held as integer units of 1/10,000 dollar and written as exact decimal JSON numbers with no
  trailing zeros (`98983.15`, `3`, `0.03`), never a binary float such as `4.7599999`. Model values (IV, Greeks,
  what-if P&L, payoff, attribution, surface) are doubles in the shortest round-trip form.
- **Money in requests.** `limit` and `stop` may be a JSON string (`"2.10"`) or a number. Both are read with the
  exact decimal parser.
- **JSON style.** `", "` between items and `": "` after keys, the same as Python `json.dumps`.
- **Requests.** The request line and headers must arrive within 64 KiB. The body is read to `Content-Length`;
  a body over 1 MiB closes the connection with no reply. Each read waits up to 10 seconds.
- **Responses.** Every response has `Content-Type` (`application/json` for the API), `Content-Length`,
  `Cache-Control: no-store` and `Connection: close`. The status line text is `OK` (200), `Bad Request` (400),
  `Not Found` (404), and `Error` for any other status (409, 422).
- **Errors.** An error body is `{"error": "<why>"}`. The exceptions are `/api/cancel`, `/api/replace` and a
  rejected `/api/order`, whose bodies are described below.
- **Query parameters** are URL-decoded (`%XX`, and `+` as a space).
- **Unknown routes.** A GET under `/api/` that is not listed returns 404 `{"error": "unknown endpoint /api/nope"}`.
  Any other method or path returns 404 `{"error": "not found"}`, unless it is a GET served from the web folder.

## Endpoints

| Method | Path | Parameters / body | Statuses |
|---|---|---|---|
| GET | `/api/account`, `/api/pnl` | none | 200 |
| GET | `/api/positions` | none | 200 |
| GET | `/api/orders` | none | 200 |
| GET | `/api/clock` | none | 200 |
| GET | `/api/quote` | `symbol` (OCC, required) | 200, 400, 404 |
| GET | `/api/chain` | `underlying` (required) | 200, 400 |
| GET | `/api/surface` | `underlying` (required) | 200, 404 |
| GET | `/api/whatif` | `spot`, `vol`, `days` (optional) | 200 |
| GET | `/api/greeks` | none | 200 |
| GET | `/api/history` | none | 200 |
| GET | `/api/attribution` | none | 200 |
| GET | `/api/activity` | none | 200 |
| GET | `/api/payoff` | none | 200 |
| POST | `/api/order` | order JSON | 200, 400, 422 |
| POST | `/api/cancel` | `{"order_id"}` | 200, 400, 409 |
| POST | `/api/replace` | `{"order_id", "qty", "limit", "stop"}` | 200, 400, 422 |
| POST | `/api/preview` | order JSON | 200, 400 |
| GET | `/`, `/<file>` | static files from `--web` | 200, 400, 404 |

The examples use `B=127.0.0.1:8811` (the demo engine on port 8811).

### GET /api/account and /api/pnl

Both return the account summary.

| Field | Type | Meaning |
|---|---|---|
| `account` | string | `cash` or `margin` |
| `cash` | money | ledger cash |
| `collateral` | money | cash account: short put collateral (strike x 100 per contract); 0 on margin |
| `reserved` | money | cash held for working orders |
| `buying_power` | money | cash: cash - collateral - reserved; margin: equity - long option value - initial requirement - reserved |
| `market_value` | money | positions at their marks |
| `equity` | money | cash + market value |
| `realized` | money | realized P&L |
| `unrealized` | money | market value - basis |
| `fees` | money | fees paid |
| `model_marks` | bool | an option position is marked by something other than the mid (model or last trade) |
| `initial_requirement` | money | margin account only |
| `maintenance_requirement` | money | margin account only |
| `excess` | money | margin account only: equity - long option value - maintenance |
| `margin_call` | bool | margin account only: excess < 0 |

```
curl -s $B/api/account
{"account": "margin", "cash": 98983.15, "collateral": 0, "reserved": 0, "buying_power": 96728.75, "market_value": 698, "equity": 99681.15, "realized": 0, "unrealized": -313, "fees": 5.85, "model_marks": false, "initial_requirement": 2190.4, "maintenance_requirement": 2190.4, "excess": 96728.75, "margin_call": false}
```

### GET /api/positions

An array, one object per open instrument.

| Field | Type | Meaning |
|---|---|---|
| `instrument` | string | `O:<compact OCC>` for an option, `S:<ticker>` for shares |
| `qty` | integer | signed position (short < 0) |
| `multiplier` | integer | 100 for options, 1 for shares |
| `basis` | money | cost of the position (negative for a short opened for a credit) |
| `mark` | money | per share |
| `mark_source` | string | `mid` (two-sided quote), `model` (BSM at the last spot), `last` (last trade, or the spot for shares), `none` |
| `market_value` | money | qty x mark x multiplier |
| `unrealized` | money | market value - basis |

```
curl -s $B/api/positions
[{"instrument": "O:SYN261218C00100000", "qty": 3, "multiplier": 100, "basis": 663, "mark": 1.42, "mark_source": "mid", "market_value": 426, "unrealized": -237}, {"instrument": "O:SYN261218P00090000", "qty": -2, "multiplier": 100, "basis": -6, "mark": 0.04, "mark_source": "mid", "market_value": -8, "unrealized": -2}, {"instrument": "O:SYN270115C00105000", "qty": 2, "multiplier": 100, "basis": 432, "mark": 1.68, "mark_source": "mid", "market_value": 336, "unrealized": -96}, {"instrument": "O:SYN270115C00115000", "qty": -2, "multiplier": 100, "basis": -78, "mark": 0.28, "mark_source": "mid", "market_value": -56, "unrealized": 22}]
```

### GET /api/orders

Every order of the session, in id order, working or ended.

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `symbol` | string | compact OCC, or `COMBO` |
| `intent` | string | `BTO`, `STO`, `BTC`, `STC`, or `COMBO` |
| `type` | string | `market`, `limit`, `stop`, `stop_limit` |
| `qty` | integer | ordered quantity (combos: number of combos) |
| `filled` | integer | |
| `average_price` | money | average fill price per share (a combo: net per combo) |
| `tif` | string | `DAY` or `GTC` |
| `state` | string | `new`, `accepted`, `partially_filled`, `filled`, `rejected`, `cancelled`, `expired` |
| `reason` | string | why it was rejected, cancelled or expired (`""` otherwise) |
| `tag` | string | the caller's tag |

The limit and the stop are not in this list; they are in the journal's `order` event.

```
curl -s $B/api/orders
[{"order_id": 1, "symbol": "SYN261218C00100000", "intent": "BTO", "type": "market", "qty": 3, "filled": 3, "average_price": 2.21, "tif": "DAY", "state": "filled", "reason": "", "tag": ""},
 {"order_id": 3, "symbol": "COMBO", "intent": "COMBO", "type": "market", "qty": 2, "filled": 2, "average_price": 1.77, "tif": "DAY", "state": "filled", "reason": "", "tag": ""},
 {"order_id": 6, "symbol": "SYN270115C00100000", "intent": "BTO", "type": "limit", "qty": 3, "filled": 0, "average_price": 0, "tif": "GTC", "state": "cancelled", "reason": "cancel requested", "tag": "doc"}]
// trimmed: 3 of the 9 orders, one per line here; the server writes one line
```

### GET /api/clock

| Field | Type | Meaning |
|---|---|---|
| `now` | string | the session time, Eastern, naive ISO |
| `ts` | integer | the session time, ns UTC |
| `live` | bool | the session follows the wall clock (`ooa live`) |

```
curl -s $B/api/clock
{"now": "2026-12-09T10:35:00", "ts": 1796830500000000000, "live": false}
```

### GET /api/quote?symbol=OCC

The session's latest quote of one contract, with its mark. `symbol` is required. It may be the compact OCC form
(`SYN261218C00100000`) or the 21-character form with the root padded by spaces (URL-encode the spaces).

| Field | Type | Meaning |
|---|---|---|
| `symbol` | string | compact OCC |
| `root`, `expiry`, `right` | string | OCC root, `YYYY-MM-DD`, `C` or `P` |
| `strike` | money | |
| `bid`, `ask`, `last` | money | |
| `bid_size`, `ask_size`, `volume`, `open_interest` | integer | -1 when unknown |
| `mark` | money | as in positions |
| `mark_source` | string | `mid`, `model`, `last`, `none` |

| Status | Body |
|---|---|
| 200 | the quote |
| 400 | `{"error": "symbol must be an OCC option symbol"}` |
| 404 | `{"error": "no quote for SYN261218C00999000"}` (no quote seen yet) |

```
curl -s "$B/api/quote?symbol=SYN261218C00100000"
{"symbol": "SYN261218C00100000", "root": "SYN", "expiry": "2026-12-18", "right": "C", "strike": 100, "bid": 1.39, "ask": 1.45, "bid_size": 50, "ask_size": 50, "last": 1.42, "volume": 30, "open_interest": 1000, "mark": 1.42, "mark_source": "mid"}
```

### GET /api/chain?underlying=TICKER

The latest quote of every contract of the underlying seen so far, in OCC order. `underlying` is required.

| Field | Type | Meaning |
|---|---|---|
| `underlying` | string | as given |
| `spot` | money or null | the last underlying print; null when none was seen |
| `contracts` | array | quote objects as in `/api/quote` without `mark` and `mark_source`, plus `iv` and `delta` |
| `contracts[].iv` | double or null | BSM implied vol from the mid, at the session rate. Null when there is no spot, the bid or ask is 0, or IV does not solve |
| `contracts[].delta` | double or null | BSM delta at that IV |

| Status | Body |
|---|---|
| 200 | the chain (an unknown underlying gives `{"underlying": "ZZZ", "spot": null, "contracts": []}`) |
| 400 | `{"error": "underlying is required"}` |

```
curl -s "$B/api/chain?underlying=SYN"
{"underlying": "SYN", "spot": 98.86, "contracts": [{"symbol": "SYN261211C00085000", "root": "SYN", "expiry": "2026-12-11", "right": "C", "strike": 85, "bid": 13.61, "ask": 14.16, "bid_size": 50, "ask_size": 50, "last": 13.88, "volume": 30, "open_interest": 1000, "iv": 0.7004176485893708, "delta": 0.9973935532243422}, {"symbol": "SYN261211C00105000", "root": "SYN", "expiry": "2026-12-11", "right": "C", "strike": 105, "bid": 0, "ask": 0.01, "bid_size": 0, "ask_size": 50, "last": 0, "volume": 30, "open_interest": 1000, "iv": null, "delta": null}]}
// trimmed: 2 of the 42 contracts
```

### GET /api/surface?underlying=TICKER

The implied vol surface built from the session's quotes of the underlying (`pricing::build_surface`).

| Field | Type | Meaning |
|---|---|---|
| `underlying` | string | |
| `spot` | double | the last underlying print, dollars |
| `smiles` | array | one per expiry |
| `smiles[].expiry` | string | `YYYY-MM-DD` |
| `smiles[].t` | double | years to expiry |
| `smiles[].forward` | double | the forward price |
| `smiles[].points` | array | `{"strike", "k", "iv", "side"}`: strike, log-moneyness, IV, `C` or `P` (the side the point was taken from) |
| `calendar_check` | string | `ok`, or what the calendar check found |

| Status | Body |
|---|---|
| 200 | the surface |
| 404 | `{"error": "no spot for ZZZ"}` (no underlying print, or `underlying` missing) |

```
curl -s "$B/api/surface?underlying=SYN"
{"underlying": "SYN", "spot": 98.86, "smiles": [{"expiry": "2026-12-11", "t": 0.00609779299847793, "forward": 98.88411605360768, "points": [{"strike": 95, "k": -0.04007172799821165, "iv": 0.2993427813395262, "side": "P"}, {"strike": 100, "k": 0.011221566389339016, "iv": 0.30148039765182094, "side": "C"}]}], "calendar_check": "ok"}
// trimmed: 1 of the 3 smiles (they had 2, 5 and 7 points)
```

### GET /api/whatif?spot=&vol=&days=

The book repriced under shifts. Each option is priced at the IV of its current mark, or at the session's model vol
when that IV does not solve. Options whose underlying has no spot are left out.

| Parameter | Type | Default | Meaning |
|---|---|---|---|
| `spot` | comma list of numbers | `-10,-5,0,5,10` | spot shifts, percent |
| `vol` | comma list of numbers | `-5,0,5` | vol shifts, vol points |
| `days` | number | 0 | days forward |

| Field | Type | Meaning |
|---|---|---|
| `positions` | integer | positions in the book that was repriced |
| `grid` | array | `{"spot_pct", "vol_points", "days", "pnl"}`, one per spot x vol pair; `pnl` in dollars (double) |

```
curl -s "$B/api/whatif?spot=-5,5&vol=0&days=2"
{"positions": 4, "grid": [{"spot_pct": -5, "vol_points": 0, "days": 2, "pnl": -619.1119873427091}, {"spot_pct": 5, "vol_points": 0, "days": 2, "pnl": 1140.861385134459}]}
```

With no parameters the grid has 15 rows (5 spot shifts x 3 vol shifts, `days` 0).

### GET /api/greeks

Dollar Greeks of the book. Per position: delta in shares (qty x multiplier x delta), gamma per $1, theta per
calendar day, vega per vol point. A stock position has `iv` 0 and delta = its share count.

| Field | Type | Meaning |
|---|---|---|
| `positions[]` | array | `{"instrument", "qty", "spot", "iv", "delta", "gamma", "theta", "vega"}` (doubles) |
| `total` | object | `{"delta", "gamma", "theta", "vega"}` of the whole book |

```
curl -s $B/api/greeks
{"positions": [{"instrument": "O:SYN261218C00100000", "qty": 3, "spot": 98.86, "iv": 0.3005635191148484, "delta": 126.82190692744082, "gamma": 24.858428487185886, "theta": -31.392531880841375, "vega": 18.456840159349383}], "total": {"delta": 176.4891060632397, "gamma": 27.09582831692379, "theta": -34.558784968539044, "vega": 30.17363209908665}}
// trimmed: 1 of the 4 positions
```

### GET /api/history

One row per `end_of_day` the session has written, oldest first.

| Field | Type |
|---|---|
| `date` | string `YYYY-MM-DD` |
| `equity`, `cash`, `realized`, `unrealized`, `fees` | money |

```
curl -s $B/api/history
[{"date": "2026-12-07", "equity": 99866.65, "cash": 98983.15, "realized": 0, "unrealized": -127.5, "fees": 5.85}, {"date": "2026-12-08", "equity": 99842.15, "cash": 98983.15, "realized": 0, "unrealized": -152, "fees": 5.85}]
```

### GET /api/attribution

Greek P&L attribution of each position from its market state at the last close to now. Positions opened since the
last close are left out.

| Field | Type | Meaning |
|---|---|---|
| `since` | string | the date of the last `end_of_day`, or `""` |
| `positions[]` | array | `{"instrument", "total", "delta", "gamma", "vega", "theta", "other", "residual"}` (dollars, doubles); `other` = rho + vanna + volga |
| `total` | object | the same fields summed |

```
curl -s $B/api/attribution
{"since": "2026-12-08", "positions": [{"instrument": "O:SYN261218C00100000", "total": -120.00000000018076, "delta": -103.11424095396211, "gamma": 6.094348751855987, "vega": 0.9163070052817232, "theta": -24.07930054748446, "other": -0.011773789437455587, "residual": 0.19465953356555588}], "total": {"total": -160.9999998787523, "delta": -140.01114547279388, "gamma": 6.752518268954454, "vega": -1.2912384141004338, "theta": -27.033106276882513, "other": -0.18376971389285096, "residual": 0.7667417299629209}}
// trimmed: 1 of the 4 positions
```

### GET /api/activity

The last journal lines the session wrote (up to 300), oldest first, as a JSON array of the journal objects. See
[journal.md](journal.md) for their shapes. This is an in-memory copy. It also holds lines written after
`ooa run` finished its replay and closed the journal file (see the note under Order entry).

```
curl -s $B/api/activity
[{"time": "2026-12-07T09:30:00", "event": "start", "ts": 1796653800000000000, "cash": 100000, "account": "margin", ...},
 ...,
 {"time": "2026-12-09T10:35:00", "event": "stop_triggered", "ts": 1796830500000000000, "order_id": 9, "stop": 1.5, "bid": 1.39, "ask": 1.45}]
// trimmed: 3 of 33 lines, and the start line's fields
```

### GET /api/payoff

The payoff of the current book at its first option expiry (the horizon). Options that expire later are valued at
the horizon with BSM at their current IV. Entry prices are each position's basis per share.

| Field | Type | Meaning |
|---|---|---|
| `max_profit`, `max_loss` | double | dollars over the curve's range |
| `unbounded_profit`, `unbounded_loss` | bool | above the top of the range the net call and share quantity is long (profit grows without limit) or short (loss grows without limit) |
| `breakevens` | array of double | underlying prices |
| `curve` | array of `[price, pnl]` | over 0.6 x the lowest to 1.4 x the highest strike or spot. The 300-point curve is thinned to every n-th point, n = size / 120 (153 points here) |
| `positions` | integer | positions in the payoff |
| `horizon` | string | the first option expiry, `""` when the book has no options |

With no positions the body is `{"positions": 0}`.

```
curl -s $B/api/payoff
{"max_profit": 19282.86062006245, "max_loss": -8211, "unbounded_profit": true, "unbounded_loss": false, "breakevens": [102.07345184887713], "curve": [[54, -8211], [54.71333333333333, -8068.333333333334]], "positions": 4, "horizon": "2026-12-18"}
// trimmed: 2 of the 153 curve points
```

## Order entry

All POST bodies must be a JSON object. Anything else gives 400 `{"error": "body must be a JSON object"}`.

Note for `ooa run`: when the replay ends, `ooa run --api-port` keeps serving (`--hold`) the finished session.
Orders sent then are validated, filled against the last quotes and written to the journal at once; when the hold
ends (Ctrl-C, SIGTERM or `--hold` seconds) a final `snapshot` line records the books. No more quotes or timers run
while held, so a working order stays working and a DAY order does not expire. In `ooa live` every order is written
as it happens.

### The order JSON (POST /api/order and /api/preview)

| Field | Type | Default | Meaning |
|---|---|---|---|
| `intent` | string | | `BTO`, `STO`, `BTC` or `STC`. Required for a single-leg order; ignored when `legs` is given (the order becomes `COMBO`) |
| `symbol` | string | | OCC symbol, compact or 21-character. Required unless `legs` is given |
| `qty` | integer | 0 | contracts, or combos for a multi-leg order; must be > 0 |
| `type` | string | `limit` if `limit` is non-zero, else `market` | `market`, `limit`, `stop`, `stop_limit` |
| `limit` | money (string or number) | 0 | single leg: price per share; combo: net per combo (debit > 0, credit < 0) |
| `stop` | money (string or number) | 0 | stop price for `stop` / `stop_limit` (single leg only) |
| `tif` | string | `DAY` | `DAY` or `GTC` |
| `tag` | string | `""` | kept on the order and in the journal |
| `decision` | object | `{}` | the inputs behind the order. Kept on the order and written to the journal's `order` and `fill` events. String values are kept as given; other values as their JSON text |
| `legs` | array | | multi-leg: `[{"intent", "symbol", "ratio"}]`, `ratio` defaults to 1; two or more legs |

A sell stop triggers when the bid is at or below the stop; a buy stop when the ask is at or above it.

The 400 replies come from reading the JSON:

| Body | Cause |
|---|---|
| `{"error": "bad limit or stop"}` | `limit` or `stop` is not a decimal amount |
| `{"error": "bad leg symbol"}` | a leg's `symbol` is not an OCC symbol |
| `{"error": "symbol must be an OCC option symbol"}` | single-leg `symbol` missing or not OCC |

The session then checks the order. Each of these rejects it: quantity, time in force, limit/stop sign, contract
expired, no quote for a market order, the liquidity floor, closing more than is held, opening against an opposite
position, and buying power. Cash accounts also refuse naked short calls and multi-leg orders with short legs. The
reason strings are in `Session::validate` and `Session::validate_combo` (`cpp/src/trading/session.cpp`).

### POST /api/order

Submits a virtual order. The reply is written after the session has accepted or rejected the order and worked it
once against the latest quote, so a marketable order can come back already filled.

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `state` | string | the order state right after submission |
| `reason` | string | the reject reason, `""` otherwise |
| `filled` | integer | |
| `average_price` | money | |

| Status | When |
|---|---|
| 200 | accepted (working, partially filled or filled) |
| 400 | the body could not be read (above) |
| 422 | rejected by the session; `state` is `rejected` and `reason` says why |

Market order with a decision record:

```
curl -s -X POST $B/api/order -d '{"intent": "BTO", "symbol": "SYN261218C00105000", "qty": 1, "type": "market", "tag": "doc", "decision": {"why": "api example"}}'
{"order_id": 4, "state": "filled", "reason": "", "filled": 1, "average_price": 0.26}
```

A GTC limit below the market stays working:

```
curl -s -X POST $B/api/order -d '{"intent": "BTO", "symbol": "SYN270115C00100000", "qty": 2, "limit": "3.00", "tif": "GTC", "tag": "doc"}'
{"order_id": 5, "state": "accepted", "reason": "", "filled": 0, "average_price": 0}
```

A two-leg debit spread:

```
curl -s -X POST $B/api/order -d '{"qty": 1, "limit": "3.00", "tag": "doc", "legs": [{"intent": "BTO", "symbol": "SYN270115C00100000", "ratio": 1}, {"intent": "STO", "symbol": "SYN270115C00110000", "ratio": 1}]}'
{"order_id": 8, "state": "filled", "reason": "", "filled": 1, "average_price": 2.8}
```

A stop order (triggered and filled at once here, because the bid 1.39 was already below the stop):

```
curl -s -X POST $B/api/order -d '{"intent": "STC", "symbol": "SYN261218C00100000", "qty": 1, "type": "stop", "stop": "1.50", "tif": "GTC"}'
{"order_id": 9, "state": "filled", "reason": "", "filled": 1, "average_price": 1.39}
```

Rejected (HTTP 422):

```
curl -s -X POST $B/api/order -d '{"intent": "STC", "symbol": "SYN261218P00090000", "qty": 1}'
{"order_id": 7, "state": "rejected", "reason": "not enough long contracts to close", "filled": 0, "average_price": 0}
```

Bad money (HTTP 400):

```
curl -s -X POST $B/api/order -d '{"intent": "BTO", "symbol": "SYN261218C00100000", "qty": 1, "limit": "abc"}'
{"error": "bad limit or stop"}
```

### POST /api/cancel

| Field | Type | Required | Meaning |
|---|---|---|---|
| `order_id` | integer | yes | the order to cancel |

| Status | Body |
|---|---|
| 200 | `{"cancelled": true}` |
| 400 | `{"error": "order_id is required"}` (missing or not an integer) |
| 409 | `{"cancelled": false}`: unknown order, or not working. The journal gets a `cancel_refused` event |

```
curl -s -X POST $B/api/cancel -d '{"order_id": 6}'
{"cancelled": true}
curl -s -X POST $B/api/cancel -d '{"order_id": 6}'
{"cancelled": false}
```

### POST /api/replace

Cancels a working order and submits a new one with the changes. The new order keeps the old one's legs, intent,
type, tif, tag and decision record, and adds `"replaces": "<old id>"` to the decision.

| Field | Type | Required | Meaning |
|---|---|---|---|
| `order_id` | integer | yes | the working order |
| `qty` | integer | no | new total quantity (0 or missing = the old quantity); the new order is for this minus what has filled |
| `limit` | money | no | new limit (0 or missing = the old one) |
| `stop` | money | no | new stop (0 or missing = the old one) |

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | the new order's id, 0 when nothing was replaced |
| `state` | string | the new order's state, `none` when nothing was replaced |
| `reason` | string | why it failed (`unknown order`, `order not working`, `the new quantity is not above what has filled`, or the new order's reject reason) |

| Status | When |
|---|---|
| 200 | the new order was accepted |
| 400 | `{"error": "order_id is required"}` or `{"error": "bad limit or stop"}` |
| 422 | nothing replaced, or the new order was rejected (the old one is cancelled by then) |

```
curl -s -X POST $B/api/replace -d '{"order_id": 5, "limit": "3.10", "qty": 3}'
{"order_id": 6, "state": "accepted", "reason": ""}
curl -s -X POST $B/api/replace -d '{"order_id": 5, "limit": "3.20"}'
{"order_id": 0, "state": "none", "reason": "order not working"}
```

### POST /api/preview

What an order would do, without placing it. Takes the order JSON. It returns 200 when the body reads, even if the
order would be rejected (`ok` false). It returns 400 for the same body errors as `/api/order`.

| Field | Type | Meaning |
|---|---|---|
| `ok` | bool | the order would pass validation |
| `reason` | string | why it would be rejected, `""` when ok |
| `legs[]` | array | `{"symbol", "intent", "qty", "price", "bid", "ask"}`. `price` is the estimated fill: the ask for a buy or the bid for a sell, with slippage, or the limit |
| `net` | money | per combo, per share (debit > 0, credit < 0) |
| `fees` | money | |
| `cash_change` | money | the whole order, fees included |
| `buying_power_before`, `buying_power_after` | money | |
| `requirement_before`, `requirement_after` | money | margin: initial requirement; cash: put collateral |
| `greeks_before`, `greeks_after` | object | `{"delta", "gamma", "theta", "vega"}` of the book |
| `payoff` | object | the ticket alone at the first expiry of its legs, shaped as in `/api/payoff` without `positions` and `horizon` |

```
curl -s -X POST $B/api/preview -d '{"qty": 1, "limit": "0.50", "legs": [{"intent": "BTO", "symbol": "SYN270115C00100000", "ratio": 1}, {"intent": "STO", "symbol": "SYN270115C00110000", "ratio": 1}]}'
{"ok": true, "reason": "", "legs": [{"symbol": "SYN270115C00100000", "intent": "BTO", "qty": 1, "price": 3.51, "bid": 3.37, "ask": 3.51}, {"symbol": "SYN270115C00110000", "intent": "STO", "qty": 1, "price": 0.71, "bid": 0.71, "ask": 0.74}], "net": 2.8, "fees": 1.3, "cash_change": -281.3, "buying_power_before": 96728.75, "buying_power_after": 96374.95, "requirement_before": 2190.4, "requirement_after": 2190.4, "greeks_before": {"delta": 176.4891060632397, "gamma": 27.09582831692379, "theta": -34.558784968539044, "vega": 30.17363209908665}, "greeks_after": {"delta": 210.00896415838673, "gamma": 28.807744285507376, "theta": -36.95911110471712, "vega": 35.29794572666532}, "payoff": {"max_profit": 720.0000000000009, "max_loss": -280, "unbounded_profit": false, "unbounded_loss": false, "breakevens": [102.8], "curve": [[59.315999999999995, -280], [59.947226666666666, -280]]}}
// trimmed: 2 of the payoff curve points
```

A preview that would be rejected:

```
curl -s -X POST $B/api/preview -d '{"intent": "STC", "symbol": "SYN261218C00105000", "qty": 1}'
{"ok": false, "reason": "not enough long contracts to close", "legs": [{"symbol": "SYN261218C00105000", "intent": "STC", "qty": 1, "price": 0.24, "bid": 0.24, "ask": 0.26}], ...}
// trimmed: the remaining fields
```

## Static files

When `--web DIR` is given, any other GET path is served from that folder: `/` is `index.html`. A path that contains
`..` gives 400 `{"error": "bad path"}`, and a missing file gives 404 `{"error": "not found"}`. Content types by
extension: `.html`, `.js`, `.css` (UTF-8), `.json`, `.svg`; anything else is `application/octet-stream`. The demo
engine serves `cpp/web` (its `index.html`). Without `--web`, these paths return 404.

```
curl -s -i $B/
HTTP/1.1 200 OK
Content-Type: text/html; charset=utf-8
Content-Length: 11204
Cache-Control: no-store
Connection: close
```

## Not verified

- Live sessions (`ooa live --api-port`, the wall-clock stamping in `submit_now` / `cancel_now` / `replace_now`) were
  read from the source only; the examples are from the replay engine.
- The behaviour under many concurrent connections was not exercised. From the source, connections are served one at
  a time.
- The 21-character OCC form in `/api/quote?symbol=` (with URL-encoded spaces) was not sent; the parser accepts
  both forms (`parse_occ`), and only the compact form was used here.
- A body over 1 MiB and a slow client timing out were not tested; both are described from `serve_one`.
