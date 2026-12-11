#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# test_keys_cli.sh OOA_BINARY FAKES_DIR (OOA_BINARY may be any program taking `keys ...`, e.g. the Python twin): `ooa keys` end to end on a scratch EPDB database (made-up values; never
# the person's own database), where each key comes from (`ooa keys source`), and the database password from a KMS,
# a vault or a command (`ooa keys kms`) through the made-up CLIs in FAKES_DIR (no network, no account), plus the
# smart card wiring. Skipped when epdb_auth_tool is not installed.
set -u
OOA=$1
FAKES=$(cd "$2" && pwd)
command -v epdb_auth_tool >/dev/null 2>&1 || { echo "skipped: no epdb_auth_tool (EPDB is not installed)"; exit 0; }
T=$(mktemp -d "${TMPDIR:-/tmp}/ooa_test_keys_cli.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL $*"; exit 1; }
ok() { echo "ok   $*"; }
unset APCA_API_KEY_ID APCA_API_SECRET_KEY ANTHROPIC_API_KEY GEMINI_API_KEY OOA_KEYS_KEY_FILE OOA_KEYS_RSA OOA_KEYS_SMARTCARD
export OOA_KEYS_DB="$T/keys/ooa_keys.ehd"
PW=scratch-password-1

"$OOA" keys path | grep -qx "$OOA_KEYS_DB" || fail "keys path"
"$OOA" keys list </dev/null 2>&1 | grep -q "no keys database at $OOA_KEYS_DB (make one with: ooa keys init)" || fail "keys list with no database"
echo short | "$OOA" keys init 2>&1 | grep -q "at least 8 characters" || fail "keys short password"
echo $PW | "$OOA" keys init | grep -q "made the keys database $OOA_KEYS_DB" || fail "keys init"
[ "$(stat -c %a "$T/keys")" = 700 ] || fail "keys folder mode"
echo $PW | "$OOA" keys list | grep -q "no keys" || fail "keys list empty"
printf '%s\nusername=MADE-UP-ID\npassword=MADE-UP-SECRET\n' $PW | "$OOA" keys set alpaca > "$T/k1" || fail "keys set"
grep -q "saved alpaca (username, password)" "$T/k1" || fail "keys set output"
grep -q "MADE-UP" "$T/k1" && fail "keys set printed a value"
printf '%s\npassword=MADE-UP-MODEL\n' $PW | "$OOA" keys set gemini > /dev/null || fail "keys set gemini"
echo $PW | "$OOA" keys check alpaca anthropic > "$T/k2"; [ $? = 3 ] || fail "keys check exit code"
grep -q "alpaca  username set password set" "$T/k2" || fail "keys check"
grep -q "anthropic  missing" "$T/k2" || fail "keys check missing"
echo wrong-password | "$OOA" keys list 2>&1 | grep -q "stays locked" || fail "keys wrong password"
ok "keys init, set, list, check (scratch EPDB database)"

