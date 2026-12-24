# The process manager

`ooa_manager` (`cpp/src/manager/ooa_manager.cpp`, wrapper `automate/ooa_manager.sh`) runs OOA's trading the way
OSA's and OCA's trader managers run theirs: cron only makes sure the manager runs, and the manager keeps the model
cores host ([cores.md](cores.md)) running on market days inside its window. The host trades every enabled core on
live OPRA quotes (virtual fills only) and publishes the production core and the one public AI trader to the website
([website.md](website.md)).

## Install (each node; the DRCM gate picks the active one)

    cmake --build cpp/build --target ooa_manager                  # once, on the workstation; rsync cpp/bin to the standby
    # a first core from a preset (automate/ooa_traders.example.json); the first core added is the production core
    automate/ooa_cores.sh add ai_trader --preset ai_options
    automate/ooa_cores.sh promote ai_trader                       # only if another core is production
    # website uploads on the node that trades (~/.config/ooa/ooa.env)
    echo OOA_UPLOAD=1 >> ~/.config/ooa/ooa.env
    # crontab, as the OSA / OCA managers:
    @reboot   ${DRTRADE_GATE:-$HOME/git/osa_prod/automate/drtrade_node_gate.sh} ooa_manager.sh || exit 0; $HOME/git/ooa_prod/automate/ooa_manager.sh ensure &> $HOME/ooa_data/logs/ooa_manager_cron.log
    * * * * * ${DRTRADE_GATE:-$HOME/git/osa_prod/automate/drtrade_node_gate.sh} ooa_manager.sh || exit 0; $HOME/git/ooa_prod/automate/ooa_manager.sh ensure &> $HOME/ooa_data/logs/ooa_manager_cron.log

A core with backend `claude_code` and `auth: cli` uses the logged-in Claude Code CLI of the user that runs the manager,
so that node needs `claude` logged in while such a core is on. Each core's own trading window (`windows`) and daily cost
cap are in its `core.json`; the host runs all day so open positions keep their take profit and stop management.

## Config: `$OOA_DATA/etc/ooa_manager.json`

Written with the defaults on first use; read again at every check, so edits apply without a restart. A broken file or a wrong value is logged once and
the settings in use stay.

| Key | Default | What it is |
|---|---|---|
| `enabled` | true | false: the host is stopped and not started |
| `start`, `stop` | 09:30, 16:15 | the window, US Eastern; the host runs on market days from start to stop |
| `holidays` | NYSE 2026-2027 | full-day closes (YYYY-MM-DD); add the next year each December |
| `early_closes` | `[]` | extra 1:00 PM close days (YYYY-MM-DD). The built-in NYSE list (2026-11-27, 2026-12-24, 2027-11-26, 2028-11-24) is in cpp/src/core/calendar.cpp. On an early close the stop moves to 1:00 PM plus the minutes the stop is after 4:00 PM (13:15 by default), AI and rules cores make no new plan after the close, the expiry-day close starts at 12:30 and PM settlement uses the 1:00 PM close |
| `check_seconds` | 15 | how often the manager checks |
| `max_restarts_per_day` | 6 | a host that stops by itself is restarted, at most this many times a day |
| `restart_wait_seconds` | 60 | the wait before a restart |
| `backup_host` | "" | the ssh name of the backup node; the option quote database is replicated there (below). Empty: off |
| `backup_from` | "" | the short host name of the node that sends; every other node ignores `backup_host` (this file is mirrored to them). Empty: any |
| `backup_seconds` | 60 | how often the day being recorded is shipped while the host runs (15 at least) |
| `backup_nightly` | 17:30 | US Eastern; after it the closed days are copied once a day, tried again every 30 minutes until it worked |
| `host_args` | [] | more `ooa cores host` options (`--poll-seconds 15`, `--fees FILE`, ...) |

## Replication of the option quote database

The cluster's file mirror leaves `$OOA_DATA/db` out. With `backup_host` set, the manager runs `automate/ooa_db_backup.sh`:

| Mode | When | What |
|---|---|---|
| `live` | every `backup_seconds` while the host runs, and once when the manager stops | the records today's `quotes.gxd` gained go to the backup's `db/.open/<day>/`; at most about a minute is lost with the primary |
| `nightly` | after `backup_nightly` | each closed day the backup lacks or has otherwise is copied, its fingerprints compared, then moved in whole |
| `check` | by hand | the fingerprints of every closed day on both nodes |
| `adopt` | `ooa_cores.sh host`, before the host starts | on the node that takes over: today's database is built from the shipped records (`ooa db rebuild`) |
| `fetch` | cron on the node that does not run OOA, every minute | what the other node records now comes into `db/.open`; safe while OOA runs there. If that node is lost, `adopt` goes on from it |
| `pull` | by hand, in a failback, with OOA stopped on both nodes | the days the backup recorded come home; both nodes' records are kept |

The way to the backup is ssh, or another command that takes ssh's arguments: `OOA_BACKUP_SSH` in the sending node's
`~/.config/ooa/ooa.env`.

Nothing is sent to a node where OOA runs, nor after a takeover until `pull` has brought home the days the backup recorded. A day that is replaced is kept in `db/.replaced`. Log: `$OOA_DATA/logs/ooa_db_backup.log`;
`ooa_manager.sh status` shows the last result of each.


## Commands

| Command | What it does |
|---|---|
| `ensure` | start the manager in the background unless it runs (cron) |
| `start`, `stop` | start it; stop it (it stops the host first: the cores write their final snapshots, one last website publish) |
| `status [--json]` | the manager, the host, today's restarts and the plan |
| `pause`, `resume` | `$OOA_DATA/var/ooa_manager/PAUSE`: the host is stopped and stays stopped until resume |
| `plan` | today's window and whether the host should run now |

The kill switch of one core (`KILL` in its folder) and `ooa cores disable NAME` work while the manager runs.

## Files

`$OOA_DATA/var/ooa_manager/`: `manager.pid`, `manager.lock` (held while the manager runs; one per data folder),
`status.json`, `PAUSE`. Logs: `$OOA_DATA/logs/ooa_manager.log` (starts, stops, restarts) and
`ooa_cores_host_YYYY-MM-DD.log` (the host and the publisher).
