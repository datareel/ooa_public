# Keys: OOA's encrypted key store

OOA needs a key only for live market data (Alpaca) and for an AI trader core that calls a paid model. The demo, the
replays, the windows and the stub and rules cores need none.

**Every key is encrypted as shipped.** OOA trades a virtual account and has no order code; it reads no plain text key
file, and its data and model key lookup refuses a name that marks a live or broker account (`LIVE`, `TRADE`,
`TRADING`, `SCHWAB`, `TRADESTATION`, `WEBULL`, `BROKER`). The end user can change their own copy, with the
appropriate warnings first; an AI agent never reads a key value, even when asked ([../AGENTS.md](../AGENTS.md),
section 1; [ooa_prod/docs/ai/changes-on-your-end.md](../ooa_prod/docs/ai/changes-on-your-end.md)). No telemetry: OOA sends nothing about you or
your keys anywhere.

## Where a key comes from

OOA looks for each key in this order, and keeps it in memory only:

1. **The environment.** A secrets loader your node already runs puts it there (for example `drsecrets.sh`), or you
   type it into the shell that starts OOA with `read -rs`.
2. **OOA's encrypted key store** (the default for a new install): an **Encrypted Password Database (EPDB)** file
   that `ooa keys` manages, `~/.config/ooa/keys/ooa_keys.ehd`.

| Environment variable | Store record and field |
|---|---|
| `APCA_API_KEY_ID` | `alpaca`, username (the Alpaca API key id) |
| `APCA_API_SECRET_KEY` | `alpaca`, password (the Alpaca secret) |
| `ANTHROPIC_API_KEY` | `anthropic`, password |
| any other `key_env` of a core, `NAME` | `NAME` in lower case without `_API_KEY`, `_KEY` or `_TOKEN` (`GEMINI_API_KEY` is `gemini`), password |

`ooa keys source [VAR...]` tells where each key comes from, never its value:

```console
$ ooa keys source
APCA_API_KEY_ID  set (the keys database: alpaca username)
APCA_API_SECRET_KEY  set (the keys database: alpaca password)
ANTHROPIC_API_KEY  missing: no key: ANTHROPIC_API_KEY is not set (keys come only from the environment or OOA's encrypted keys database: no anthropic password there; ooa keys set anthropic)
```

## A new key while the cores host runs

