# docs

<img src="images/ooa_icon/ooa-icon.svg" alt="OOA" width="96" height="96">

The essentials to build, run and maintain OOA's production programs. The full documentation set (overview,
architecture, models, AI traders, windows, API, journal and data formats, development) is in ooa_public `docs/`;
see [DEVELOPMENT_MODEL.md](DEVELOPMENT_MODEL.md) for the split.

| | |
|---|---|
| Status | essentials (split from the full set 12/02/2026) |
| Start with | [install.md](install.md), then [quickstart.md](quickstart.md) |

## Files

| File | What it is for |
|---|---|
| [DEVELOPMENT_MODEL.md](DEVELOPMENT_MODEL.md) | the Python (ooa_public, development) / C++ (ooa_prod, production) split, the parity gate, where the docs live |
| [install.md](install.md) | requirements, build, tests, GNOME menu entries |
| [quickstart.md](quickstart.md) | a demo engine, the launcher, a first manual trade, the AI traders demo |
| [operations.md](operations.md) | the scripts, live mode with Alpaca, restart recovery, data and log locations, troubleshooting |
| [cli.md](cli.md) | every `ooa` command and option, with real output |
| [keys.md](keys.md) | OOA's encrypted key store (`ooa keys`, EPDB by default): unlock by password, key file, RSA, smart card, command, or AWS / GCP / Azure / Vault; where each key comes from |
| [cores.md](cores.md) | model cores: several cores (AI or fixed rules) in one host, added / removed / edited / promoted with no restarts |
| [core_settings.md](core_settings.md) | the 12/14/2026 loss fix settings of a core: what each does, its legacy value, how to revert |
| [personal_core.md](personal_core.md) | the personal rules core: fixed rules, no AI (12/08/2026; internal, a stub in the public copy) |
| [website.md](website.md) | the production core posts its trades and results to https://ocacore.com/options/ |
| [manager.md](manager.md) | the process manager: runs the cores host on market days (cron ensure, DRCM gate) |
| [shared_options_feed.md](shared_options_feed.md) | the one live options fetcher: OOA writes every poll and the unusual options activity OSA reads; request files |
| [standalone.md](standalone.md) | OOA on a node of its own: its own Alpaca news, ideas and open interest (OOA_STANDALONE=1, off) |
| [reference/config.md](reference/config.md) | environment variables, the fee schedule, session settings, the launcher config |
| [changelog.md](changelog.md) | the phases and changes with their branches, commits and notes |
| [ai/](ai/README.md) | task guides for AI-assisted work: building, setup, data connections, AI trader backends, tests and upgrades, troubleshooting (start with ../AGENTS.md) |
| [images/](images/README.md) | the OOA logo set every document, GUI and package uses (site style icons, 12/08/2026) |
