# Setting up a node

Rules: [AGENTS.md](../../AGENTS.md) section 1. References: [../operations.md](../operations.md),
[../reference/config.md](../reference/config.md), [../cores.md](../cores.md), [../manager.md](../manager.md).

## 1. Folders

| Folder | What | Created by |
|---|---|---|
| `$OOA_DATA` (default `~/ooa_data`) | journals, recordings, the cores, the shared feed, logs | the scripts, on first use |
| `~/.config/ooa/` | `ooa.env`, `traders.json`, the launcher config, settings only, never keys | the person (and the launcher's first run) |
| `~/.cache/ooa_prod_launcher/` | output of the apps the launcher starts | the launcher |

    mkdir -p ~/.config/ooa && chmod 700 ~/.config/ooa

## 2. Environment (`~/.config/ooa/ooa.env`)

Read by `automate/ooa_manager.sh` and `automate/ooa_site_publish.sh`. Plain `NAME=value` settings; **never a key**
(keys come only from the environment or OOA's encrypted key store, [keys.md](keys.md); `ooa.env` may hold the key store's
unlock settings, such as `OOA_KEYS_KEY_FILE=PATH`, never a key).

| Variable | When |
|---|---|
| `OOA_DATA=/path` | the data folder is not `~/ooa_data` |
| `OOA_STANDALONE=1` | no OSA on this node: OOA fetches its own news, ideas and open interest ([data-connections.md](data-connections.md#5-standalone-no-osa-on-the-node)) |
| `OOA_SITE_PUBLISH=0` | no website export beside the cores host |
| `OOA_UPLOAD=1` + `OOA_UPLOAD_DEST` (`OOA_UPLOAD_KEY` only a public `.pub` key) | upload the website export (the node that trades only; [../website.md](../website.md)); the private upload key comes only from the encrypted secrets store into an ssh-agent |

## 3. First run, no keys

    automate/ooa_engine.sh demo          # one engine, synthetic quotes, API on 127.0.0.1:8787
    automate/ooa_launcher.sh             # the windows; writes ~/.config/ooa/ooa_prod_launcher.cfg on first run
    automate/ooa_cores.sh demo           # the cores host on synthetic quotes, into $OOA_DATA/cores_demo

## 4. Cores (the AI options traders)

A core is one trader with its own model, account and records under `$OOA_DATA/cores/NAME/`. The presets are the
traders of `automate/ooa_traders.example.json` (`stub_*` need no model or key).

    automate/ooa_cores.sh presets
    automate/ooa_cores.sh add test1 --preset stub_directional --underlyings SPY
    automate/ooa_cores.sh list
    automate/ooa_cores.sh promote test1        # the production core (the first one added already is)

Adding, enabling, promoting and removing cores are trading decisions: the person's (AGENTS.md rule 7).

## 5. Live and the process manager

Live needs market data keys in OOA's encrypted key store ([keys.md](keys.md)) or the environment ([data-connections.md](data-connections.md)). Then either run the host by hand:

    automate/ooa_cores.sh host                 # Ctrl-C stops it; every core writes its final snapshot

or let the process manager run it on market days (9:30 AM to 4:15 PM ET), started from cron:

    cpp/bin/ooa_manager status
    automate/ooa_manager.sh ensure             # what the cron line runs every minute ([../manager.md](../manager.md))

Adding the cron lines changes the node: show them to the person first. On a two-node setup with a failover gate,
the gate script decides which node runs it ([../manager.md](../manager.md)).

## 6. Done when

`automate/ooa_cores.sh list` shows the cores, `$OOA_DATA/cores/host.json` says `running` while the host runs, and
`tail $OOA_DATA/cores/host.log` shows no refusals.
