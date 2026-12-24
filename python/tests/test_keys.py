# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.keys (port of ooa_prod cpp/tests/test_keys.cpp): scratch EPDB databases with made-up values (skipped without
epdb_auth_tool), the unlock settings, base64 / command splitting, the key source (environment first, then the store;
live keys refused). Never the person's own database."""
import os
import stat
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))

from ooa.keys import key_source, unlock  # noqa: E402
from ooa.keys.keystore import Auth, KeyStore, valid_name  # noqa: E402

HAVE_EPDB = KeyStore('', Auth()).tool_found()


class KeyStoreTest(unittest.TestCase):
    @unittest.skipUnless(HAVE_EPDB, 'epdb_auth_tool not installed')
    def test_password_unlock(self):
        with tempfile.TemporaryDirectory() as d:
            db = os.path.join(d, 'keys', 'ooa_keys.ehd')
            ks = KeyStore(db, Auth(password='scratch-password-1'))
            self.assertTrue(ks.create().ok)
            self.assertEqual(stat.S_IMODE(os.stat(os.path.join(d, 'keys')).st_mode), 0o700)
            self.assertFalse(ks.create().ok)
            r, names = ks.list()
            self.assertTrue(r.ok)
            self.assertEqual(names, [])
            self.assertTrue(ks.set('alpaca', [('username', 'MADE-UP-ID'), ('password', 'made\\up\tsecret=x')]).ok)
            self.assertTrue(ks.set('anthropic', [('password', 'MADE-UP-2')]).ok)
            self.assertEqual(ks.list()[1], ['alpaca', 'anthropic'])
            self.assertEqual(ks.get('alpaca', 'password')[1].rstrip('\n'), 'made\\up\tsecret=x')
            self.assertTrue(ks.set('alpaca', [('password', 'MADE-UP-NEW')]).ok)
            self.assertEqual(ks.get('alpaca', 'username')[1].rstrip('\n'), 'MADE-UP-ID')
            r, v = ks.get('gemini', 'password')
            self.assertEqual((r.ok, r.code, v), (False, 3, ''))
            self.assertFalse(ks.set('bad name', [('password', 'x')]).ok)
            self.assertFalse(ks.set('x', [('bogus', 'x')]).ok)
            w = KeyStore(db, Auth(password='not-the-password')).list()[0]
            self.assertEqual((w.ok, w.code), (False, 2))
            self.assertNotIn('not-the-password', w.error)
            self.assertTrue(ks.remove('anthropic').ok)
            r, info = ks.info()
            self.assertTrue(r.ok)
            self.assertIn('"records": 1', info)
            self.assertNotIn('MADE-UP', info)

    def test_names(self):
        self.assertTrue(valid_name('coinbase/view'))
        self.assertFalse(valid_name('-rf'))
        self.assertFalse(valid_name(''))
        self.assertEqual(key_source.record_for('APCA_API_KEY_ID'), ('alpaca', 'username'))
        self.assertEqual(key_source.record_for('APCA_API_SECRET_KEY'), ('alpaca', 'password'))
        self.assertEqual(key_source.record_for('ANTHROPIC_API_KEY'), ('anthropic', 'password'))
        self.assertEqual(key_source.record_for('MY_MODEL_TOKEN'), ('my_model', 'password'))
        for live in ('ALPACA_LIVE_SECRET', 'COINBASE_TRADE_API_KEY', 'SCHWAB_APP_SECRET', 'my_broker_key'):
            self.assertTrue(key_source.is_live_key_name(live))
        self.assertFalse(key_source.is_live_key_name('APCA_API_KEY_ID'))
        # live_key, the broker code's entry point, reads a live broker key; data / model lookups still refuse it
        os.environ['ALPACA_LIVE_SECRET'] = 'made-up\n'
        try:
            self.assertEqual(key_source.live_key('ALPACA_LIVE_SECRET'), ('made-up', ''))
            self.assertEqual(key_source.secret('ALPACA_LIVE_SECRET')[0], '')
        finally:
            del os.environ['ALPACA_LIVE_SECRET']


