# Connecting the AI trader backends

Rules: [AGENTS.md](../../AGENTS.md) section 1 (rules 2 and 7). References: [../cores.md](../cores.md), ooa_public
`docs/ai_traders.md`, the code in `cpp/src/agents/` (`ai_model.h` for the backends, `ai_trader.cpp` for the risk
gate).

An AI trader is a core (or a trader in a traders file) whose `model` block names a backend. The model proposes a
plan; OOA's risk gate checks every entry, fills it virtually, and records the decision. The kill switch, the daily
cost cap, the fills and the website export are outside the model's reach.

## 1. Backends

| `backend` | Needs | Notes |
|---|---|---|
| `stub` | nothing | rule-based plans for tests and demos (`style`: `directional`, `premium`, `naked`) |
| `rules` | nothing | a fixed-rules core with no AI cost (the public source has a stub that trades nothing; write your own rules in `cpp/src/agents/rules_model.cpp`) |
| `claude_code` | the `claude` command line, logged in (`auth: "cli"`), or `auth: "api_key"` with a key | runs the command line agent with the prompt, context and decision files |
| `api` | `ANTHROPIC_API_KEY` (or `key_env`) in the environment | one Messages API request per run; `ANTHROPIC_BASE_URL` for another endpoint |
| `command` | whatever the program needs; its key from the `key_env` environment variable | any model: a program that reads `{prompt_file}` and `{context_file}` and writes `{decision_file}` |

The `model` block's other keys: `model` (the model id the backend passes on), `timeout_sec`, `max_tokens`,
`price_in` / `price_out` (USD per million tokens, for the cost record), `key_env`, `command`. A `key_file` is
refused (the core does not run).

## 2. Keys

A backend's key comes **only from its environment variable, else OOA's encrypted key store**. OOA reads no key
file: a model config with `key_file` is refused, and so is a `key_env` that names a live trading or broker key. The
key goes only into the model's request or the child's environment; OOA redacts it from its logs.

The person stores the key in the key store: `cpp/bin/ooa keys set anthropic --fields password` for
`ANTHROPIC_API_KEY`; a core's other `key_env` `NAME` is the record `NAME` in lower case without `_API_KEY`
(`GEMINI_API_KEY` is `gemini`) ([keys.md](keys.md)). A node with its own secrets loader can instead name the
`$DRSECRETS` groups that set the cores' `key_env` variables in `OOA_DRSECRETS_AI_GROUPS` ("gemini ...") for the
cores host and `automate/ooa_ai_traders.sh live`. Check it without showing it: `cpp/bin/ooa keys source
ANTHROPIC_API_KEY`. An agent never writes a key to a file, and never adds a way to read one.

## 3. Turn one on

1. `automate/ooa_cores.sh presets` lists the example traders; `ai_options` is the AI policy example (backend
   `claude_code`, disabled).
2. `automate/ooa_cores.sh add NAME --preset ai_options --disabled`, then review `$OOA_DATA/cores/NAME/core.json`
   with the person: `underlyings`, `windows` (ET), `every_min`, `max_cost_usd_per_day`, `starting_cash`, `limits`.
3. A first run on the demo quotes: `automate/ooa_cores.sh demo` (a stub model costs nothing; a real model costs
   per run, so keep the cap low).
4. `automate/ooa_cores.sh enable NAME` when the person says so; the running host picks it up within 5 s.

## 4. Watching and stopping

| What | Where |
|---|---|
| why it did or did not trade | `$OOA_DATA/cores/NAME/decisions.jsonl`, `runs.log` |
| what it cost | `costs.jsonl`, `automate/ooa_cores.sh scoreboard` |
| its plan and lessons | `playbook.md`, `lessons.jsonl`, `policy.json` (AI policy cores) |
| stop it now | `cpp/bin/ooa traders kill NAME --dir "$OOA_DATA/cores" --reason WHY` (a `KILL` file; open positions are still managed); `... resume NAME` |

## 5. The risk gate

Every entry passes `risk_check` before it is placed: quantity, contracts per order, open contracts, the daily loss,
no naked shorts unless `allow_naked_shorts` (long legs of the same type expiring no earlier, or 100 shares per short
call, each share counted once), the liquidity floor, the engine's own checks and the margin use after the trade. An
AI policy core may change its limits within fixed ranges; `allow_naked_shorts` is the person's switch only.
