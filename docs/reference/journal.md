# Journal reference

Every OOA session writes a journal: one JSON object per line (JSONL), one line per order, fill and lifecycle event.
This page covers the line format, every event and its fields, the decision record carried on orders, the files an
AI trader writes in its folder, and what restart recovery, the report and the scoreboard read back. It reflects
`cpp/src/trading/session.cpp` (`Journal::append` and every `journal_.append` call), `session.h`,
`cpp/src/trading/recovery.cpp`, `cpp/src/trading/report.cpp`, `cpp/src/agents/ai_trader.cpp`,
`cpp/src/agents/trader_runner.cpp` and `cpp/src/agents/scoreboard.cpp`. The examples are real lines from
`cpp/bin/ooa run` and `ooa traders run` on synthetic or hand-written quotes (11/27/2026). Long lines are trimmed
where marked.

## Where journals are written

| Writer | Path |
|---|---|
| `ooa run ... --journal OUT` | `OUT` (truncated at the start) |
| `ooa live ... --journal FILE [--resume]` | `FILE`; `--resume` recovers it and appends, else it is truncated. Each line is flushed at once |
| `automate/ooa_engine.sh demo` | `$OOA_DATA/demo/journal.jsonl` |
| `automate/ooa_engine.sh live` | `$OOA_DATA/live/journal.jsonl` (with `--resume`) |
| `ooa traders run --out DIR`, `ooa traders live --out DIR` | `DIR/<trader>/journal.jsonl`, one per AI trader |

`$OOA_DATA` defaults to `~/ooa_data`.

## Line shape

```
{"time": "2026-12-07T10:00:00", "event": "accepted", "ts": 1796655600000000000, "order_id": 1, "reserved": 664.95}
```

| Field | Type | Meaning |
|---|---|---|
| `time` | string | the event time in US Eastern, naive ISO `YYYY-MM-DDTHH:MM:SS` (no offset) |
| `event` | string | the event name |
| `ts` | integer | the same time in ns since the Unix epoch, UTC (the session clock) |
| ... | | the event's fields, in the order listed below |

The format follows OSA's ledger:

- `", "` between items and `": "` after keys, the same as Python `json.dumps` defaults. Output is ASCII only.
- Keys keep the order they were added in. The same inputs give the same bytes.
- Money is held as integer units of 1/10,000 dollar and written as exact decimal numbers with no trailing zeros:
  `2.21`, `3`, `-0.0005`. It is never a binary float. Readers in OOA re-read money through the decimal parser
  (`parse_money`), not as a double.
- Other doubles (probabilities) use the shortest round-trip form.

Money fields are in dollars. `cash` fields are the signed change to account cash (paid < 0, received > 0).
Option quantities are contracts and share quantities are shares.

## Events

| Event | Written when |
|---|---|
| `start` | the session is created (also on a resume, before `restart`) |
| `order` | an order is submitted (before validation) |
| `accepted` | the order passed validation |
| `rejected` | the order failed validation |
| `fill` | the order (single leg or combo) filled, fully or partly |
| `cancelled` | a cancel request, a replace, or an end of working orders other than expiry |
| `cancel_refused` | a cancel of an unknown or ended order |
| `replace` | a working order is replaced (after its `cancelled`, before the new `order`) |
| `expired` | a DAY order at the close, or a working order on a contract at its expiry |
| `stop_triggered` | a stop or stop-limit order's trigger was hit |
| `exercise` | a long physical option in the money at expiry |
| `assignment` | a short physical option in the money at expiry |
| `early_assignment` | a short American option assigned at a close before expiry (when enabled) |
| `cash_settlement` | a cash-settled (index) option in the money at expiry |
| `expired_worthless` | an option out of the money (less than $0.01 in) at expiry, or with no settlement price |
| `end_of_day` | the daily close timer (4:00:01 PM ET each weekday a position or DAY order needs it) |
| `snapshot` | the end of the session run |
| `margin_call` | margin account: the close check finds excess < 0 and there was no call |
| `margin_call_met` | margin account: a call was open and excess is back to >= 0 |
| `restart` | a session resumed from its journal |
| `data_error` | the market data source stopped with an error |
| `invariant_violation` | a books check failed after an event |

Timers run one second after their time, so prints stamped exactly at 16:00:00 are seen first. The close timer is
scheduled for every weekday from an opening fill up to the contract's expiry, and for the day of each DAY order. It
does not skip market holidays (a replay wrote `end_of_day` on 2026-12-25 and 2027-01-01).

### start

| Field | Type | Meaning |
|---|---|---|
| `cash` | money | starting cash (`--cash`, default 100000) |
| `account` | string | `cash` or `margin` |
| `fees` | object | `per_contract`, `min_per_order`, `regulatory_per_contract`, `exercise_fee`, `assignment_fee` (money) |
| `fill` | object | `slippage_ticks` (integer), `tick` (money), `cap_by_displayed_size` (bool), `min_open_interest`, `min_volume` (integers), `unknown_passes` (bool) |
| `early_assignment` | object | `enabled` (bool), `p_dividend`, `p_deep_itm` (doubles), `deep_time_value` (money), `seed` (integer) |
| `mode` | string | always `virtual` |

