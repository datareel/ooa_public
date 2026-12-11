# Keys: setting up OOA's encrypted key store

Rules first ([../../AGENTS.md](../../AGENTS.md), section 1): the person types every key value at a hidden prompt;
the agent never sees, types, prints or stores one, even when asked. As shipped there is no plain text key file;
a change to that on the person's end comes with a warning first ([changes-on-your-end.md](changes-on-your-end.md)). The full reference is [../keys.md](../keys.md).

## 1. Is a key needed?

Only for live Alpaca market data (`ooa live`, the cores host) and for an AI core on a paid model (`api` backend,
`claude_code` with `auth: api_key`, a `command` backend with a `key_env`). Demos, replays, the windows and the stub
and rules cores need none. Check first (read only; never shows a value):

    cpp/bin/ooa keys source                                  # Alpaca and the Anthropic key
    cpp/bin/ooa keys source GEMINI_API_KEY                   # a core's key_env

A key already in the environment (a node's own secrets loader, such as `drsecrets.sh`) wins and needs nothing here.

## 2. The default: EPDB with a password

Needs EPDB's `epdb_auth_tool` (`command -v epdb_auth_tool`; install the EPDB package if it is missing, free, no
cloud service). Each command asks the person for the database password with no echo:

    cpp/bin/ooa keys init                                    # the person sets the password (twice, 8+ characters)
    cpp/bin/ooa keys set alpaca                              # the person pastes the key id and the secret
    cpp/bin/ooa keys set anthropic --fields password         # an AI model key, only when a core needs it
    cpp/bin/ooa keys check alpaca                            # "alpaca  username set password set"

Use Alpaca **market data** keys. The database is `~/.config/ooa/keys/ooa_keys.ehd`, folder mode 700, never in
`$OOA_DATA`.

## 3. Unattended: the process manager and the cores host

They run with no terminal, so the person picks an unlock method that needs none, and puts its setting (a path or
`1`, never a key) in `~/.config/ooa/ooa.env`; then the manager is restarted (`automate/ooa_manager.sh stop`, `start`).

| Choice | Steps | Secret on the node's disk |
|---|---|---|
| KMS or vault (recommended for a server) | the person installs and signs in to the provider's tool, then `cpp/bin/ooa keys kms setup --provider aws --key-id alias/NAME [--region R]` (or `gcp --key projects/...`, `azure --vault V --secret S`, `vault --kv-path PATH`) and types the database password; `cpp/bin/ooa keys kms test` | none (the cloud identity unlocks it) |
| A password manager | `cpp/bin/ooa keys kms setup --provider command --unlock-command "pass show ooa/keys"` | the manager's own |
| An EPDB RSA key | `OOA_KEYS_RSA=1` (and `OOA_KEYS_RSA_PASSPHRASE_FILE`) | the RSA key |
| An EPDB key file | `cpp/bin/ooa keys init --key-file FILE` on a new database; `OOA_KEYS_KEY_FILE=FILE` | the key file (mode 600) |

A smart card (`ooa keys smartcard add`, then `--smartcard` / `OOA_KEYS_SMARTCARD=1`) needs a person for the PIN, so
it suits work at a terminal, not the manager.

Check it as the manager would, with no terminal:

    cpp/bin/ooa keys source </dev/null

## 4. When it fails

| Message | Meaning |
|---|---|
| `epdb_auth_tool not found` | EPDB is not installed, or give `--epdb-auth-tool PATH` / `OOA_EPDB_AUTH_TOOL` |
| `no keys database at ...` | `ooa keys init` not run yet, or `OOA_KEYS_DB` points elsewhere |
| `... is locked: no unlock method` | no terminal and none of the section 3 settings: pick one |
| `... (the database stays locked)` | the wrong password, key file or card |
| `aws unlock: aws failed ...` (or gcp, azure, vault, command) | the provider's tool: not signed in, no access to the key; `--no-kms` uses the password |
| `names a live trading key` | refused by design: a model key or a data key never has a live broker's name; OOA uses data and model keys only |
