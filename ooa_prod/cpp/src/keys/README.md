# src/keys

OOA's encrypted key store and where every key comes from ([docs/keys.md](../../../docs/keys.md)). No key is ever kept
in a plain text file as shipped; the data and model key lookup refuses live broker key names.

| File | What it is |
|---|---|
| key_source.h / key_source.cpp | `secret(NAME)`: the environment first, else the store (opened once a process: OOA_KEYS_KEY_FILE / _RSA / _SMARTCARD, the saved KMS settings, or the password at a terminal); live key names refused; `live_key(NAME)`, the broker code's entry point (no live name refusal; the broker's live switch decides); the record names |
| keystore.h / keystore.cpp | the EPDB database through `epdb_auth_tool` (password, key file, RSA key, smart card; no password file); secrets on its standard input only |
| unlock.h / unlock.cpp | the database password from AWS KMS, Google Cloud KMS, Azure Key Vault, HashiCorp Vault or a command, through their own CLIs; base64; the settings file |
| sysutil.h / sysutil.cpp | the POSIX layer: run a program with no shell (input, outputs, a time limit), find it on the PATH, private folders and files, a password with no echo, wipe |

## Tests

`cpp/tests/test_keys.cpp` (scratch EPDB databases), `cpp/tests/test_keys_cli.sh` (`ooa keys` end to end; the made-up
cloud CLIs in `cpp/tests/fakes/`).