class KeySourceTest(unittest.TestCase):
    def setUp(self):
        self.saved = {k: os.environ.get(k) for k in ('OOA_KEYS_DB', 'OOA_KEYS_KEY_FILE', 'OOA_TEST_SRC_API_KEY',
                                                     'APCA_API_KEY_ID', 'APCA_API_SECRET_KEY', 'OOA_KEYS_PASSWORD_FILE',
                                                     'OOA_KEYS_RSA', 'OOA_KEYS_SMARTCARD')}
        for k in self.saved:
            os.environ.pop(k, None)
        key_source.reset_key_source()

    def tearDown(self):
        for k, v in self.saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        key_source.reset_key_source()

    def test_source(self):
        with tempfile.TemporaryDirectory() as d:
            os.environ['OOA_KEYS_DB'] = os.path.join(d, 'none.ehd')
            v, why = key_source.secret('OOA_TEST_SRC_API_KEY')
            self.assertEqual(v, '')
            self.assertIn('no keys database', why)
            os.environ['OOA_TEST_SRC_API_KEY'] = 'from-env\n'
            self.assertEqual(key_source.secret('OOA_TEST_SRC_API_KEY'), ('from-env', ''))
            os.environ['ALPACA_LIVE_SECRET'] = 'x'
            try:
                v, why = key_source.secret('ALPACA_LIVE_SECRET')
                self.assertEqual(v, '')
                self.assertIn('live trading key', why)
            finally:
                del os.environ['ALPACA_LIVE_SECRET']
            if not HAVE_EPDB:
                return
            kf = os.path.join(d, 'secret', 'ooa_keys.key')
            db = os.path.join(d, 'keys', 'ooa_keys.ehd')
            ks = KeyStore(db, Auth(method='key_file', file=kf))
            self.assertTrue(ks.create().ok)
            self.assertTrue(ks.set('ooa_test_src', [('password', 'MADE-UP-FROM-STORE')]).ok)
            self.assertTrue(ks.set('alpaca', [('username', 'MADE-UP-ID'), ('password', 'MADE-UP-SECRET')]).ok)
            os.environ['OOA_KEYS_DB'] = db
            os.environ['OOA_KEYS_KEY_FILE'] = kf
            key_source.reset_key_source()
            self.assertEqual(key_source.secret('OOA_TEST_SRC_API_KEY')[0], 'from-env')   # the environment wins
            del os.environ['OOA_TEST_SRC_API_KEY']
            self.assertEqual(key_source.secret('OOA_TEST_SRC_API_KEY')[0], 'MADE-UP-FROM-STORE')
            self.assertEqual(key_source.secret('APCA_API_KEY_ID')[0], 'MADE-UP-ID')
            self.assertEqual(key_source.secret('APCA_API_SECRET_KEY')[0], 'MADE-UP-SECRET')
            v, why = key_source.secret('GEMINI_API_KEY')
            self.assertEqual(v, '')
            self.assertIn('ooa keys set gemini', why)
            os.environ['OOA_KEYS_KEY_FILE'] = os.path.join(d, 'no.key')
            key_source.reset_key_source()
            v, why = key_source.secret('OOA_TEST_SRC_API_KEY')
            self.assertEqual(v, '')
            self.assertTrue(why and 'MADE-UP' not in why)
            del os.environ['OOA_KEYS_KEY_FILE']
            key_source.reset_key_source()
            v, why = key_source.secret('OOA_TEST_SRC_API_KEY')
            self.assertIn('locked', why)


class ReadAgainTest(unittest.TestCase):
    def test_a_key_read_again_while_running(self):
        """12/23/2026: the key in use changes only through set_key."""
        saved = {k: os.environ.get(k) for k in ('OOA_KEYS_DB', 'OOA_KEYS_REFRESH', 'OOA_TEST_AGAIN_API_KEY')}
        with tempfile.TemporaryDirectory() as d:
            try:
                os.environ.update(OOA_KEYS_DB=os.path.join(d, 'none.ehd'), OOA_TEST_AGAIN_API_KEY='fake-old')
                key_source.reset_key_source()
                prog = os.path.join(d, 'refresh.sh')
                with open(prog, 'w') as f:
                    f.write('#!/bin/sh\ncat "%s/$1" 2>/dev/null || exit 3\n' % d)
                os.chmod(prog, 0o700)
                os.environ['OOA_KEYS_REFRESH'] = prog
                v, why = key_source.read_again('OOA_TEST_AGAIN_API_KEY')
                self.assertEqual(v, '')
                self.assertIn('exit 3', why)
                with open(os.path.join(d, 'OOA_TEST_AGAIN_API_KEY'), 'w') as f:
                    f.write('fake-new\n')
                self.assertEqual(key_source.read_again('OOA_TEST_AGAIN_API_KEY'), ('fake-new', ''))
                self.assertEqual(key_source.secret('OOA_TEST_AGAIN_API_KEY')[0], 'fake-old')
                key_source.set_key('OOA_TEST_AGAIN_API_KEY', 'fake-new')
                self.assertEqual(key_source.secret('OOA_TEST_AGAIN_API_KEY')[0], 'fake-new')
                v, why = key_source.read_again('ALPACA_LIVE_SECRET')
                self.assertEqual(v, '')
                self.assertIn('live trading key', why)
                del os.environ['OOA_KEYS_REFRESH']
                self.assertEqual(key_source.read_again('OOA_TEST_AGAIN_API_KEY')[0], 'fake-old')
            finally:
                for k, v in saved.items():
                    os.environ.pop(k, None)
                    if v is not None:
                        os.environ[k] = v
                key_source.reset_key_source()


