# src/agents

The options traders, AI and fixed rules (library `ooa_agents`).

| File | What it is for |
|---|---|
| ai_model.h / ai_model.cpp | the model backends: stub rules, claude_code (`claude -p`), command (any agent CLI), api (Anthropic Messages), rules; keys from the environment, else the encrypted key store (no key files, live keys refused) |
| rules_model.h / rules_model.cpp | the fixed-rules cores (backend `rules`), no AI |
| osa_signals.h / osa_signals.cpp | what is read from OSA's files for the context: intraday, short interest, technicals; the cores' names written for OSA's feed |
| ai_trader.h / ai_trader.cpp | the trader strategy: cadence, KILL file, cost cap, context, plan, the risk gate (`risk_check`), orders with decision records, exits, playbook and lessons |
| cores.h / cores.cpp | the model cores registry and the host (docs/cores.md) |
| core_manifest.h / core_manifest.cpp | the checks of a core.json before it is used, what an edit changes and which risk limits it loosens |
| host_settings.h / host_settings.cpp | the cores host's own settings file, checked whole and changed while the host runs |
| site_export.h / site_export.cpp | the public website export and the private admin export (docs/website.md) |
| scoreboard.h / scoreboard.cpp | the traders compared from their folders |
| trader_runner.h / trader_runner.cpp | replay runs (one trader after another) and the live fan-out of one source to every trader |

## Docs

- ooa_public `docs/ai_traders.md`
- ooa_public `docs/reference/journal.md`
