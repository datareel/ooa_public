# AI options traders

OOA's AI traders are osa_prod's AI trader cores (`cpp/osa_trader/agent*.h`, `prompts/trade_plan_blank.md`,
`osa_core_scoreboard`) ported to options. Each trader is a strategy on the session hook with its own virtual
account, journal and folder; it places orders only through that session, so they pass the same order checks, fill
simulator and journal as any other order. Nothing reaches a broker.

Sources: `cpp/src/agents/` (`ai_model` backends, `ai_trader` strategy and risk gate, `scoreboard`,
`trader_runner`), `cpp/prompts/options_plan.md`, `automate/ooa_ai_traders.sh`, `automate/ooa_traders.example.json`.
Tests: `cpp/tests/test_agents.cpp`.

To run several traders at once and add, remove or edit them without restarting anything, run them as model
cores: [cores.md](cores.md).

## Running them

    automate/ooa_ai_traders.sh demo              # the example traders over the demo quotes -> $OOA_DATA/traders
    automate/ooa_ai_traders.sh live              # the enabled traders of ~/.config/ooa/traders.json, live on Alpaca
    automate/ooa_ai_traders.sh scoreboard [DIR]
    automate/ooa_ai_traders.sh kill NAME [REASON]
    automate/ooa_ai_traders.sh resume NAME