```
{"time": "2026-12-10T09:30:00", "event": "start", "ts": 1796913000000000000, "cash": 100000, "account": "margin", "fees": {"per_contract": 0.65, "min_per_order": 0, "regulatory_per_contract": 0, "exercise_fee": 0, "assignment_fee": 0}, "fill": {"slippage_ticks": 0, "tick": 0.01, "cap_by_displayed_size": true, "min_open_interest": 0, "min_volume": 0, "unknown_passes": false}, "early_assignment": {"enabled": false, "p_dividend": 0.9, "p_deep_itm": 0.2, "deep_time_value": 0.05, "seed": 1}, "mode": "virtual"}
```

### order

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | the session's id (1, 2, ...) |
| `symbol` | string | compact OCC, or `COMBO` |
| `intent` | string | `BTO`, `STO`, `BTC`, `STC`, or `COMBO` |
| `side` | string | single leg only: `buy` or `sell` |
| `legs` | array | combo only: `{"symbol", "intent", "ratio"}` per leg |
| `type` | string | `market`, `limit`, `stop`, `stop_limit` |
| `limit` | money or null | limit and stop-limit orders; null otherwise. A combo's limit is the net per combo (debit > 0, credit < 0) |
| `stop` | money | present only for stop and stop-limit orders |
| `qty` | integer | contracts (combos: number of combos) |
| `tif` | string | `DAY` or `GTC` |
| `tag` | string | the submitter's tag (`ai:<trader>` for AI traders) |
| `state` | string | `new` |
| `decision` | object | the decision record (below); `{}` when none was given |

```
{"time": "2026-12-07T10:00:00", "event": "order", "ts": 1796655600000000000, "order_id": 1, "symbol": "SYN261218C00100000", "intent": "BTO", "side": "buy", "type": "market", "limit": null, "qty": 3, "tif": "DAY", "tag": "", "state": "new", "decision": {"why": "demo"}}
{"time": "2026-12-07T10:30:00", "event": "order", "ts": 1796657400000000000, "order_id": 3, "symbol": "COMBO", "intent": "COMBO", "legs": [{"symbol": "SYN270115C00105000", "intent": "BTO", "ratio": 1}, {"symbol": "SYN270115C00115000", "intent": "STO", "ratio": 1}], "type": "market", "limit": null, "qty": 2, "tif": "DAY", "tag": "", "state": "new", "decision": {}}
{"time": "2026-12-09T10:35:00", "event": "order", "ts": 1796830500000000000, "order_id": 9, "symbol": "SYN261218C00100000", "intent": "STC", "side": "sell", "type": "stop", "limit": null, "stop": 1.5, "qty": 1, "tif": "GTC", "tag": "", "state": "new", "decision": {}}
```

### accepted

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `reserved` | money | cash held for the order while it works |

```
{"time": "2026-12-07T10:00:00", "event": "accepted", "ts": 1796655600000000000, "order_id": 1, "reserved": 664.95}
```

### rejected

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `reason` | string | the validation failure (strings in `Session::validate` / `validate_combo`) |

```
{"time": "2026-12-09T10:35:00", "event": "rejected", "ts": 1796830500000000000, "order_id": 7, "reason": "not enough long contracts to close"}
```

### fill (single leg)

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `symbol` | string | compact OCC |
| `intent` | string | `BTO`, `STO`, `BTC`, `STC` |
| `qty` | integer | contracts in this fill |
| `price` | money | fill price per share: a buy at the ask, a sell at the bid, with slippage, never past the limit |
| `fee` | money | the fee of this fill |
| `cash` | money | cash change, fee included |
| `realized` | money | realized P&L of this fill (closing trades) |
| `bid`, `ask` | money | the quote the fill was made against |
| `filled` | integer | the order's filled total so far |
| `remaining` | integer | still to fill |
| `state` | string | `filled` or `partially_filled` |
| `position` | integer | the contract's position after the fill |
| `decision` | object | the order's decision record |

```
{"time": "2026-12-07T10:00:00", "event": "fill", "ts": 1796655600000000000, "order_id": 1, "symbol": "SYN261218C00100000", "intent": "BTO", "qty": 3, "price": 2.21, "fee": 1.95, "cash": -664.95, "realized": 0, "bid": 2.12, "ask": 2.21, "filled": 3, "remaining": 0, "state": "filled", "position": 3, "decision": {"why": "demo"}}
```

### fill (COMBO)

A combo fills all at once (the whole remaining quantity).

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `symbol`, `intent` | string | `COMBO` |
| `qty` | integer | combos filled |
| `net` | money | net per combo per share (debit > 0, credit < 0) |
| `fee` | money | all legs |
| `cash` | money | all legs, fees included |
| `realized` | money | all legs |
| `legs` | array | per leg: `symbol`, `intent`, `qty` (combos x ratio), `price`, `fee`, `bid`, `ask` (money), `position` (after the fill) |
| `filled`, `remaining` | integer | |
| `state` | string | `filled` |
| `decision` | object | the order's decision record |

```
{"time": "2026-12-07T10:30:00", "event": "fill", "ts": 1796657400000000000, "order_id": 3, "symbol": "COMBO", "intent": "COMBO", "qty": 2, "net": 1.77, "fee": 2.6, "cash": -356.6, "realized": 0, "legs": [{"symbol": "SYN270115C00105000", "intent": "BTO", "qty": 2, "price": 2.16, "fee": 1.3, "bid": 2.08, "ask": 2.16, "position": 2}, {"symbol": "SYN270115C00115000", "intent": "STO", "qty": 2, "price": 0.39, "fee": 1.3, "bid": 0.39, "ask": 0.41, "position": -2}], "filled": 2, "remaining": 0, "state": "filled", "decision": {}}
```

