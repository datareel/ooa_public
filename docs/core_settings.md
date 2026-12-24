# Core settings: the 12/14/2026 loss fixes

These settings came out of a review of virtual trades on 12/14/2026.
Each one is a `core.json` setting and is off by default. Its **legacy** value is the behavior from before 12/14, so
these are the ways to change one:

- **Revert:** set the legacy value, or delete the key.
- **Adjust:** change the number.
- **Apply:** a running host rescans `core.json` within seconds and applies the edit hot. Open entries keep their
  legs and size. From the next quote they are judged by the new take profit / stop basis, `flat_by` and stop cap.

`combo_width_cap` changes the core's fill simulator and is also applied hot.

## Trader settings (top level of `core.json`, any core)

| Setting | Legacy (default) | What it does |
|---|---|---|
| `last_entry` | `""` (none) | No new entries from this ET time. Exits, take profit, stop and the plan's exits still run. A refused entry is recorded with `no new entries from 14:30 (last_entry)`. |
| `flat_by` | `""` (none) | Every open entry is closed from this ET time, so nothing is held overnight. On an early close the time is no later than 15 minutes before the close. Before 09:30 nothing is closed. The exit reason is `flat by 15:45`. |
| `tp_sl_basis` | `"paid"` | `paid`: take profit and stop are percent of the net paid (the ask for a long). `mid`: percent of the legs' mid net when the entry was submitted, so paying the half spread is not counted as a loss toward the stop. The mid is recorded in decisions.jsonl (`entry_mid`) for every entry, so a restart keeps it and a switch to `mid` applies to entries already open. With no mid on record the entry falls back to `paid`. |
| `exit_style` | `"market"` | `mid_walk`: an exit goes out as a limit at the mid. Every `exit_walk_sec` it is replaced by a limit nearer the far side (the bid for a sale, the ask for a buy back). After `exit_walk_steps` limits it goes out as a market order. Each step is in decisions.jsonl (`limit`, `walk_step`). With no two-sided quote the exit goes at market. |
| `exit_walk_steps` | `3` | The number of limit steps before the market order. Step k's limit is mid + (far − mid) × k / steps. |
| `exit_walk_sec` | `20` | Seconds between steps. The longest delay before the market order is steps × sec (60 s). |
| `combo_width_cap` | `false` | A multi-leg fill on one underlying and one expiry, with a bounded payoff (a vertical, an iron condor, a butterfly), is held inside that payoff range. Buying back a $5 wide spread never costs more than $5; selling a debit spread never costs money. Each leg still fills at its far side and the difference goes to one leg's price. |
| `credit_stop_max_ratio` | `0` (off) | For a credit entry (net received), the stop % is at most this times its take profit %. With 1.0 a credit trade's planned loss is no bigger than its planned win. It is applied as the entry is judged, so changing it applies to open entries. |
| `prompt_notes` | `[]` | Lines added to the AI prompt under "This core's guidance". Only AI backends read them; the rules core ignores them. |
| `chain_expiries` | `3` | Expiries per underlying in the context. |

## The fill simulator's limit rule (used by `mid_walk`)

The simulator was not changed for limits; this is the rule it already uses:

- A sell limit fills only when the bid is at or above the limit, at the better of the bid and the limit.
- A buy limit fills only when the ask is at or below the limit.
- A combo limit fills when the far-side net (asks bought, bids sold) is at or better than the limit.

This is conservative: no limit ever fills inside the spread just because it is resting there. A mid-walk exit
therefore gets a better price only when the market comes to it within the walk. Otherwise it ends at the far side,
up to steps × sec later than a market order would have.

## Rollout and revert

- Try a setting on a copy of the core under a new name (`automate/ooa_cores.sh add`) first.
- To revert a setting, set it back to its legacy value.
- Nothing else needs a restart.

The tests are `loss_fix_*` in ooa_prod `cpp/tests/test_agents.cpp` and `python/tests/test_production_updates.py`.
Each one also checks the legacy value against the behavior
from before.
