# src/api

`ooa_cli.cpp`: the `ooa` command line (synth, import, clock, quote, chain, order, run, account, positions, pnl, report, recover, live, surface, whatif, attribute, traders, cores, keys).
`keys_cmd.h` / `keys_cmd.cpp`: `ooa keys`, OOA's encrypted key store (init, set, list, check, rm, info, path, source, exec, kms, smartcard; [keys.md](../../../docs/keys.md)).
`http_api.h`: the local HTTP JSON API over a running session (127.0.0.1; account, positions, orders, quotes, chain, POST order/cancel, static UI files).

## Docs

- [cli.md](../../../docs/cli.md)
- [keys.md](../../../docs/keys.md)
- ooa_public `docs/reference/api.md`