A stock fill (12/06/2026) has `"stock": true`, the ticker as `symbol`, the stock's `bid`, `ask` and `last`, and
`"multiplier": 1`; its order line has `"stock": true` too. Recovery books it on `S:<ticker>`.

```json
{"time": "2026-12-07T10:30:00", "event": "fill", "ts": 1796657400000000000, "order_id": 4, "symbol": "SYN", "stock": true, "intent": "BTO", "qty": 100, "price": 100.02, "fee": 0, "cash": -10002, "realized": 0, "bid": 99.98, "ask": 100.02, "last": 100, "multiplier": 1, "filled": 100, "remaining": 0, "state": "filled", "position": 100, "decision": {}}
```

### cancelled and expired

Both have the same fields.

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `filled` | integer | filled before it ended |
| `unfilled` | integer | what was left |
| `reason` | string | `cancel requested`, `replaced`, `day order expired at the close`, `contract expired` |

```
{"time": "2026-12-09T10:35:00", "event": "cancelled", "ts": 1796830500000000000, "order_id": 6, "filled": 0, "unfilled": 3, "reason": "cancel requested"}
{"time": "2026-12-10T16:00:01", "event": "expired", "ts": 1796936401000000000, "order_id": 5, "filled": 0, "unfilled": 1, "reason": "day order expired at the close"}
{"time": "2027-01-15T16:00:01", "event": "expired", "ts": 1800046801000000000, "order_id": 2, "filled": 0, "unfilled": 1, "reason": "contract expired"}
```

### cancel_refused

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | the id asked for |
| `reason` | string | `unknown order` or `order not working` |

```
{"time": "2026-12-09T10:35:00", "event": "cancel_refused", "ts": 1796830500000000000, "order_id": 6, "reason": "order not working"}
```

### replace

A replace writes `cancelled` (reason `replaced`) for the old order, then `replace`, then a new `order`. The new order's
decision record is the old one plus `"replaces": "<old id>"`.

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | the old order |
| `qty` | integer | the new order's quantity (the new total minus what had filled) |
| `limit` | money | the new order's limit |
| `stop` | money | the new order's stop (0 when none) |

```
{"time": "2026-12-09T10:35:00", "event": "cancelled", "ts": 1796830500000000000, "order_id": 5, "filled": 0, "unfilled": 2, "reason": "replaced"}
{"time": "2026-12-09T10:35:00", "event": "replace", "ts": 1796830500000000000, "order_id": 5, "qty": 3, "limit": 3.1, "stop": 0}
{"time": "2026-12-09T10:35:00", "event": "order", "ts": 1796830500000000000, "order_id": 6, "symbol": "SYN270115C00100000", "intent": "BTO", "side": "buy", "type": "limit", "limit": 3.1, "qty": 3, "tif": "GTC", "tag": "doc", "state": "new", "decision": {"replaces": "5"}}
```

### stop_triggered

A sell stop triggers when the bid is at or below the stop; a buy stop when the ask is at or above it. A fill can follow on
the same quote.

| Field | Type | Meaning |
|---|---|---|
| `order_id` | integer | |
| `stop` | money | |
| `bid`, `ask` | money | the quote that triggered it |

```
{"time": "2026-12-09T10:35:00", "event": "stop_triggered", "ts": 1796830500000000000, "order_id": 9, "stop": 1.5, "bid": 1.39, "ask": 1.45}
```

### exercise, assignment, early_assignment

Expiry runs one second after the contract's cutoff (`expiry:<date>:<pm|am>`). An option at least $0.01 in the money is
settled at the last underlying print at or before the cutoff. Working orders on the expiring contracts end first
(`expired`, reason `contract expired`). A physical option is closed at its intrinsic value and the shares are traded at
the settlement price. So `cash` is the strike x shares, and the new shares' basis is the settlement price.

| Field | Type | Meaning |
|---|---|---|
| `symbol` | string | compact OCC |
| `qty` | integer | contracts settled, signed like the position (short < 0) |
| `strike` | money | |
| `settlement_price` | money | the underlying price used |
| `intrinsic` | money | per share |
| `reason` | string | `early_assignment` only: why it was assigned |
| `shares` | integer | shares delivered (+ bought, - sold) |
| `underlying` | string | |
| `fee` | money | `exercise_fee` for a long position, `assignment_fee` for a short |
| `cash` | money | option close + share trade |
| `realized` | money | |
| `share_position` | integer | shares held after |
| `settlement_price_time` | string | `exercise` / `assignment`: Eastern time of the print used |
| `probability` | double | `early_assignment` only: the per-contract draw probability used |

Early assignment is decided at each close (not on the expiry day) for short American options in the money, with a
seeded RNG drawn once per contract. The probability is `p_dividend` for a call whose time value is below a dividend
going ex on the next weekday, else `p_deep_itm` when the time value is below `deep_time_value`. It is enabled with
`ooa run --early-assignment P_DEEP,P_DIVIDEND,SEED` and `--dividends T:DATE:AMT,...`.

