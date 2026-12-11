# The process manager

`ooa_manager` (`cpp/src/manager/ooa_manager.cpp`, wrapper `automate/ooa_manager.sh`) runs OOA's trading the way
OSA's and OCA's trader managers run theirs: cron only makes sure the manager runs, and the manager keeps the model
cores host ([cores.md](cores.md)) running on market days inside its window. The host trades every enabled core on
live OPRA quotes (virtual fills only) and publishes the production core to the website ([website.md](website.md)).

## Install (each node; the DRCM gate picks the active one)

    cmake --build cpp/build --target ooa_manager                  # once, on the workstation; rsync cpp/bin to the standby
    # the production core: the AI options trader preset (automate/ooa_traders.example.json, "ai_options")
    automate/ooa_cores.sh add ai_trader --preset ai_options
    automate/ooa_cores.sh promote ai_trader                       # only if another core is production
    # website uploads on the node that trades (~/.config/ooa/ooa.env)
    echo OOA_UPLOAD=1 >> ~/.config/ooa/ooa.env
    # crontab, as the OSA / OCA managers:
    @reboot   ${DRTRADE_GATE:-$HOME/git/osa_prod/automate/drtrade_node_gate.sh} ooa_manager.sh || exit 0; $HOME/git/ooa_prod/automate/ooa_manager.sh ensure &> $HOME/ooa_data/logs/ooa_manager_cron.log
    * * * * * ${DRTRADE_GATE:-$HOME/git/osa_prod/automate/drtrade_node_gate.sh} ooa_manager.sh || exit 0; $HOME/git/ooa_prod/automate/ooa_manager.sh ensure &> $HOME/ooa_data/logs/ooa_manager_cron.log

The Claude core uses the logged-in Claude Code CLI (`auth: cli`) of the user that runs the manager, so that node
needs `claude` logged in. Its own trading window (09:45-10:45 ET) and its daily cost cap are in its `core.json`;
the host runs all day so open positions keep their take profit and stop management.

## Config: `$OOA_DATA/etc/ooa_manager.json`

Written with the defaults on first use; read again at every check, so edits apply without a restart.

| Key | Default | What it is |
|---|---|---|
| `enabled` | true | false: the host is stopped and not started |
| `start`, `stop` | 09:30, 16:15 | the window, US Eastern; the host runs on market days from start to stop |
| `holidays` | NYSE 2026-2027 | full-day closes (YYYY-MM-DD); add the next year each December |
| `check_seconds` | 15 | how often the manager checks |
| `max_restarts_per_day` | 6 | a host that stops by itself is restarted, at most this many times a day |
| `restart_wait_seconds` | 60 | the wait before a restart |
| `host_args` | [] | more `ooa cores host` options (`--poll-seconds 15`, `--fees FILE`, ...) |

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
