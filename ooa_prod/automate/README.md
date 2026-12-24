# automate

| Script | What it is for |
|---|---|
| ooa_engine.sh | start an ooa engine: `demo` (held replay on synthetic quotes) or `live TICKERS` (Alpaca OPRA, virtual fills); API on 127.0.0.1:8787 |
| ooa_keys_refresh.sh | reads one key again from drsecrets for the running cores host (`ooa cores reload-keys`); the value goes only into a pipe |
| count_lines.py | lines of code by language (`--by-dir`, `--json`, `--all` for vendored and generated files) |
| ooa_launcher.sh | the OOA app launcher window (cpp/bin/ooa_launcher) |
| ooa_launcher.example.cfg | the launcher's tiles (copied to ~/.config/ooa/ooa_prod_launcher.cfg on the first run) |
| ooa_cores.sh | model cores ([docs/cores.md](../docs/cores.md)): `list`, `add NAME`, `remove NAME`, `enable` / `disable`, `set`, `check`, `promote`, `scoreboard`, `host` (live), `host-show`, `host-set`, `reload-keys`, `site`, `demo`, `reload` |
| ooa_manager.sh | the process manager ([docs/manager.md](../docs/manager.md)): `ensure` (cron), `start`, `stop`, `status`, `pause`, `resume`, `plan` |
| ooa_site_publish.sh | the website export and upload ([docs/website.md](../docs/website.md)): `once`, `export`, `loop [SEC]`; uploads only with `OOA_UPLOAD=1` |
| ooa_osa_news.sh | OSA's news items into `$OOA_DATA/news/osa` (read only on the OSA side); the cores host runs it every 2 minutes. A line already there is dropped, and an item over 2 days old |
| ooa_standalone_feeds.py | Alpaca news, ideas and open interest for a node without OSA ([docs/standalone.md](../docs/standalone.md)); off by default |
| ooa_db_backup.sh | the option quote database on the backup node ([docs/manager.md](../docs/manager.md)): `live`, `nightly`, `check`, `adopt`, `fetch`, `pull`; all but `adopt` need the backup node's name (`backup_host`) |
| ooa_ai_traders.sh | the AI options traders: `demo` (stub models over the demo quotes), `live`, `scoreboard`, `kill NAME`, `resume NAME` |
| ooa_traders.example.json | the example traders and core presets (three stub models; the AI and fixed-rules presets, disabled) |
| ooa_desktop_files.sh | GNOME menu entries and the icon for the OOA windows and launcher (dry run by default; --install, --remove), only ooa_* files under ~/.local/share |
| ooa_llms_full.py | writes `llms-full.txt` (AGENTS.md and the docs/ai guides in one file); `--check` tells whether it is current |
| ooa_doc_links.py | checks the relative links and #anchors of every Markdown file (docs/ and the READMEs); exit 0 when none is broken |