```
{"time": "2026-12-11T16:00:01", "event": "exercise", "ts": 1797022801000000000, "symbol": "SYN261211C00090000", "qty": 1, "strike": 90, "settlement_price": 100, "intrinsic": 10, "shares": 100, "underlying": "SYN", "fee": 0, "cash": -9000, "realized": -10, "share_position": 100, "settlement_price_time": "2026-12-11T15:59:00"}
{"time": "2026-12-11T16:00:01", "event": "assignment", "ts": 1797022801000000000, "symbol": "SYN261211P00110000", "qty": -1, "strike": 110, "settlement_price": 100, "intrinsic": 10, "shares": 100, "underlying": "SYN", "fee": 0, "cash": -11000, "realized": -10, "share_position": 200, "settlement_price_time": "2026-12-11T15:59:00"}
{"time": "2026-12-07T16:00:01", "event": "early_assignment", "ts": 1796677201000000000, "symbol": "SYN270115C00090000", "qty": -2, "strike": 90, "settlement_price": 100, "intrinsic": 10, "reason": "dividend 1 goes ex 2026-12-08, time value 0.1", "shares": -200, "underlying": "SYN", "fee": 0, "cash": 18000, "realized": 10, "share_position": -200, "probability": 1}
{"time": "2026-12-07T16:00:01", "event": "early_assignment", "ts": 1796677201000000000, "symbol": "SYN270115P00120000", "qty": -2, "strike": 120, "settlement_price": 100, "intrinsic": 20, "reason": "deep in the money, time value 0", "shares": 200, "underlying": "SYN", "fee": 0, "cash": -24000, "realized": -2, "share_position": 0, "probability": 1}
```

(The early assignment lines are from `--early-assignment 1,1,7 --dividends SYN:2026-12-08:1.00`.)

### cash_settlement

For cash-settled index roots (`default_contract()`: SPX, SPXW, XSP, NDX, RUT, VIX, ...). The option closes at its
intrinsic value; no shares change hands.

| Field | Type | Meaning |
|---|---|---|
| `symbol`, `qty`, `strike`, `settlement_price`, `intrinsic` | | as above |
| `cash` | money | intrinsic x multiplier x qty |
| `realized` | money | |
| `settlement_price_time` | string | Eastern time of the print used |

```
{"time": "2026-12-11T16:00:01", "event": "cash_settlement", "ts": 1797022801000000000, "symbol": "SPXW261211C06000000", "qty": 1, "strike": 6000, "settlement_price": 6100, "intrinsic": 100, "cash": 10000, "realized": -100, "settlement_price_time": "2026-12-11T15:59:00"}
```

### expired_worthless

| Field | Type | Meaning |
|---|---|---|
| `symbol` | string | |
| `qty` | integer | signed like the position |
| `strike` | money | |
| `settlement_price` | money or null | null when no underlying print was seen |
| `settlement_price_time` | string | present when there was a settlement price |
| `intrinsic` | money | below $0.01, or 0 |
| `realized` | money | the basis written off |
| `note` | string | only with no settlement price: `no settlement price: expired worthless` |

```
{"time": "2026-12-11T16:00:01", "event": "expired_worthless", "ts": 1797022801000000000, "symbol": "SYN261211C00120000", "qty": 1, "strike": 120, "settlement_price": 100, "settlement_price_time": "2026-12-11T15:59:00", "intrinsic": 0, "realized": -5}
```

### end_of_day and snapshot

Both carry the account and every open position. `end_of_day` is written by the close timer after DAY orders expire,
early assignments run and the margin check runs. `snapshot` is written once when `Session::run` returns.

| Field | Type | Meaning |
|---|---|---|
| `account` | string | `cash` or `margin` |
| `cash`, `collateral`, `reserved`, `buying_power`, `market_value`, `equity`, `realized`, `unrealized`, `fees` | money | as in the API's `/api/account` ([api.md](api.md)) |
| `model_marks` | bool | an option is marked by the model or a last trade, not a mid |
| `initial_requirement`, `maintenance_requirement`, `excess` | money | margin account only |
| `margin_call` | bool | margin account only |
| `positions` | array | `instrument`, `qty`, `multiplier`, `basis`, `mark`, `mark_source`, `market_value`, `unrealized` (as in `/api/positions`) |

```
{"time": "2026-12-07T16:00:01", "event": "end_of_day", "ts": 1796677201000000000, "account": "margin", "cash": 98983.15, "collateral": 0, "reserved": 0, "buying_power": 96817.55, "market_value": 883.5, "equity": 99866.65, "realized": 0, "unrealized": -127.5, "fees": 5.85, "model_marks": false, "initial_requirement": 2083.6, "maintenance_requirement": 2083.6, "excess": 96817.55, "margin_call": false, "positions": [{"instrument": "O:SYN261218C00100000", "qty": 3, "multiplier": 100, "basis": 663, "mark": 1.905, "mark_source": "mid", "market_value": 571.5, "unrealized": -91.5}, ...]}
// trimmed: 1 of the 4 positions
{"time": "2026-12-07T15:00:00", "event": "snapshot", "ts": 1796673600000000000, "account": "cash", "cash": 100000, "collateral": 0, "reserved": 0, "buying_power": 100000, "market_value": 0, "equity": 100000, "realized": 0, "unrealized": 0, "fees": 0, "model_marks": false, "positions": []}
```

### margin_call and margin_call_met

