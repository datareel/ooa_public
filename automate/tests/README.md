# automate/tests

| File | What it is for |
|---|---|
| run_ooa_python_tests.sh | the Python unit tests in `python/tests` (unittest) |
| run_ooa_parity_tests.sh | the parity gates: builds `cpp/parity` drivers against ooa_prod's own sources (`--prod DIR`, default `~/git/ooa_prod`, else the `ooa_prod/` staging copy) in a scratch folder and compares the Python with them. Pricing: 1533 cases, every number byte-equal on 12/02/2026 |
| run_ooa_keys_tests.sh | the key store's parity: ooa_prod's `cpp/tests/test_keys_cli.sh` (made-up cloud CLIs, a scratch EPDB database) run against the Python twin `python3 -m ooa.keys` |
| run_ooa_prod_staging_sync_tests.sh | ooa_prod_staging_sync.sh on a made-up repo and name list: dry run, names replaced, names left and binaries refused, owner-only list |
