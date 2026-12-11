# src/agents

The AI options traders (library `ooa_agents`).

| File | What it is for |
|---|---|
| ai_model.h / ai_model.cpp | the model backends: stub rules, claude_code (`claude -p`), command (any agent CLI), api (Anthropic Messages); keys from the environment only (no key files, live keys refused) |
| ai_trader.h / ai_trader.cpp | the trader strategy: cadence, KILL file, cost cap, context, plan, the risk gate (`risk_check`), orders with decision records, exits, playbook and lessons |
| scoreboard.h / scoreboard.cpp | the traders compared from their folders |
| trader_runner.h / trader_runner.cpp | replay runs (one trader after another) and the live fan-out of one source to every trader |

## Docs

- ooa_public `docs/ai_traders.md`
- ooa_public `docs/reference/journal.md`