Margin accounts only, from the close check. `margin_call` is written when excess goes below 0 and
`margin_call_met` when it is back to >= 0. A call that stays open is not written again each day.

| Event | Field | Type | Meaning |
|---|---|---|---|
| `margin_call` | `equity` | money | |
| | `maintenance` | money | the maintenance requirement |
| | `deficit` | money | -excess |
| `margin_call_met` | `excess` | money | |

```
{"time": "2026-12-08T16:00:01", "event": "margin_call", "ts": 1796763601000000000, "equity": 449.35, "maintenance": 4440, "deficit": 3990.65}
{"time": "2026-12-09T16:00:01", "event": "margin_call_met", "ts": 1796850001000000000, "excess": 489.35}
```

(From `ooa run --account margin --cash 3000` with one short put and a hand-written drop of the underlying to 70.)

### restart

Written by `Session::restore` when a session resumes from its journal (`ooa live --resume`). The new session writes its
own `start` line first. That `start`'s `cash` is the configured starting cash, not the recovered cash; recovery uses
only the first `start` of a journal.

| Field | Type | Meaning |
|---|---|---|
| `cash` | money | recovered ledger cash |
| `positions` | integer | open instruments recovered |
| `working_orders` | integer | working orders restored |
| `check` | object | the recovery check: `snapshot_found` (bool), `snapshot_time` (string), `matches` (bool), `mismatches` (array of strings), `events` (integer lines read) |

```
{"time": "2026-12-15T09:30:00", "event": "start", "ts": 1797345000000000000, "cash": 100000, "account": "margin", ...}
{"time": "2026-12-15T09:30:00", "event": "restart", "ts": 1797345000000000000, "cash": 98978.7, "positions": 1, "working_orders": 1, "check": {"snapshot_found": true, "snapshot_time": "2026-12-14T16:00:01", "matches": true, "mismatches": [], "events": 8}}
```

### data_error

| Field | Type | Meaning |
|---|---|---|
| `error` | string | the source's error (CSV: `<path>:<line>: <why>`) |

The feed stops there. Queued orders and timers still run.

```
{"time": "2026-12-11T16:30:00", "event": "data_error", "ts": 1797024600000000000, "error": "a_quotes.csv:11: rows out of time order"}
```

### invariant_violation

The books are checked after every event (`check_invariants`): the ledger's own check; journal cash (the sum of every
`cash` field) equals ledger cash; each order's filled count is in range; no negative reserve; no cash held by an ended
order; a filled order is fully filled; and cash + basis = capital + realized - fees. A failure is written each time it
is seen, so one bad state writes a line after every later event. `ooa run` exits 2 when any was seen.

| Field | Type | Meaning |
|---|---|---|
| `reason` | string | the failed check |

```
{"time": "2026-12-15T10:00:00", "event": "invariant_violation", "ts": 1797346800000000000, "reason": "order 2 filled out of range"}
```

(Produced on purpose by resuming a journal with a hand-edited `fill` line; a normal run writes none.)

## The decision record

Each order can carry a decision record: the inputs behind it, as string key/value pairs. It is written as the
`decision` object of the order's `order` and `fill` events, and recovery restores it on working orders. Sources:

| Source | How it is set |
|---|---|
| `ooa order ... --decision "k=v;k=v"` | the orders script's `decision` column |
| `POST /api/order` | the `decision` object; non-string values are kept as their JSON text |
| replace | the old order's record plus `replaces` |
| AI trader entry | the fields below |
| AI trader exit | the fields below |

AI trader entry orders (tag `ai:<trader>`):

| Key | Meaning |
|---|---|
| `trader` | the trader's name |
| `backend` | `stub`, `claude_code`, `command`, `api` |
| `model` | the configured model name (`""` for stubs) |
| `run` | the run number |
| `method` | the `[method]` prefix of the entry's reason |
| `reason` | the entry's reason |
| `spot` | the underlying's spot in the context |
| `read_tag`, `call_put_ratio`, `near_tag` | the options read of the underlying in the context |
| `context_file` | the run's context file |

AI trader exit orders:

| Key | Meaning |
|---|---|
| `trader` | |
| `exit` | `take profit`, `stop loss`, `one day to expiry`, or `plan exit: <reason>` |
| `method` | the entry's method |
| `entry_order` | the entry's order id |
| `entry_net` | the entry's net per share (debit > 0, credit < 0) |
| `left_to_expire` | long legs with no bid left to expire, space separated |

```
{"time": "2026-12-08T10:02:00", "event": "order", "ts": 1796742120000000000, "order_id": 1, "symbol": "COMBO", "intent": "COMBO", "legs": [{"symbol": "SYN261211P00100000", "intent": "BTO", "ratio": 1}, {"symbol": "SYN261211P00095000", "intent": "STO", "ratio": 1}], "type": "market", "limit": null, "qty": 1, "tif": "DAY", "tag": "ai:stub_directional", "state": "new", "decision": {"trader": "stub_directional", "backend": "stub", "model": "", "run": "12", "method": "bear put spread", "reason": "[bear put spread] SYN flow heavy_puts, near expiry thin", "spot": "99.93", "read_tag": "heavy_puts", "call_put_ratio": "0.25", "near_tag": "thin", "context_file": "<out>/stub_directional/context/run_12.json"}}
{"time": "2026-12-07T10:35:00", "event": "order", "ts": 1796657700000000000, "order_id": 2, "symbol": "COMBO", "intent": "COMBO", "legs": [{"symbol": "SYN261218C00100000", "intent": "STC", "ratio": 1}, {"symbol": "SYN261218C00105000", "intent": "BTC", "ratio": 1}], "type": "market", "limit": null, "qty": 2, "tif": "DAY", "tag": "ai:cmd_demo", "state": "new", "decision": {"trader": "cmd_demo", "exit": "plan exit: flow turned", "method": "bull call spread", "entry_order": "1", "entry_net": "1.68", "left_to_expire": ""}}
// <out> stands for the --out folder (a temp path in the run)
```