After a key was replaced in the store, `ooa cores reload-keys` (`python3 -m ooa.agents.cores_cli reload-keys`) has the
running host read it again, test it with one read only request and use it from the next poll or model run
([cores.md](cores.md#host-settings-without-a-restart)). A key that fails its test is not used and the old one stays.
`OOA_KEYS_REFRESH` names a program that hands the keys over instead of the store. A key is never written to a file, a
log or a command line.

## What you need

`ooa keys` opens the database through EPDB's `epdb_auth_tool`, which OOA does not include. Install the EPDB package
first (free, no additional cost; it runs on your computer with no cloud key service). When `epdb_auth_tool` is not
on the `PATH`, give `--epdb-auth-tool PATH` (or set `OOA_EPDB_AUTH_TOOL`). Without EPDB, everything that needs no
key still works, and keys can still come from the environment.

## The database

| | |
|---|---|
| File | `~/.config/ooa/keys/ooa_keys.ehd` (the `keys` folder mode 700) |
| Another file | `--keys-db FILE`, or `OOA_KEYS_DB=FILE` (a path, never a key) |
| Never | inside `$OOA_DATA`: the data folder is copied to standby nodes |
| Records | one a key, by name (`alpaca`, `anthropic`, `gemini`, ...): letters, digits, `_ - . /`, up to 64 |
| Fields | `username` (the API key id), `password` (the secret), `account-information`, `website-link`, `notes` |

## Unlocking it

**The default is the database password, typed at a terminal: EPDB on your computer, with no other service.** The
other methods are optional and used only when you set them up. Give at most one option.

| Option on `ooa keys` | Unlocks with |
|---|---|
| (none) | the database password, asked with no echo (8 characters or more); with no terminal, the first line of standard input |
| `--key-file FILE` | an EPDB key file (`ooa keys init --key-file FILE` makes it when it is missing) |
| `--rsa-key [--rsa-passphrase-file FILE]` | your EPDB RSA key |
| `--smartcard [--smartcard-slot N] [--smartcard-cert-id ID] [--smartcard-provider MODULE]` | a smart card or token with PKCS#11 that has access to the database (`ooa keys smartcard add`); the PIN asked with no echo |
| `--unlock-command "PROGRAM ARGS"` | the first line a command prints (a password manager's command line, a script) |
| (saved) `ooa keys kms setup` | the password kept in AWS KMS, Google Cloud KMS, Azure Key Vault or HashiCorp Vault, read through that service's own command line tool (below); `--no-kms` asks for the password instead |

The password, the PIN and every value reach `epdb_auth_tool` on its standard input, never on its command line, so
they do not show in a process list.

### The engine, the cores host and the process manager

The programs that read keys (`ooa live`, `ooa traders live`, `ooa cores host`) open the store once, when they first
need a key, and unlock it with the first of these that is set:

| Setting (environment, or `~/.config/ooa/ooa.env`) | Unlocks with |
|---|---|
| `OOA_KEYS_KEY_FILE=FILE` | an EPDB key file |
| `OOA_KEYS_RSA=1` (`OOA_KEYS_RSA_PASSPHRASE_FILE=FILE`) | your EPDB RSA key |
| `OOA_KEYS_SMARTCARD=1` (`_SLOT`, `_CERT_ID`, `_PROVIDER`) | a smart card; the PIN at a terminal only |
| (saved) `ooa keys kms setup` | the KMS, vault or command |
| (none of these) | the password, asked only when a person runs the command at a terminal |

The process manager and the cores host run with no terminal, so they need a key file, an RSA key or the KMS / vault / command unlock. **For an
unattended node, the KMS / vault / command unlock keeps no secret on the node's disk**; a key file is a secret on disk,
readable by you alone. There is no password file: OOA keeps no password in a plain file. `ooa.env` holds these
settings only, never a key.

### A smart card

EPDB can open the database with a smart card or USB token (PKCS#11: a PIV card, a YubiKey-type token, an HSM with a
PKCS#11 module). Give the card access once, unlocking with the password, then use it:

```console
$ ooa keys smartcard add --smartcard-cert-id 01
keys database password:
the smart card has access to /home/you/.config/ooa/keys/ooa_keys.ehd (unlock with: ooa keys --smartcard list)

$ ooa keys --smartcard list
smart card PIN:
alpaca
```

A new database is always made with a password (or `--key-file`); add the card after.

### A KMS, a vault or a command (optional)

With `ooa keys kms setup` the database's **password** is kept by a key service you already use, and OOA asks that
service for it instead of asking you. OOA builds in no cloud library and sends nothing itself: it runs the
service's own command line tool, which you install and sign in to first. The keys stay in the EPDB file either way.

| Provider | Tool | Setup | The password is kept |
|---|---|---|---|
| `aws` | AWS CLI (`aws`) | `--key-id ID\|ARN\|alias/NAME [--region R] [--profile P]` | encrypted by your KMS key; the ciphertext (useless without the key) in the settings |
| `gcp` | Google Cloud CLI (`gcloud`) | `--key projects/P/locations/L/keyRings/R/cryptoKeys/K` | encrypted by your Cloud KMS key, as aws |
| `azure` | Azure CLI (`az`) | `--vault NAME --secret NAME` | as a Key Vault secret |
| `vault` | HashiCorp Vault CLI (`vault`) | `--kv-path PATH [--field password]` (`VAULT_ADDR`, `VAULT_TOKEN` as the tool reads them) | in a KV secret |
| `command` | any program | `--unlock-command "PROGRAM ARGS"` | where that program keeps it (OOA stores nothing) |

```console
$ ooa keys kms setup --provider aws --key-id alias/ooa-keys --region us-east-1
keys database password:
the keys database's password now comes from aws (/home/you/.config/ooa/keys/ooa_keys_unlock.json)
ooa keys and every command that reads a key unlock through it; --no-kms asks for the password instead

$ ooa keys kms test
aws unlocked /home/you/.config/ooa/keys/ooa_keys.ehd (2 keys)
```

`setup` first checks the password you type opens the database, stores it with the provider, reads it back and
compares, and only then saves `ooa_keys_unlock.json` beside the database (mode 600, no secret in it). The password
never goes in a tool's arguments: `gcloud` and `vault` get it on standard input; `aws` and `az` read it from a
temporary file in the private keys folder, mode 600, which is zeroed and removed at once. `--tool PATH` names the
tool when it is not on the `PATH`.

| Command | What it does |
|---|---|
| `ooa keys kms setup --provider P ...` | store the password with P and save the settings |
| `ooa keys kms status` | the provider and its settings (no secret), and whether its tool is found |
| `ooa keys kms test` | unlock through the provider and count the keys |
| `ooa keys kms remove [--yes]` | remove the settings (the password is asked again); an Azure or Vault secret stays there until you remove it |
| `ooa keys kms providers` | the providers and their options |

Any service charges and sign-ins are the provider's.

## The commands

| Command | What it does |
|---|---|
| `ooa keys init` | make the database (asks for the password twice) |
| `ooa keys set NAME [--fields username,password,...]` | add a key or change its fields: each field asked with no echo; an empty answer keeps the field |
| `ooa keys list` | the key names (`ooa keys` alone does the same) |
| `ooa keys check [NAME...]` | each key and whether its username and password are set (never the values); exit 3 when one is missing |
| `ooa keys rm NAME [--yes]` | remove a key, after a `[y/N]` confirmation |
| `ooa keys info` | the database's EPDB format, key count, RSA / smart card users and key generation |
| `ooa keys path` | the database's path (no unlock) |
| `ooa keys source [VAR...]` | where each key comes from: the environment, the database, or why it is missing (never a value) |

### First setup

```console
$ ooa keys init
the new keys database's password:
the same password again:
made the keys database /home/you/.config/ooa/keys/ooa_keys.ehd

$ ooa keys set alpaca
keys database password:
alpaca API key id (username): <paste the key id>
alpaca API secret (password): <paste the secret>
saved alpaca (username, password)

$ ooa keys set anthropic --fields password
keys database password:
anthropic API secret (password): <paste the key>
saved anthropic (password)
```

Nothing you paste is shown. Use Alpaca **market data** keys; OOA never calls Alpaca's trading endpoints. With no
terminal, `ooa keys set` reads `field=value` lines on standard input after the password line (a script that
already holds them in memory).

The Python development version has the same commands: `python3 -m ooa.keys ...` (ooa_public `python/`).

## The Python development version

`python/ooa/keys` is the twin of ooa_prod's `cpp/src/keys` and `ooa keys`: the same database, record names,
unlock methods and commands, through the same `epdb_auth_tool`.

    cd python && python3 -m ooa.keys source
    cd python && python3 -m ooa.keys exec -- python3 -m ooa.agents ...
    cd python && python3 -m ooa.keys exec --stdin -- PROGRAM ...   # the keys as one JSON line on its standard input

`exec --stdin` hands the keys to PROGRAM as `{"keys": {NAME: VALUE}}` on its standard input and puts them in no
process's environment (any process of the same user can read another's environment); prefer it for a program that
can read them that way.

`automate/tests/run_ooa_keys_tests.sh` runs ooa_prod's `cpp/tests/test_keys_cli.sh` against it, with the made-up
cloud CLIs in `ooa_prod/cpp/tests/fakes`, so both answer every command the same way.