# Where each key comes from: the environment first, then the database (here unlocked by an unlock command,
# a made-up password manager; no password file: OOA keeps no password in a plain file)
"$OOA" keys source APCA_API_KEY_ID </dev/null 2>&1 | grep -q "is locked: no unlock method" || fail "keys source locked with no terminal"
"$OOA" keys --password-file /dev/null list </dev/null 2>&1 | grep -q "no password file" || fail "keys --password-file refused"
OOA_KEYS_PASSWORD_FILE=/dev/null "$OOA" keys source APCA_API_KEY_ID </dev/null 2>&1 | grep -q "no password file" || fail "OOA_KEYS_PASSWORD_FILE refused"
export FAKE_LOG="$T/fake.log" FAKE_STORE="$T/fakestore"; mkdir -p "$FAKE_STORE"; : > "$FAKE_LOG"
kooa() { PATH="$FAKES:$PATH" "$OOA" "$@"; }
printf '%s\n' $PW > "$FAKE_STORE/cmdpw"
echo $PW | kooa keys kms setup --provider command --unlock-command "pwcmd --get ooa" > /dev/null || fail "keys source: unlock setup"
kooa keys source APCA_API_KEY_ID APCA_API_SECRET_KEY GEMINI_API_KEY ANTHROPIC_API_KEY > "$T/s1" </dev/null
[ $? = 3 ] || fail "keys source exit code (anthropic missing)"
grep -q "APCA_API_KEY_ID  set (the keys database: alpaca username)" "$T/s1" || fail "keys source alpaca"
grep -q "GEMINI_API_KEY  set (the keys database: gemini password)" "$T/s1" || fail "keys source gemini"
grep -q "ANTHROPIC_API_KEY  missing: .*ooa keys set anthropic" "$T/s1" || fail "keys source missing"
APCA_API_KEY_ID=from-env kooa keys source APCA_API_KEY_ID </dev/null | grep -q "set (the environment)" || fail "keys source environment first"
ALPACA_LIVE_SECRET=x "$OOA" keys source ALPACA_LIVE_SECRET </dev/null | grep -q "names a live trading key" || fail "keys source live key refused"
kooa keys exec -- sh -c 'echo "id=${#APCA_API_KEY_ID} secret=${#APCA_API_SECRET_KEY}"' </dev/null | grep -qx "id=10 secret=14" || fail "keys exec"
"$OOA" keys exec --vars ALPACA_LIVE_SECRET -- true 2>&1 | grep -q "names a live trading key" || fail "keys exec live key refused"
"$OOA" keys exec 2>&1 | grep -q "keys exec \[--vars A,B\] \[--stdin\] -- PROGRAM ARGS" || fail "keys exec usage"
# --stdin (review 12/10 item 16): the keys come as one JSON line on standard input, then end of input; none in the
# program's environment, not even one this process had there
SHOW='import json, os, sys; k = json.loads(sys.stdin.readline())["keys"]
print(len(k["APCA_API_KEY_ID"]), len(k["APCA_API_SECRET_KEY"]), [n for n in os.environ if n.startswith("APCA_")], sys.stdin.read() == "")'
kooa keys exec --stdin -- python3 -I -c "$SHOW" </dev/null | grep -qx "10 14 \[\] True" || fail "keys exec --stdin"
APCA_API_KEY_ID=from-env-1 kooa keys exec --stdin -- python3 -I -c "$SHOW" </dev/null | grep -qx "10 14 \[\] True" \
  || fail "keys exec --stdin: a key from the environment is not handed on there"
# the standalone feeds read them that way (automate/ooa_cores.sh: keys exec --stdin -- ooa_standalone_feeds.py loop)
FEEDS="$(cd "$FAKES/../../.." && pwd)/automate"
kooa keys exec --stdin -- python3 -I -c "import sys; sys.path.insert(0, '$FEEDS'); import ooa_standalone_feeds as f
f.read_keys_stdin(); h = f.headers(); print(len(h['APCA-API-KEY-ID']), len(h['APCA-API-SECRET-KEY']))" </dev/null \
  | grep -qx "10 14" || fail "standalone feeds read the keys from --stdin"
kooa keys kms remove --yes > /dev/null || fail "keys source: unlock remove"
grep -rq "MADE-UP" "$T" --exclude-dir=keys && fail "a key value in a file"
ok "keys source (environment first, then the database; live keys refused); keys exec (environment and --stdin)"

# The live command with the database locked (no unlock method, no terminal): it says the keys are not set and
# never prompts (OOA_KEYS_TEST_LIVE=0 skips it: the Python twin has no live command)
if [ "${OOA_KEYS_TEST_LIVE:-1}" = 1 ]; then
  "$OOA" live --underlyings SPY --journal "$T/j.jsonl" --polls 1 </dev/null 2>&1 | grep -q "Alpaca keys are not set" || fail "live without unlock says the keys are not set"
  ok "live: no unlock, no keys"
fi

