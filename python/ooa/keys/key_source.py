# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Where OOA's keys come from (port of cpp/src/keys/key_source), in order:

    1. the environment (a secrets loader the node runs, or a person's `read -rs`);
    2. OOA's encrypted key store (keystore.py), opened once a process and unlocked by OOA_KEYS_KEY_FILE,
       OOA_KEYS_RSA=1 (OOA_KEYS_RSA_PASSPHRASE_FILE), OOA_KEYS_SMARTCARD=1 (the PIN at a
       terminal), else the saved KMS / vault / command settings, else the password asked at a terminal.

Never a plain text key file; never a live trading key (is_live_key_name). Records: APCA_API_KEY_ID /
APCA_API_SECRET_KEY = alpaca username / password; any other NAME = NAME in lower case without _API_KEY / _KEY /
_TOKEN (ANTHROPIC_API_KEY -> anthropic), its password field.
"""
import getpass
import os
import sys
import threading

from . import unlock
from .keystore import Auth, KeyStore, run_program, valid_name

_LIVE_WORDS = ('LIVE', 'TRADE', 'TRADING', 'SCHWAB', 'TRADESTATION', 'WEBULL', 'BROKER')

_lock = threading.Lock()
_state = {'tried': False, 'prompt': False, 'error': '', 'ks': None, 'values': {},
          'given': {}}   # given: set_key, values given to the running process


def is_live_key_name(env_name):
    """True when an environment variable name marks a live or trading account's key: OOA never accepts one."""
    u = (env_name or '').upper()
    return any(w in u for w in _LIVE_WORDS)


def default_keys_db():
    return os.environ.get('OOA_KEYS_DB') or os.path.join(os.path.expanduser('~'), '.config', 'ooa', 'keys', 'ooa_keys.ehd')


def record_for(env_name):
    """(record, field) or None"""
    if env_name == 'APCA_API_KEY_ID':
        return 'alpaca', 'username'
    if env_name == 'APCA_API_SECRET_KEY':
        return 'alpaca', 'password'
    r = env_name.lower()
    for end in ('_api_key', '_key', '_token'):
        if len(r) > len(end) and r.endswith(end):
            r = r[:-len(end)]
            break
    return (r, 'password') if valid_name(r) else None


def _ask(prompt):
    if not _state['prompt'] or not sys.stdin.isatty():
        return ''
    try:
        return getpass.getpass(prompt)
    except (EOFError, KeyboardInterrupt):
        return ''


def _open():
    s = _state
    if s['tried']:
        return s['ks'] is not None
    s['tried'] = True
    db = default_keys_db()
    if not os.path.exists(db):
        s['error'] = 'no keys database at %s (make one with: ooa keys init)' % db
        return False
    folder = os.path.dirname(db)
    auth = Auth()
    e = os.environ
    if e.get('OOA_KEYS_PASSWORD_FILE'):
        # owner 12/10/2026: no password in a plain file (a KMS, vault or command unlock keeps none on disk)
        s['error'] = ('OOA_KEYS_PASSWORD_FILE is not supported: no password file (OOA keeps no password in a plain file; '
                      'use a KMS / vault / command unlock, a key file, RSA or a smart card)')
        return False
    if e.get('OOA_KEYS_KEY_FILE'):
        auth.method, auth.file = 'key_file', e['OOA_KEYS_KEY_FILE']
    elif e.get('OOA_KEYS_RSA') == '1':
        auth.method, auth.rsa_passphrase_file = 'rsa', e.get('OOA_KEYS_RSA_PASSPHRASE_FILE', '')
    elif e.get('OOA_KEYS_SMARTCARD') == '1':
        pin = _ask('smart card PIN: ')
        if not pin:
            s['error'] = 'OOA_KEYS_SMARTCARD=1 needs a person at a terminal for the PIN'
            return False
        auth = Auth(method='smartcard', smartcard_slot=e.get('OOA_KEYS_SMARTCARD_SLOT', ''),
                    smartcard_cert_id=e.get('OOA_KEYS_SMARTCARD_CERT_ID', ''),
                    smartcard_provider=e.get('OOA_KEYS_SMARTCARD_PROVIDER', ''), password=pin)
    else:
        c, err = unlock.load(folder)
        if c:
            pw, err = unlock.fetch(c, folder)
            if not pw:
                s['error'] = c['provider'] + ' unlock: ' + err
                return False
            auth.password = pw
        elif err:
            s['error'] = err
            return False
        else:
            pw = _ask('OOA keys database password: ')
            if not pw:
                s['error'] = ('the keys database %s is locked: no unlock method (OOA_KEYS_KEY_FILE, '
                              'OOA_KEYS_RSA=1, `ooa keys kms setup`, or a person at a terminal)' % db)
                return False
            auth.password = pw
    ks = KeyStore(db, auth)
    if not ks.tool_found():
        s['error'] = 'epdb_auth_tool not found (%s): install EPDB' % ks.tool
        return False
    s['ks'] = ks
    return True


def secret(env_name):
    """(key, why): in memory only; why never holds a value."""
    if not env_name:
        return '', 'no key variable named'
    if is_live_key_name(env_name):
        return '', env_name + ' names a live trading key: OOA never accepts one (virtual trading only)'
    return _lookup(env_name)


def _lookup(env_name):
    with _lock:
        if env_name in _state['given']:
            return _state['given'][env_name], ''
    k = os.environ.get(env_name, '').rstrip()
    if k:
        return k, ''
    rf = record_for(env_name)
    if not rf:
        return '', 'no key: ' + env_name + ' is not set'
    record, field = rf
    with _lock:
        s = _state
        if env_name not in s['values']:
            v = ''
            if _open():
                r, v = s['ks'].get(record, field)
                if not r.ok and r.code != 3:
                    return '', 'no key: ' + env_name + ' is not set, and the keys database: ' + r.error
            s['values'][env_name] = v.rstrip()
        v = s['values'][env_name]
        if v:
            return v, ''
        where = ('no %s %s there; ooa keys set %s' % (record, field, record)) if s['ks'] else s['error']
        return '', ('no key: ' + env_name + ' is not set (keys come only from the environment or OOA\'s encrypted keys '
                    'database: ' + where + ')')


def set_key(env_name, value):
    """Give this process a new value for a key while it runs (the host's reload, after its test): secret() then returns
    it in place of the environment's or the store's. An empty value takes it back. In memory only."""
    with _lock:
        _state['given'].pop(env_name, None)
        if value:
            _state['given'][env_name] = value


def read_again(env_name):
    """(key, why): a key read again from its source, past what this process has read before: the refresh program in
    OOA_KEYS_REFRESH (a node whose keys come from a secrets loader: `PROGRAM NAME` prints the value into a pipe), else
    OOA's key store opened again, else the environment. The keys in use are not changed; why never holds a value."""
    if not env_name:
        return '', 'no key variable named'
    if is_live_key_name(env_name):
        return '', env_name + ' names a live trading key: OOA never accepts one (virtual trading only)'
    prog = os.environ.get('OOA_KEYS_REFRESH', '')
    if prog:
        started, rc, out, _, timed_out = run_program([prog, env_name], '', 60)
        v = out.rstrip() if started and not timed_out and rc == 0 else ''
        if v:
            return v, ''
        return '', 'no key: ' + env_name + (
            ': the refresh program did not start' if not started else ': the refresh program took too long' if timed_out
            else ' was not found by the refresh program (exit %d)' % rc)
    with _lock:   # the store again, not what was read before
        _state.update(tried=False, error='', ks=None, values={})
        rf = record_for(env_name)
        if rf and _open():
            r, v = _state['ks'].get(*rf)
            v = v.rstrip() if r.ok else ''
            if v:
                return v, ''
    v = os.environ.get(env_name, '').rstrip()
    return v, '' if v else 'no key: ' + env_name + " is neither in OOA's keys database nor in the environment"


def live_key(env_name):
    """(key, why): a live broker key, for broker code only (owner 12/10/2026: OOA may accept live keys for the
    user's own account, from the encrypted store or the environment only): the environment, then the store, as
    secret(), without the live name refusal. Reading a key sends no order."""
    if not env_name:
        return '', 'no key variable named'
    return _lookup(env_name)


def allow_password_prompt(allow):
    with _lock:
        _state['prompt'] = bool(allow)


def reset_key_source():
    with _lock:
        _state.update(tried=False, error='', ks=None, values={}, given={})
