# automate

The scripts of the development version.

| File | What it is for |
|---|---|
| ooa_prod_staging_sync.sh | refresh the PROD staging copy `ooa_prod/` from ooa_prod's master: dry run unless `--run`, private names replaced, binaries refused, staged not committed. `--cuts FILE` (default `~/.config/ooa/publish_cuts.json`, kept outside the repo): files and text that stay out of the copy |
| public_release_check.sh | the last check before the repo or a release is published: every tracked file (this repo and the `ooa_prod/` copy) scanned for the private name list, key material and binaries; read only |
| count_lines.py | lines of code by language (`--by-dir`, `--json`, `--all` adds the ooa_prod/ copy, vendored and generated files) |
| ooa_llms_full.py | writes `llms-full.txt` (this AGENTS.md, ooa_prod/AGENTS.md and the ooa_prod/docs/ai guides in one file); `--check` tells whether it is current |
| ooa_doc_links.py | check every relative Markdown link and anchor in this repo |
| tests/ | script tests and (as modules are ported) the Python / C++ parity gates |