## AI trader files

`ooa traders run|live --config FILE.json --out DIR` (and `automate/ooa_ai_traders.sh demo|live`) give each enabled
trader its own session and folder `DIR/<name>/`. The demo writes to `$OOA_DATA/traders`, live to
`$OOA_DATA/traders_live`.

| File | Written | Kept across replays |
|---|---|---|
| `journal.jsonl` | the trader's session journal (this page) | no (truncated) |
| `decisions.jsonl` | one line per run and per exit | no (removed at the start of a replay) |
| `costs.jsonl` | one line per run, when the backend is not `stub` or the run cost more than 0 | no |
| `runs.log` | one entry per run or skipped run | no |
| `context/run_<n>.json` | the run's context (`options_context/1`) | no (`context/` removed) |
| `context/run_<n>_decision.json` | the model's decision (`options_plan/1`) | no |
| `lessons.jsonl` | lessons from plans, appended | yes |
| `playbook.md` | the latest plan's playbook (up to 4000 characters), overwritten | yes |
| `KILL` | the kill switch: its first line is the reason | yes |
| `context/prompt.md` | `command` backend only: the prompt, passed as `{prompt_file}` | no |

These files are written by nlohmann::json, not the journal writer. `decisions.jsonl`, `costs.jsonl` and
`lessons.jsonl` are compact (no spaces) with keys in alphabetical order. The context file is indented by one space,
also alphabetical. Money in them is a double in dollars, not exact decimal text.

### decisions.jsonl

A run line:

| Field | Type | Meaning |
|---|---|---|
| `time` | string | Eastern ISO |
| `trader` | string | |
| `run` | integer | the run number |
| `backend`, `model` | string | |
| `context_file` | string | |
| `cost_usd` | double | |
| `ok` | bool | the model answered with a JSON object |
| `why` | string | when `ok` is false: why |
| `plan_reason` | string | the plan's `reason` |
| `entries` | array | each plan entry as given, plus `order_id` and `status` (the order state) when submitted, or `status` `refused` and `why` (`risk: ...`, or the reject reason) |

An exit line (no `run` key):

| Field | Type | Meaning |
|---|---|---|
| `time`, `trader` | string | |
| `exit` | string | the exit reason (as in the decision record) |
| `entry_order`, `exit_order` | integer | |
| `state` | string | the exit order's state, `none` when no order |
| `reason` | string | the exit order's reject reason, `""` otherwise |

```
{"backend":"stub","context_file":"<out>/stub_directional/context/run_12.json","cost_usd":0.0,"entries":[{"legs":[{"intent":"BTO","ratio":1,"symbol":"SYN261211P00100000"},{"intent":"STO","ratio":1,"symbol":"SYN261211P00095000"}],"order_id":1,"qty":1,"reason":"[bear put spread] SYN flow heavy_puts, near expiry thin","status":"filled","stop_loss_pct":50,"take_profit_pct":50}],"model":"","ok":true,"plan_reason":"stub directional: entry on SYN","run":12,"time":"2026-12-08T10:02:00","trader":"stub_directional"}
{"backend":"stub","context_file":"<out>/stub_naked_guard/context/run_1.json","cost_usd":0.0,"entries":[{"legs":[{"intent":"STO","ratio":1,"symbol":"SYN261211P00095000"}],"qty":1,"reason":"[naked put] SYN","status":"refused","stop_loss_pct":200,"take_profit_pct":50,"why":"risk: naked short SYN261211P00095000 (no covering long leg; allow_naked_shorts is off)"}],"model":"","ok":true,"plan_reason":"stub naked: entry on SYN","run":1,"time":"2026-12-07T10:02:00","trader":"stub_naked_guard"}
{"entry_order":1,"exit":"one day to expiry","exit_order":2,"reason":"","state":"filled","time":"2026-12-10T09:30:00","trader":"stub_directional"}
```

### costs.jsonl

| Field | Type | Meaning |
|---|---|---|
| `time` | string | Eastern ISO |
| `run` | integer | |
| `backend`, `model` | string | |
| `cost_usd` | double | the run's AI cost when the backend reports it (`total_cost_usd` in the CLI's JSON output, or tokens x the configured prices for `api`), else 0 |

The day's total (lines whose `time` starts with today's date) is checked against `max_cost_usd_per_day` before each
run.

```
{"backend":"command","cost_usd":0.0125,"model":"scratch-agent","run":1,"time":"2026-12-07T10:02:00"}
```

(From a `command` backend test agent that printed `{"total_cost_usd": 0.0125}`; the stub traders write no costs.)

### runs.log

Plain text, not JSON:

