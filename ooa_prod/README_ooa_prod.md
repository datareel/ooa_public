# ooa_public/ooa_prod: the PROD staging copy

An offline source copy of ooa_prod (the C++17 production version of OOA on DataReel 7.5.2), kept in ooa_public as the
code repo for backups and staging. Nothing runs from it: the live programs run from the ooa_prod checkout.

| | |
|---|---|
| Refreshed by | `automate/ooa_prod_staging_sync.sh` (dry run first, then `--run`; names replaced, binaries refused) |
| Source | ooa_prod (the private production repository), branch `master` |
| Kept here | this file (the sync keeps it across refreshes) |

See [../docs/DEVELOPMENT_MODEL.md](../docs/DEVELOPMENT_MODEL.md) for how the Python development version (ooa_public)
and the C++ production version (ooa_prod) relate.