or `ooa traders run|live|scoreboard|kill|resume` ([cli.md](cli.md#traders)). The AI Traders window shows the same
folders ([guides/windows.md](guides/windows.md#ai-traders)). `live` copies the example to
`~/.config/ooa/traders.json` on its first run; edit that copy to enable traders. In live mode one Alpaca poller feeds
every trader (each session on its own thread); the Alpaca keys are loaded as for `ooa_engine.sh live`.

`demo` (a replay) starts each trader's journal, decisions, costs and run log afresh; the playbook and lessons carry
over, as what the trader learned.

## One run

A trader runs every `every_min` minutes inside its `windows` (Eastern time), on its underlyings' prints:

1. **Skip** when its folder has a `KILL` file (the first line is the reason), or when today's AI cost reached
   `max_cost_usd_per_day`. The skip is written to `runs.log`.
2. **Context**: `context/run_<n>.json` (`options_context/1`): the account, the trader's limits, its positions, and
   for each underlying the price, the options flow read (call / put volume, ratio, put share, near-the-money
   volume, busiest strikes, tag, the near-expiry read) and the near-the-money chain of the first expiries (bid, ask,
   IV, delta, open interest, volume, days to expiry); the last five decisions, a report card, the playbook and the
   last 20 lessons.
3. **Model**: the backend answers an `options_plan/1` decision ([the prompt](../ooa_prod/cpp/prompts/options_plan.md)):

       {"schema": "options_plan/1",
        "entries": [{"legs": [{"symbol": "OCC", "intent": "BTO|STO|BTC|STC", "ratio": 1}], "qty": 1,
                     "limit": null, "take_profit_pct": 50, "stop_loss_pct": 50, "reason": "[method] ..."}],
        "exits": [{"instrument": "OCC", "reason": "..."}],
        "playbook": "...", "lessons": [{"text": "..."}], "reason": "..."}

   `limit` is the net per share (a debit positive, a credit negative; null for market). The reason starts with the
   method in brackets, so results can be compared by method, as OSA's traders do.
4. **Risk gate**: each entry is checked ([below](#the-risk-gate)); refused entries are recorded with the reason.
5. **Orders**: accepted entries are submitted with a decision record; exits close the listed positions.
6. **Records**: `decisions.jsonl` gets the whole run; `costs.jsonl` the cost; the playbook (up to 4,000 characters)
   and lessons are saved.

Open entries are closed by the trader at take profit or stop loss (percent of the entry's net premium), one day
before their first expiry, or when a plan lists them under exits. A long leg with no bid is left to expire. An exit
that ended unfilled (a DAY order at the close) is tried again.

## Backends

| backend | What runs | Key |
|---|---|---|
| `stub` | rules in C++ (`stub_plan`): `directional` (a bull call or bear put spread when the flow is heavy one way), `premium` (an iron condor when it is balanced), `naked` (an uncovered short put: the risk gate's test) | none; no cost |
| `claude_code` | headless `claude -p` with the prompt, in the run's `context/` folder, its tools limited to reading that folder and writing the one decision file (`--allowedTools Read(...) Edit(...) Write(...)`, `--disallowedTools Bash WebFetch WebSearch NotebookEdit`, `--strict-mcp-config`), through fork / exec (no shell) with a time limit; `--output-format json` gives the cost | `auth: "cli"`: the logged-in Claude Code; `auth: "api_key"`: `ANTHROPIC_API_KEY`, else an owner-only key file |
| `command` | any agent's CLI: `command` is its argv with `{prompt_file}`, `{context_file}`, `{decision_file}`, `{folder}`, `{model}` filled in; it writes the decision file; a JSON stdout with `total_cost_usd` gives the cost | `key_env` (and `key_file`): passed to it in its environment only |
| `api` | one Anthropic Messages API request over DataReel's HTTPS client: the prompt as the system prompt, the context as the message; cost from `usage` x `price_in` / `price_out` (dollars per million tokens) | `ANTHROPIC_API_KEY` (or `key_env`), else `key_file`, `~/.config/ooa/anthropic_api_key`, OSA's `~/.config/osa/anthropic_api_key` |

Keys are read only from the environment, loaded there from an encrypted secrets store (the run scripts source
`$DRSECRETS`; `OOA_DRSECRETS_AI_GROUPS` names the groups for the AI cores' `key_env`). No key file is ever read: a
model config with `key_file` is refused (keys come from the environment or the encrypted key store, [keys.md](keys.md)), and so is a `key_env` that names a live trading or broker key. They are never logged, printed, written to a file or passed in argv;
`runs.log` and error messages are redacted. The model name lives in the config only. `ANTHROPIC_BASE_URL` points
the api backend elsewhere (for a test server).

## The traders config

`automate/ooa_traders.example.json` (and `~/.config/ooa/traders.json`): `{"traders": [ ... ]}`. Each trader:

| Key | Default | Meaning |
|---|---|---|
| `name` | `ai_trader` | its folder name; unique |
| `enabled` | true | false: not run |
| `model` | `{"backend": "stub"}` | `backend`, `model`, `style` (stub), `auth` (claude_code: `cli` or `api_key`), `command` (argv list), `key_env` (`key_file` is refused), `claude` (the executable, default `claude`), `timeout_sec` (300), `max_tokens` (8000, api), `price_in` / `price_out` (api cost) |
| `underlyings` | none | the tickers it trades and reads |
| `windows` | `["09:45-15:30"]` | Eastern time windows it runs in (`"HH:MM-HH:MM"`, several allowed) |
| `every_min` | 30 | minutes between runs |
| `max_cost_usd_per_day` | 2.0 | the day's AI cost cap (0: none) |
| `starting_cash` | `"100000"` | its virtual account |
| `account_type` | `margin` | `cash` or `margin` |
| `chain_strikes` | 6 | strikes each side of the price in the context |
| `chain_expiries` | 3 | expiries in the context |
| `max_days` | 45 | the farthest expiry in the context (days) |
| `limits` | see below | the risk gate |
| `technicals` | true | OSA's own price indicators for each underlying in the context, when OSA has them |
| `far_chain` | none | options beyond the common poll, for this core only: `right` (`put`, `call` or `both`; put), `min_days` (30), `max_days` (180), `min_otm_pct` (5), `max_otm_pct` (45). Asked after every common poll |
| `last_entry`, `flat_by`, `tp_sl_basis`, `exit_style`, ... | off | [core_settings.md](core_settings.md) |

`limits`:

| Key | Default | Meaning |
|---|---|---|
| `max_contracts_per_order` | 10 | contracts in one order (quantity x the legs' ratios) |
| `max_open_contracts` | 40 | option contracts held after the order (opening legs) |
| `max_daily_loss` | `"2000"` | no new entries once equity fell this far below the day's start |
| `max_margin_pct` | 50 | the initial requirement after the trade, in percent of equity |
| `min_open_interest`, `min_volume` | 100, 10 | the liquidity floor on every opening leg |
| `allow_unknown_liquidity` | false | pass the floor when open interest or volume is unknown (Alpaca snapshots carry no open interest unless `--oi` is given) |
| `allow_naked_shorts` | false | allow short legs with no covering long leg (shares held cover short calls, 100 a contract) |
| `max_shares_per_order` | 1000 | shares in one stock order (12/06/2026) |
| `max_stock_pct` | 50 | a stock position's value after an opening stock order, in percent of equity |
| `allow_short_stock` | false | allow selling shares short (SHORT); a cash account never can |
| `max_period_premium` | none | the premium paid for options in one period, kept across restarts (12/23/2026). With this or the next limit only single options are bought and sold |
| `premium_period_months` | 1 | that period: 1 a calendar month, 3 a quarter, 12 a year |
| `max_open_premium` | none | the premium paid for the options held |
| `long_options_only` | false | no short legs, no spreads, no shares |

Stock entries (12/06/2026): a plan entry `{"stock": "NVDA", "intent": "BUY|SELL|SHORT|COVER", "qty": 100,
"limit": 181.5, "take_profit_pct": 20, "stop_loss_pct": 10, "reason": "[method] why"}` trades the shares (market
without `limit`; take profit and stop default to 20 and 10). Stock orders fill at the ask / bid, or the last price
plus / minus max(1 cent, 0.05%) when the feed has no stock quote; the risk gate checks the size, the daily loss,
short stock, `max_stock_pct`, the engine and `max_margin_pct`. Each underlying in the context has `stock` (bid, ask,
last, position) and `history` (OSA's daily bars: 5 / 10 / 20 / 60 day moves, streak, 20-day range, RSI, SMAs, trend).

OSA's stock signals (12/06/2026, `ooa.agents.osa_signals`, twin of ooa_prod's `osa_signals.cpp`; OSA's files only):
`intraday` (today's session from OSA's market feed 5 minute bars), `short_interest` (OSA's `inputs.json`: short percent
of float, days to cover), `flow_side` (option volume by the last trade against the quote: bought at the ask, sold at
the bid) and, for names without `all_stocks` bars (SPY, QQQ), `history` from the feed's daily bars. The live host
writes the cores' underlyings to `$OSA_DATA/market/inputs/extra_symbols.txt` for OSA's feed.

## The risk gate

`risk_check()` (cpp/src/agents/ai_trader.cpp), in this order; the first failure refuses the entry:

1. quantity positive; contracts per order within `max_contracts_per_order`
2. open contracts after the order within `max_open_contracts`
3. the day's loss within `max_daily_loss` (opening orders)
4. no naked shorts: for each option type, the long legs expiring no earlier must cover the short legs of each expiry
   (a calendar whose long leg expires first is still naked)
5. the liquidity floor on every opening leg (quoted, open interest and volume)
6. the engine's own checks through a preview (the same as the order itself would meet), and the margin use after
   the trade within `max_margin_pct`

## Decision records

- `decisions.jsonl`: one line per run (`time`, `trader`, `run`, `backend`, `model`, `context_file`, `cost_usd`, `ok`
  or `why`, `plan_reason`, and `entries`, each with its legs, quantity, reason and `status`: filled, accepted,
  refused (with `why`) or rejected (with the engine's reason)); one line per exit (`exit`, `entry_order`,
  `exit_order`, `state`).
- On each order in the trader's journal, `decision`: `trader`, `backend`, `model`, `run`, `method`, `reason`, `spot`,
  `read_tag`, `call_put_ratio`, `near_tag`, `context_file`; on exits: `exit`, `method`, `entry_order`, `entry_net`,
  `left_to_expire`.
- `costs.jsonl`, `runs.log` (each run's outcome and the agent's redacted output), `lessons.jsonl`, `playbook.md`,
  `context/run_<n>.json` and `context/run_<n>_decision.json`.

Line formats: [reference/journal.md](reference/journal.md).

## The scoreboard

`ooa traders scoreboard --dir DIR`, the window, and the end of every `run`:

| Column | Meaning |
|---|---|
| equity, pnl | the last snapshot's equity, and minus the starting cash |
| win%, w/l | closing fills (and settlements) with a realized gain / those with a gain or loss |
| drawdown | the largest fall of equity (each close and the final snapshot) from its running peak |
| fill cost | what the fills paid away from the mid (spread) plus fees |
| ai cost, net | the model's dollars from costs.jsonl; net = pnl - ai cost |
| runs, refused | runs recorded, entries the risk gate refused |
| status | active, or killed: the KILL file's reason |

## The kill switch and the cost cap

- `automate/ooa_ai_traders.sh kill NAME "reason"` (or the window's Kill...) writes `<dir>/NAME/KILL`: no more runs
  and no new entries; open positions keep being managed (take profit, stop loss, expiry). `resume` removes it.
- `max_cost_usd_per_day` stops runs for the day once `costs.jsonl` reaches it.

## Enabling the AI options trader

The example's `ai_options` trader (backend `claude_code`) is disabled. To run it live:

1. Copy the example to `~/.config/ooa/traders.json` (the `live` command does this once) and set `"enabled": true` on
   `ai_options`. Check `underlyings`, `windows`, `every_min` and `max_cost_usd_per_day`.
2. Make sure `claude` is logged in on this host (`auth: "cli"`), or use `auth: "api_key"` with `ANTHROPIC_API_KEY`
   loaded from the encrypted secrets store.
3. `automate/ooa_ai_traders.sh live`, and watch `runs.log`, `costs.jsonl` and the scoreboard.

Each run costs model usage: with `every_min` 20 over a one-hour window that is three runs a day per trader.
`max_cost_usd_per_day` is the hard stop; keep it low until the scoreboard shows the trader is profitable after its
AI cost, the bar OSA's AI traders are held to.

## Adding a trader

Add an entry to the traders file with its own `name`. A new style of rules is a new branch in `stub_plan()`; a new
agent CLI is a `command` backend entry; a new strategy in C++ is a `Strategy` ([developer.md](developer.md#adding-a-strategy-or-an-ai-trader)).