# The KMS / vault / command unlock through the made-up CLIs
kooa keys kms status | grep -q "no KMS or vault unlock" || fail "kms status with none"
kooa keys kms providers | grep -q "^  azure" || fail "kms providers"
echo wrong-password-1 | kooa keys kms setup --provider vault --kv-path secret/ooa 2>&1 | grep -q "nothing stored" || fail "kms setup with a wrong password"
[ -e "$T/keys/ooa_keys_unlock.json" ] && fail "kms setup saved with a wrong password"
echo $PW | kooa keys kms setup --provider aws 2>&1 | grep -q "aws needs --key-id" || fail "kms setup checks its settings"
for P in aws gcp azure vault command; do
  case $P in
    aws) set -- --key-id alias/ooa-test --region us-east-1 ;;
    gcp) set -- --key projects/p/locations/global/keyRings/r/cryptoKeys/k ;;
    azure) set -- --vault ooa-test --secret ooa-keys ;;
    vault) set -- --kv-path secret/ooa/keys ;;
    command) printf '%s\n' $PW > "$FAKE_STORE/cmdpw"; set -- --unlock-command "pwcmd --get ooa" ;;
  esac
  echo $PW | kooa keys kms setup --provider $P "$@" | grep -q "password now comes from $P" || fail "kms setup $P"
  kooa keys kms status | grep -q "provider:  $P" || fail "kms status $P"
  kooa keys kms test </dev/null | grep -q "$P unlocked" || fail "kms test $P"
  kooa keys list </dev/null | grep -q "^alpaca$" || fail "kms: keys list through $P"
  # the engine's key source unlocks through it too
  kooa keys source APCA_API_SECRET_KEY </dev/null | grep -q "set (the keys database: alpaca password)" || fail "kms: key source through $P"
  grep -q "$PW" "$T/keys/ooa_keys_unlock.json" && fail "kms: the password in the settings ($P)"
  kooa keys kms remove --yes | grep -q "removed" || fail "kms remove $P"
done
grep -q "$PW" "$FAKE_LOG" && fail "kms: the password in a tool's arguments"
ls -A "$T/keys" | grep -q '^\.ooa_unlock_' && fail "kms: a temporary file left"
[ "$(stat -c %a "$T/keys")" = 700 ] || fail "kms: keys folder mode"
kooa keys --unlock-command "pwcmd --get ooa" list </dev/null | grep -q "^alpaca$" || fail "kms: --unlock-command"
echo $PW | kooa keys kms setup --provider vault --kv-path secret/ooa/keys > /dev/null || fail "kms setup vault again"
echo $PW | kooa keys --no-kms list | grep -q "^alpaca$" || fail "kms: --no-kms"
rm -f "$FAKE_STORE"/vault_*
kooa keys list </dev/null 2>&1 | grep -q "vault unlock: vault failed.*--no-kms asks for the password" || fail "kms: a failing provider"
kooa keys kms remove --yes > /dev/null
ok "keys kms (aws, gcp, azure, vault, command; made-up CLIs)"

# The smart card wiring (a stand-in epdb_auth_tool: the PIN on standard input, never an argument)
export FAKE_PIN=246813
echo $FAKE_PIN | kooa keys --smartcard --smartcard-slot 1 --epdb-auth-tool "$FAKES/fake_epdb" list > /dev/null || fail "smartcard list"
grep -q "epdb --non-interactive --quiet --smartcard --smartcard-pin-fd=0 --smartcard-slot=1 --db-list" "$FAKE_LOG" || fail "smartcard arguments"
grep -q "epdb pin-on-stdin" "$FAKE_LOG" || fail "smartcard PIN on standard input"
grep -q "$FAKE_PIN" "$FAKE_LOG" && fail "smartcard PIN in the arguments"
printf '%s\n' $FAKE_PIN | kooa keys --smartcard init 2>&1 | grep -q "add a smart card after" || fail "smartcard init refused"
echo $PW | kooa keys smartcard add --smartcard-cert-id 02 --epdb-auth-tool "$FAKES/fake_epdb" | grep -q "the smart card has access" || fail "smartcard add"
grep -q "epdb --non-interactive --quiet --password-fd=0 --add-smartcard-cert --smartcard-cert-id=02" "$FAKE_LOG" || fail "smartcard add arguments"
ok "keys smartcard (wiring)"

echo $PW | "$OOA" keys rm gemini --yes | grep -q "removed gemini" || fail "keys rm"
ok "keys rm"
echo "test_keys_cli: all passed"
