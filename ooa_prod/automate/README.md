# automate

| Script | What it is for |
|---|---|
| ooa_engine.sh | start an ooa engine: `demo` (held replay on synthetic quotes) or `live TICKERS` (Alpaca OPRA, virtual fills); API on 127.0.0.1:8787 |
| count_lines.py | lines of code by language (`--by-dir`, `--json`, `--all` for vendored and generated files) |
| ooa_launcher.sh | the OOA app launcher window (cpp/bin/ooa_launcher) |
| ooa_launcher.example.cfg | the launcher's tiles (copied to ~/.config/ooa/ooa_prod_launcher.cfg on the first run) |
| ooa_cores.sh | model cores ([docs/cores.md](../docs/cores.md)): `list`, `add NAME`, `remove NAME`, `enable` / `disable`, `promote`, `scoreboard`, `host` (live), `demo`, `reload` |
| ooa_ai_traders.sh | the AI options traders: `demo` (stub models over the demo quotes), `live`, `scoreboard`, `kill NAME`, `resume NAME` |
| ooa_traders.example.json | the example traders (three stub models, one Claude Code trader, disabled) |
| ooa_desktop_files.sh | GNOME menu entries and the icon for the OOA windows and launcher (dry run by default; --install, --remove), only ooa_* files under ~/.local/share |
| ooa_llms_full.py | writes `llms-full.txt` (AGENTS.md and the docs/ai guides in one file); `--check` tells whether it is current |
| ooa_doc_links.py | checks the relative links and #anchors of every Markdown file (docs/ and the READMEs); exit 0 when none is broken |