```
2026-12-07T10:02:00 run 1 stub: ok
stub (directional)
2026-12-07T10:02:00 run 1 command: ok
rc 0
stdout: {"total_cost_usd": 0.0125}

stderr: 
2026-12-07T10:02:00 skipped: killed (paused for review)
```

A run is `<time> run <n> <backend>: ok` (or the failure), then the backend's log: rc, stdout (up to 4000 characters)
and stderr (up to 2000) for `claude_code` and `command`, with any key redacted. A skipped run is
`<time> skipped: killed (<reason>)` or `<time> skipped: AI cost today <amount> reached the cap`.

### lessons.jsonl and playbook.md

```
{"text":"thin near-expiry flow: skip","time":"2026-12-07T10:02:00"}
```

`playbook.md` holds the plan's `playbook` text as is (here `Defined risk only. Debit verticals with the flow.`). Both
are read back into the next context (`your_playbook`, and the last 20 lessons as `your_lessons`).

### context/run_N.json (options_context/1)

| Key | Meaning |
|---|---|
| `schema` | `options_context/1` |
| `trader`, `time` | |
| `virtual` | `true` |
| `decision_file` | where the model must write its decision |
| `account` | `type`, `cash`, `equity`, `buying_power`, `initial_requirement`, `realized`, `unrealized`, `fees`, `day_start_equity` |
| `limits` | `max_contracts_per_order`, `max_open_contracts`, `max_daily_loss`, `max_margin_pct`, `min_open_interest`, `min_volume`, `allow_naked_shorts`, `max_shares_per_order`, `max_stock_pct`, `allow_short_stock` |
| `positions[]` | `instrument`, `underlying`, `qty`, `basis`, `mark`, `mark_source`, `unrealized` |
| `underlyings[]` | `symbol`, `spot`, `read` (the options read: `call_volume`, `put_volume`, `call_put_ratio`, `put_share`, `ntm_calls`, `ntm_puts`, `tag`, `near_call_volume`, `near_put_volume`, `near_ratio`, `near_tag`, `top_call`, `top_put`), `chain[]` |
| `underlyings[].chain[]` | the near-the-money strikes (`chain_strikes` either side of the money) of the first `chain_expiries` expiries within `max_days`: `symbol`, `expiry`, `days`, `right`, `strike`, `bid`, `ask`, `open_interest`, `volume`, and `iv` and `delta` when the quote is two-sided and IV solves |
| `recent_decisions[]` | the last 5 runs: `time`, `reason`, `entries[]` (`reason`, `status`, `why`) |
| `your_playbook` | string |
| `your_lessons` | array of strings (last 20) |
| `report_card` | `realized`, `unrealized`, `fees`, `ai_cost_today`, `runs` |

```
{
 "account": {"buying_power": 99555.4, "cash": 99661.4, "day_start_equity": 100000.0, "equity": 99981.4, "fees": 2.6, "initial_requirement": 0.0, "realized": 0.0, "type": "margin", "unrealized": -16.0},
 "positions": [{"basis": 442.0, "instrument": "O:SYN261218C00100000", "mark": 2.13, "mark_source": "mid", "qty": 2, "underlying": "SYN", "unrealized": -16.0}, ...],
 "recent_decisions": [{"entries": [{"reason": "[bull call spread] SYN calls lead", "status": "filled", "why": ""}], "reason": "one bull call spread", "time": "2026-12-07T10:02:00"}],
 "report_card": {"ai_cost_today": 0.0125, "fees": 2.6, "realized": 0.0, "runs": 2, "unrealized": -16.0},
 "schema": "options_context/1",
 "underlyings": [{"read": {"call_put_ratio": 1.0, "call_volume": 140, "near_call_volume": 70, "near_put_volume": 70, "near_ratio": 1.0, "near_tag": "thin", "ntm_calls": 80, "ntm_puts": 80, "put_share": 0.5, "put_volume": 140, "tag": "thin", "top_call": "SYN261211C00085000", "top_put": "SYN261211P00085000"}, "spot": 99.93, "symbol": "SYN", "chain": [{"ask": 1.34, "bid": 1.29, "days": 4, "delta": 0.5038244722717318, "expiry": "2026-12-11", "iv": 0.3084297802643808, "open_interest": 1000, "right": "C", "strike": 100.0, "symbol": "SYN261211C00100000", "volume": 10}, ...]}],
 "your_lessons": ["thin near-expiry flow: skip"],
 "your_playbook": "Defined risk only. Debit verticals with the flow."
}
// trimmed and joined from two runs' files (one key per line in the real file, indented one space per level);
// decision_file, limits, time, trader and virtual left out
```

### context/run_N_decision.json (options_plan/1)

