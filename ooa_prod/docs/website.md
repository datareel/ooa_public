# The website: https://ocacore.com/options/

The production core, and the one public AI trader beside it, post their trades and results to the OOA pages of ocacore.com, the way OSA and OCA publish their
traders (oca_prod `automate/oca_upload.sh`): a file is written here and rsynced to the web server's data folder,
and the site's PHP pages read it (websites repository, `datareel/ocacore/options/`).

Sources: `cpp/src/agents/site_export.{h,cpp}`, `ooa cores site` in `cpp/src/api/ooa_cli.cpp`,
`automate/ooa_site_publish.sh`. Test: `site_export_production_only_and_public` in `cpp/tests/test_agents.cpp`.

## What is published

`ooa cores site --root $OOA_CORES --out DIR` writes `DIR/ooa_site.json` (temporary file + rename):

| Key | What it is |
|---|---|
| `generated_utc`, `generated_epoch` | when it was written |
| `host` | the host's state and running cores (`host.json`) |
| `production` | the production core: name, description, rules or AI, underlyings, windows, `every_min`, account type, starting cash, limits, running, status (killed or active), the scoreboard (`score`) |
| `account` | the last end-of-day or final snapshot: cash, equity, buying power, realized, unrealized, fees, margin, positions with marks |
| `days` | one row per end of day (equity, realized, unrealized, fees) |
| `trades` | fills (with legs, bid and ask at the fill, fees, realized, the method of the decision and, for an AI core, its reason) and expiry / exercise / assignment events, newest first, the latest 500 |
| `runs` | the latest 40 model runs: time, entries placed and refused, cost and, for an AI core, its plan |
| `validation` | every closed round trip (`round_trips`: opened, closed, method, underlying, legs, qty, entry net, realized, fees, net after fees, win / loss, what closed it), `open_trades`, and `ai_cost_by_day`; the validation and confidence pages compute from it |

Only the production core and the one core marked as the public AI trader ([below](#the-ai-trader-personal-12082026)) are
published; the other candidates stay private (`candidate_cores` is just their count). The file
is public, so it never holds local paths (decision `context_file`), keys, prompts or model identifiers. Promote
another core and the site follows it at the next publish.

### Public names (personal 12/08/2026)

- **No AI model or vendor is named in public.** At most one AI trader is published, as "AI Trader" with a generic
  description, and every string of the export is scrubbed of model and vendor names (an AI's plan text may name
  itself).
- **No person is named in public.** A rules core is published under its code name, never its core name, style or
  owner, so a contributor's core can run and publish under a code name. Keep the owner's name and contact in
  core.json, where they stay private:

      "public_name": "Falcon",
      "owner": {"name": "...", "email": "...", "phone": "..."}

  Without `public_name` a rules core shows as "Rules Trader". The core name, its style and every word of `owner`
  are replaced by the code name anywhere they appear in the export (decision reasons, descriptions).
- **A rules core's rules are private (12/24/2026).** Its `description` is always the general "Fixed rules options
  trader: no AI, the same rules every run" (core.json `description` and `public_description` are never exported), and
  the export holds no `reason` or `plan_reason` of it and no plan text after "plan exit". Prices, results, methods and
  the kind of exit stay. An AI core's reasons are still published.
- `host.running` lists only the published core, by its public name. The export carries `"public_names": 1`; the
  site (websites `php/ocacore_public_names.php`) applies the same rules to an export without it.
- The private admin export keeps the real names.

### The AI Trader (personal 12/08/2026)

One AI core is published beside the production core: mark it with `"public_ai": true` in its core.json (a
non-production AI core; the first by name if several are marked). `ooa cores site` writes it to
`ooa_site_ai.json` in the same shape as `ooa_site.json` (its core under `production`, `"core_role": "ai"`), always
named "AI Trader"; `production` is null when no core is marked or the production core is itself AI (then that is
the one AI trader). `automate/ooa_site_publish.sh` uploads both files. The site shows it under /options/ai/ (the
same pages, reading ooa_site_ai.json), in the menu and on the /options home page and the ocacore.com live strip.

## The admin export (private)

`ooa cores admin --root $OOA_CORES --data $OOA_DATA --out DIR` writes `DIR/ooa_admin.json` for the site's admin page
(`/options/ooa_admin_page/`) and User Login (`/options/ooa_user_login/`): every core (production and candidates) with its
settings, model, scoreboard, risk policy and policy history, playbook, latest lessons, closed trades (outcomes),
latest decisions (no context file paths) and run log; the host; the process manager's status, settings and log;
today's host run log; the website uploads log. It is uploaded outside the web root, to `~/ooa_data/proc/admin/` on
the server, and only the logged-in pages read it. It holds no keys.

## Publishing

`automate/ooa_site_publish.sh once|export|loop [SEC]` (or `automate/ooa_cores.sh site ...`): export to
`$OOA_DATA/website/`, and the admin export to `$OOA_DATA/website/admin/`, then rsync them to `web.example.com:/home/USER/ooa_data/site/`
and `/home/USER/ooa_data/proc/admin/` (port 2222, the OSA
upload key through `drsecrets.sh upload` into an ssh-agent, never a plain key file (`OOA_UPLOAD_KEY` may only name
the public `.pub` key; a private key file is refused), retries with backoff, a time limit per attempt). Log:
`$OOA_DATA/website/updates.log`.

- **Uploads are off unless `OOA_UPLOAD=1`** (environment or `~/.config/ooa/ooa.env`); off, the upload is only logged.
  `$OOA_DATA/var/ooa_upload.off` pauses uploads.
- `automate/ooa_cores.sh host` starts `ooa_site_publish.sh loop` beside the host (every `OOA_SITE_EVERY`, default
  300 s) and publishes once more when the host stops. `OOA_SITE_PUBLISH=0` turns that off.
- Only the node that runs the production host should have `OOA_UPLOAD=1`.

## The site

`datareel/ocacore/options/` in the websites repository: home, `trader.php` (account, equity by day, positions,
limits, daily results), `trades.php`, `runs.php`, `validation.php` (each day's closed trades and totals against the AI cost), `confidence.php` (win rate,
profit factor, expectancy and its t-statistic, a confidence level, results by method / exit / underlying / hold /
entry time, and what they suggest), `status.php` (ok when the core runs and the file is under 20 minutes
old), `about.php` and `docs/` (how the options trading, the trader and the results pages work). `ai/` has the same pages
for the AI Trader. The pages read `~/ooa_data/site/ooa_site.json` of the site owner (or `OOA_DATA`).