class UnlockTest(unittest.TestCase):
    def test_settings(self):
        self.assertEqual(unlock.split_command('pass show "ooa keys" \'a b\' x;y'), ['pass', 'show', 'ooa keys', 'a b', 'x;y'])
        c = unlock.new_config()
        c['provider'] = 'aws'
        self.assertIn('--key-id', unlock.check(c))
        c['key'] = 'alias/ooa'
        self.assertEqual(unlock.check(c), '')
        c = unlock.new_config()
        c.update(provider='gcp', key='my-key')
        self.assertNotEqual(unlock.check(c), '')
        c['key'] = 'projects/p/locations/global/keyRings/r/cryptoKeys/k'
        self.assertEqual(unlock.check(c), '')
        c = unlock.new_config()
        c.update(provider='azure', vault_name='v')
        self.assertNotEqual(unlock.check(c), '')
        c['provider'] = 'smoke-signals'
        self.assertNotEqual(unlock.check(c), '')
        self.assertEqual(len(unlock.PROVIDERS), 5)
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(unlock.load(d), (None, ''))
            v = unlock.new_config()
            v.update(provider='vault', path='secret/ooa/keys')
            self.assertEqual(unlock.save(d, v), '')
            r, err = unlock.load(d)
            self.assertEqual((r['provider'], r['path'], err), ('vault', 'secret/ooa/keys', ''))
            self.assertEqual(stat.S_IMODE(os.stat(unlock.config_path(d)).st_mode), 0o600)
            # review 12/10 item 14: a settings file (or its folder) others can change is refused, never run
            cfg = unlock.config_path(d)
            os.chmod(cfg, 0o622)
            self.assertIn('refused', unlock.load(d)[1])
            os.chmod(cfg, 0o600)
            os.chmod(d, 0o750)
            self.assertIn('refused', unlock.load(d)[1])
            os.chmod(d, 0o700)
            self.assertEqual(unlock.load(d)[1], '')
            os.rename(cfg, os.path.join(d, 'real.json'))
            os.symlink(os.path.join(d, 'real.json'), cfg)
            self.assertIn('symlink', unlock.load(d)[1])

    def test_wipe_file_zeros_the_same_blocks(self):
        # review 12/10 item 15: the wipe overwrites the file itself; a hard link to it sees the zeros
        with tempfile.TemporaryDirectory() as d:
            f, link = os.path.join(d, 't.tmp'), os.path.join(d, 't.link')
            with open(f, 'wb') as h:
                h.write(b'MADE-UP-PASSWORD-1234')
            os.link(f, link)
            self.assertTrue(unlock.wipe_file(f))
            self.assertFalse(os.path.exists(f))
            with open(link, 'rb') as h:
                self.assertEqual(h.read(), b'\0' * 21)
            self.assertTrue(unlock.wipe_file(os.path.join(d, 'missing')))


class KeysExecTest(unittest.TestCase):
    """review 12/10 item 16: keys exec --stdin hands the keys on standard input, never in an environment."""

    def test_stdin(self):
        import subprocess
        show = ('import json, os, sys; k = json.loads(sys.stdin.readline())["keys"]; '
                'print(len(k["OOA_TEST_EXEC_API_KEY"]), [n for n in os.environ if n.startswith("OOA_TEST_EXEC")], '
                'sys.stdin.read() == "")')
        env = dict(os.environ, OOA_TEST_EXEC_API_KEY='MADE-UP-VALUE', OOA_KEYS_DB='/nonexistent/ooa_test_keys.ehd',
                   PYTHONPATH=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
        p = subprocess.run([sys.executable, '-m', 'ooa.keys', 'exec', '--vars', 'OOA_TEST_EXEC_API_KEY', '--stdin', '--',
                            sys.executable, '-I', '-c', show], env=env, stdin=subprocess.DEVNULL,
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(p.stdout.strip(), '13 [] True', p.stderr)


if __name__ == '__main__':
    unittest.main()