| Key | Meaning |
|---|---|
| `schema` | `options_plan/1` |
| `entries[]` | `legs[]` (`symbol`, `intent`, `ratio`), `qty` (default 1), `limit` (net; debit > 0, credit < 0; null = market), `take_profit_pct` and `stop_loss_pct` (percent of the entry's net premium, default 50), `reason` (`[method] ...`) |
| `exits[]` | `instrument` (`O:` prefix optional; `symbol` also read) and `reason`; closes the open entries that hold that contract |
| `playbook` | string, optional: replaces `playbook.md` |
| `lessons[]` | strings or `{"text"}`, appended to `lessons.jsonl` |
| `reason` | the plan's reason |

Each entry passes the trader's risk gate before it is submitted. One leg with ratio 1 becomes a single-leg order,
otherwise a `COMBO`.

```
{"entries":[],"exits":[],"lessons":[],"reason":"stub directional: SYN: flow thin, no directional setup","schema":"options_plan/1"}
{"schema": "options_plan/1", "entries": [], "exits": [{"instrument": "O:SYN261218C00100000", "reason": "flow turned"}], "lessons": [], "reason": "close the spread"}
```

(The first is a stub's file; the second was written by the `command` test agent as is.)

## Who reads the journal

### Restart recovery (recovery.cpp)

`ooa recover --journal FILE` and `ooa live --resume` rebuild the books from a journal. Lines that do not parse are
skipped, so a torn last line after a crash is ignored. Events replayed:

| Event | What recovery does |
|---|---|
| `start` | the first one only: deposits its `cash` |
| `order` | rebuilds the order (legs, type, limit, stop, qty, tif, tag, decision); next order id = highest + 1 |
| `accepted` | marks it accepted |
| `stop_triggered` | marks the stop triggered |
| `rejected`, `cancelled`, `expired` | ends the order |
| `fill` | trades the ledger (each leg for a `COMBO`) at `price` and `fee`; updates `filled`, filled value, fees and state |
| `exercise`, `assignment`, `early_assignment`, `cash_settlement`, `expired_worthless` | the same ledger trades as the session: the option at `intrinsic` (0 when worthless), and for physical settlement `shares` at `settlement_price` with `fee` |
| `snapshot`, `end_of_day` | the last one is kept for the check |

Every other event (`replace`, `cancel_refused`, `margin_call`, `margin_call_met`, `restart`, `data_error`,
`invariant_violation`, a later `start`) is not replayed. The `cancelled` and new `order` lines around a `replace`
already carry its effect.

The check compares the rebuilt cash and each position's quantity and basis with the last snapshot, and runs the
ledger's check. `ooa recover` prints the check and a summary, and exits 3 when it fails:

```
{"snapshot_found": true, "snapshot_time": "2026-12-14T16:00:01", "matches": true, "mismatches": [], "events": 8}
cash 98978.7, positions 1, working orders 1, realized 0
```

`ooa live --resume` refuses to start (exit 3) when the check fails. Otherwise it appends to the journal and writes
`start` and `restart`. Working orders come back with their reserves, and expiry and close timers are scheduled for
the recovered positions.

### Report (report.cpp)

`ooa report --journal FILE` counts events and fills. It takes the starting cash from `start` and a daily row (equity,
realized, unrealized, fees, fills that day, `margin_call`) from each `end_of_day`. Max drawdown is computed on
`end_of_day` equity, and final equity comes from the last `end_of_day` or `snapshot`. Each order's outcome comes
from its last `accepted` / `fill` / `rejected` / `cancelled` / `expired` (`working`, `filled`,
`partially_filled`, `partially_filled_then_<event>`, or the event).

```
date               equity     realized   unrealized       fees  fills margin
2026-12-07       100005.4            8            0        2.6      2 
start 100000  final equity 100005.4  change 5.4  max drawdown 0  fills 2
orders: filled 2
```

### Scoreboard (scoreboard.cpp)

`ooa traders scoreboard --dir DIR` scores every subfolder of `DIR` that has a `journal.jsonl`:

| From | What is read |
|---|---|
| `start` | starting cash (the first equity point) |
| `fill` | opening-only fills count as entries. A fill with a `BTC` or `STC` leg is a close, and a win or loss by the sign of `realized`. Spread cost = abs(price - mid) x qty x 100 for each fill or leg with a two-sided quote |
| `exercise`, `assignment`, `cash_settlement`, `expired_worthless`, `early_assignment` | a close, a win or loss by `realized` |
| `end_of_day`, `snapshot` | equity, realized, unrealized, fees; max drawdown on equity |
| `costs.jsonl` | the sum of `cost_usd` |
| `decisions.jsonl` | lines with a `run` key count as runs; entries with status `refused` count as refused (exit lines are not counted) |
| `KILL` | status `killed: <first line>`, else `active` |

P&L is final equity - starting cash. `net` is P&L - AI cost. `fill cost` is spread cost + fees.

```
trader                   equity        pnl     win%    w/l   drawdown  fill cost   ai cost        net  runs refused  status
stub_directional        99791.1     -208.9    33.3%   1/2       221.1       14.9      0.00    -208.90    55       0  active
stub_naked_guard         100000          0     0.0%   0/0           0          0      0.00       0.00    10      10  active
stub_premium           100002.1        2.1    33.3%   1/2        1.48        7.9      0.00       2.10    25       0  active
```

## Not verified

- `restart`: the example was produced by a small scratch program that does what `ooa live --resume` does
  (`recover_journal`, append, `Session::restore`) on a replay. `ooa live` itself was not run (it needs Alpaca keys).
- `invariant_violation`: produced only from a hand-edited journal; no normal run produced one.
- `costs.jsonl`, `lessons.jsonl`, `playbook.md` and the exit-by-plan lines came from a scratch `command` backend
  agent, not from a real AI model (`claude_code` or `api` were not run).
- Not produced and described from the source only: `expired_worthless` with no settlement price (`settlement_price`
  null and `note`), a `decisions.jsonl` run line with `ok` false, the `runs.log` cost-cap skip line, a partial fill
  (`partially_filled`), and AM-settled expiries.
