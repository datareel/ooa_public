# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Optional: the keys database's password from a KMS, a vault or any command (port of cpp/src/keys/unlock). The
default stays EPDB with no other service: nothing here runs unless the person sets it up (`ooa keys kms setup`).

The settings: the keys folder's ooa_keys_unlock.json (mode 600; no secret in it). Each provider through its own
command line tool (no cloud SDK; the person installs and signs in to it): aws (KMS), gcp (Cloud KMS), azure (Key
Vault), vault (HashiCorp Vault KV), command (its first line of output is the password). The password never goes in
a tool's arguments: on its standard input (gcloud, vault) or in a mode 600 temporary file in the keys folder,
zeroed and removed at once (aws fileb://, az --file).
"""
import base64
import binascii
import json
import os

from .keystore import find_program, make_private_dir, run_program

TIMEOUT = 120

PROVIDERS = [
    ('aws', 'AWS KMS (aws kms encrypt / decrypt; --key-id ID, optional --region, --profile)'),
    ('gcp', 'Google Cloud KMS (gcloud kms encrypt / decrypt; --key projects/P/locations/L/keyRings/R/cryptoKeys/K)'),
    ('azure', 'Azure Key Vault (az keyvault secret set / show; --vault NAME --secret NAME)'),
    ('vault', 'HashiCorp Vault KV (vault kv put / get; --path PATH [--field password])'),
    ('command', 'any command that prints the password on its first line (--command "PROGRAM ARGS")'),
]

_KEYS = ('provider', 'key', 'region', 'profile', 'vault_name', 'secret', 'path', 'field', 'tool', 'ciphertext')


def new_config():
    c = {k: '' for k in _KEYS}
    c['command'] = []
    return c


def config_path(keys_dir):
    return os.path.join(keys_dir, 'ooa_keys_unlock.json')


def split_command(line):
    """Words: spaces separate, "..." and '...' group; no shell meaning."""
    words, w, in_word, quote = [], '', False, ''
    for c in line:
        if quote:
            if c == quote:
                quote = ''
            else:
                w += c
        elif c in '"\'':
            quote, in_word = c, True
        elif c in ' \t':
            if in_word:
                words.append(w)
            w, in_word = '', False
        else:
            w += c
            in_word = True
    if in_word:
        words.append(w)
    return words


def tool_name(c):
    if c.get('tool'):
        return c['tool']
    p = c.get('provider')
    if p == 'command':
        return c['command'][0] if c.get('command') else ''
    return {'aws': 'aws', 'gcp': 'gcloud', 'azure': 'az', 'vault': 'vault'}.get(p, '')


def check(c):
    """'' when the provider's settings are complete, else what is missing."""
    p = c.get('provider')
    if p == 'aws':
        return '' if c.get('key') else 'aws needs --key-id (a KMS key id, ARN or alias/NAME)'
    if p == 'gcp':
        k = c.get('key', '')
        return '' if k.startswith('projects/') and '/cryptoKeys/' in k else \
            'gcp needs --key projects/PROJECT/locations/LOCATION/keyRings/RING/cryptoKeys/KEY'
    if p == 'azure':
        return '' if c.get('vault_name') and c.get('secret') else 'azure needs --vault NAME and --secret NAME'
    if p == 'vault':
        return '' if c.get('path') else 'vault needs --path (a KV path, e.g. secret/ooa/keys)'
    if p == 'command':
        return '' if c.get('command') else 'command needs --command "PROGRAM ARGS"'
    return 'no provider %s (aws, gcp, azure, vault, command)' % p


def private_to_me(path, is_dir):
    """'' when path is a real file (or folder), not a symlink, owned by this user, with no group or other
    permission; else the reason (ooa_prod's sys::private_to_me)."""
    import stat
    try:
        st = os.lstat(path)
    except OSError as e:
        return '%s cannot be read: %s' % (path, e.strerror)
    if stat.S_ISLNK(st.st_mode):
        return path + ' is a symlink: refused'
    if not (stat.S_ISDIR(st.st_mode) if is_dir else stat.S_ISREG(st.st_mode)):
        return path + (' is not a folder: refused' if is_dir else ' is not a file: refused')
    if st.st_uid != os.getuid():
        return path + ' is not owned by you: refused'
    if st.st_mode & 0o077:
        return '%s can be read or changed by others (mode %03o): refused; chmod %s it' % (
            path, stat.S_IMODE(st.st_mode), '700' if is_dir else '600')
    return ''


def wipe_file(path):
    """Zeros over the file's own blocks (the same file, not a renamed copy), synced, then removed."""
    try:
        fd = os.open(path, os.O_WRONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    except FileNotFoundError:
        return True
    except OSError:
        fd = None
    ok = fd is not None
    if fd is not None:
        try:
            n = os.fstat(fd).st_size
            while n > 0:
                n -= os.write(fd, b'\0' * min(n, 4096))
            os.fsync(fd)
        except OSError:
            ok = False
        finally:
            os.close(fd)
    try:
        os.remove(path)
    except FileNotFoundError:
        pass
    except OSError:
        ok = False
    return ok


def load(keys_dir):
    """(config or None, error): None with no error when there are no settings."""
    f = config_path(keys_dir)
    if not os.path.lexists(f):
        return None, ''
    # it names a program that runs with your rights and gets the database password: yours alone, or refused
    why = private_to_me(keys_dir, True) or private_to_me(f, False)
    if why:
        return None, why
    try:
        with open(f) as fh:
            j = json.load(fh)
    except (OSError, ValueError):
        return None, f + ' is not JSON'
    if not isinstance(j, dict):
        return None, f + ' is not JSON'
    c = new_config()
    for k in _KEYS:
        v = j.get(k, '')
        c[k] = v if isinstance(v, str) else ''
    if isinstance(j.get('command'), list):
        c['command'] = [w for w in j['command'] if isinstance(w, str)]
    e = check(c)
    if e:
        return None, f + ': ' + e
    if c['provider'] in ('aws', 'gcp') and not c['ciphertext']:
        return None, f + ': no ciphertext (run ooa keys kms setup again)'
    return c, ''


def _write_private(path, data):
    tmp = path + '.tmp'
    try:
        os.remove(tmp)
    except OSError:
        pass
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def save(keys_dir, c):
    """'' when saved, else why."""
    j = {'provider': c['provider'],
         'note': "the keys database's password comes from this provider (ooa keys kms); no secret is in this file"}
    for k in ('key', 'region', 'profile', 'vault_name', 'secret', 'path', 'field', 'tool'):
        if c.get(k):
            j[k] = c[k]
    if c.get('command'):
        j['command'] = c['command']
    if c.get('ciphertext'):
        j['ciphertext'] = c['ciphertext']
    try:
        make_private_dir(keys_dir)
        _write_private(config_path(keys_dir), (json.dumps(j, indent=2) + '\n').encode())
    except OSError as e:
        return str(e)
    return ''


class _TempFile:
    """A mode 600 file in the private keys folder: written, used, zeroed and removed."""

    def __init__(self, keys_dir, data):
        make_private_dir(keys_dir)
        self.path = os.path.join(keys_dir, '.ooa_unlock_%d.tmp' % os.getpid())
        _write_private(self.path, data)

    def read(self):
        with open(self.path, 'rb') as f:
            return f.read()

    def close(self):
        wipe_file(self.path)


def _tool_error(name, started, rc, err, timed_out):
    if not started:
        return 'cannot run ' + name
    if timed_out:
        return '%s did not finish in %d s' % (name, TIMEOUT)
    e = err.split('\n', 1)[0].rstrip('\r')
    return '%s failed (exit code %d)%s' % (name, rc, ': ' + e if e else '')


def _aws_extra(c):
    v = []
    if c.get('region'):
        v += ['--region', c['region']]
    if c.get('profile'):
        v += ['--profile', c['profile']]
    return v


def store(c, keys_dir, password):
    """Store the password with the provider ('' when done, else why); aws / gcp fill c['ciphertext']."""
    e = check(c)
    if e:
        return e
    if c['provider'] == 'command':
        return ''
    name = tool_name(c)
    tool = find_program(name)
    if not tool:
        return name + ' not found: install it (and sign in)'
    p = c['provider']
    if p == 'aws':
        t = _TempFile(keys_dir, password.encode())
        try:
            started, rc, out, err, to = run_program([tool, 'kms', 'encrypt', '--key-id', c['key'], '--plaintext',
                                                     'fileb://' + t.path, '--output', 'text', '--query', 'CiphertextBlob']
                                                    + _aws_extra(c), '', TIMEOUT)
        finally:
            t.close()
        if not started or rc != 0 or to:
            return _tool_error(name, started, rc, err, to)
        c['ciphertext'] = out.split('\n', 1)[0].rstrip('\r')
        try:
            if not c['ciphertext'] or not base64.b64decode(c['ciphertext'], validate=True):
                raise ValueError
        except (ValueError, binascii.Error):
            return name + ' gave no ciphertext'
        return ''
    if p == 'gcp':
        t = _TempFile(keys_dir, b'')
        try:
            started, rc, out, err, to = run_program([tool, 'kms', 'encrypt', '--key', c['key'], '--plaintext-file', '-',
                                                     '--ciphertext-file', t.path], password, TIMEOUT)
            ct = t.read() if started and rc == 0 and not to else b''
        finally:
            t.close()
        if not started or rc != 0 or to:
            return _tool_error(name, started, rc, err, to)
        if not ct:
            return name + ' wrote no ciphertext'
        c['ciphertext'] = base64.b64encode(ct).decode()
        return ''
    if p == 'azure':
        t = _TempFile(keys_dir, password.encode())
        try:
            started, rc, out, err, to = run_program([tool, 'keyvault', 'secret', 'set', '--vault-name', c['vault_name'],
                                                     '--name', c['secret'], '--file', t.path, '--output', 'none'], '', TIMEOUT)
        finally:
            t.close()
    else:   # vault
        field = c.get('field') or 'password'
        started, rc, out, err, to = run_program([tool, 'kv', 'put', c['path'], field + '=-'], password, TIMEOUT)
    if not started or rc != 0 or to:
        return _tool_error(name, started, rc, err, to)
    return ''


def fetch(c, keys_dir):
    """(password, error): from the provider, in memory only."""
    e = check(c)
    if e:
        return '', e
    name = tool_name(c)
    tool = find_program(name)
    if not tool:
        return '', name + ' not found: install it (and sign in), or name it with "tool" in ' + config_path(keys_dir)
    p = c['provider']
    if p in ('aws', 'gcp'):
        try:
            ct = base64.b64decode(c['ciphertext'], validate=True)
        except (ValueError, binascii.Error):
            ct = b''
        if not ct:
            return '', 'the ciphertext in ' + config_path(keys_dir) + ' is not base64'
        t = _TempFile(keys_dir, ct)
        try:
            if p == 'aws':
                started, rc, out, err, to = run_program([tool, 'kms', 'decrypt', '--key-id', c['key'], '--ciphertext-blob',
                                                         'fileb://' + t.path, '--output', 'text', '--query', 'Plaintext']
                                                        + _aws_extra(c), '', TIMEOUT)
                if started and rc == 0 and not to:
                    try:
                        pw = base64.b64decode(out.split('\n', 1)[0].strip(), validate=True).decode().rstrip('\r\n')
                    except (ValueError, binascii.Error, UnicodeDecodeError):
                        return '', name + ' gave no base64 plaintext'
                    return (pw, '') if pw else ('', name + ' gave an empty password')
            else:
                started, rc, out, err, to = run_program([tool, 'kms', 'decrypt', '--key', c['key'], '--ciphertext-file',
                                                         t.path, '--plaintext-file', '-'], '', TIMEOUT)
        finally:
            t.close()
    elif p == 'azure':
        started, rc, out, err, to = run_program([tool, 'keyvault', 'secret', 'show', '--vault-name', c['vault_name'],
                                                 '--name', c['secret'], '--query', 'value', '--output', 'tsv'], '', TIMEOUT)
    elif p == 'vault':
        field = c.get('field') or 'password'
        started, rc, out, err, to = run_program([tool, 'kv', 'get', '-field=' + field, c['path']], '', TIMEOUT)
    else:
        started, rc, out, err, to = run_program([tool] + c['command'][1:], '', TIMEOUT)
    if not started or rc != 0 or to:
        return '', _tool_error(name, started, rc, err, to)
    pw = out.split('\n', 1)[0].rstrip('\r') if p == 'command' else out.rstrip('\r\n')
    if not pw:
        return '', name + ' gave an empty password'
    return pw, ''
