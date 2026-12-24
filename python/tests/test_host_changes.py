# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Cores and host settings changed while the host runs (12/23/2026, the twins of test_agents.cpp's and test_cli.sh's):
checked edits, draining, resuming, shared settings, cores set / check / host-set / reload-keys."""
import copy
import io
import json
import os
import random
import sys
import threading
import time
import unittest
from contextlib import redirect_stderr, redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scenario import C100, C105, LONG_CALL, OTHER, HostCase, LiveHost, at, base_config, entry, made, opt, und  # noqa: E402
from ooa.agents import cores_cli  # noqa: E402
from ooa.agents.core_manifest import check_core_manifest, limit_changes, manifest_diff, set_setting  # noqa: E402
from ooa.agents.cores import Change, core_add, core_move_removed, core_remove, core_set, core_set_enabled  # noqa: E402
from ooa.agents.host_settings import HostSettings, host_settings_refusal, host_settings_set, read_host_settings  # noqa: E402
from ooa.agents.njson import parse  # noqa: E402
from ooa.keys import key_source  # noqa: E402
from ooa.parity.live_cases import fixtures  # noqa: E402

STC = '"intent": "STC", "qty": 1, "price": '
FILL = '"event": "fill"'
ORDER = '"event": "order"'


class ManifestTest(unittest.TestCase):
    OK = {'underlyings': ['SPY'], 'limits': {'max_daily_loss': '750', 'max_open_contracts': 40}}

    def test_checked(self):
        def with_(k, v):
            j = copy.deepcopy(self.OK)
            self.assertEqual(set_setting(j, k, v), '')
            return check_core_manifest(j)
        self.assertEqual(check_core_manifest(self.OK), '')
        self.assertEqual(with_('flat_by', '15:45'), '')
        self.assertEqual(with_('every_min', 'five'), 'every_min must be a whole number from 1 to 1440, not "five"')
        for k, v in (('every_min', '0'), ('every_min', '2.5'), ('flat_by', '25:00'), ('last_entry', '2pm'), ('enabled', 'yes'), ('underlyings', 'SPY'),
                     ('underlyings', '[]'), ('underlyings', '["spy"]'), ('underlyings', '[5]'), ('windows', '["9-16"]'), ('windows', '["15:00-10:00"]'),
                     ('limits.max_daily_loss', 'lots'), ('limits.max_open_contracts', '-1'), ('limits.max_open_contract', '5'), ('limits', '5'),
                     ('account_type', 'both'), ('exit_style', 'slow'), ('model', '7'), ('model.backend', 'magic'), ('model.timeout', '5'),
                     ('starting_cash', '0'), ('prompt_notes', '[1]'), ('broker', 'x')):
            self.assertTrue(with_(k, v), k + ' ' + v)
        for j in (None, 5, [], {}):
            self.assertTrue(check_core_manifest(j))

    def test_limits(self):
        a, b = self.OK, copy.deepcopy(self.OK)
        b['limits']['max_open_contracts'] = 80
        loosened, silent = limit_changes(a, b)
        self.assertEqual((len(loosened), silent), (1, []))
        del b['limits']['max_daily_loss']
        b['limits']['max_open_contracts'] = 5
        self.assertEqual(limit_changes(a, b)[1], ['limits.max_daily_loss: 750 -> 2000'])
        self.assertEqual(len(manifest_diff(a, b)), 2)


class HostChangesTest(HostCase):
    def test_edits_are_checked(self):
        self.one_entry_core(limits={'max_daily_loss': '750', 'max_open_contracts': 40})
        self.assertEqual(core_add(self.root, 'other', OTHER), '')
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        h.feed(at('2026-12-14T10:00:00', '2.00', '2.10'))
        good = self.manifest()

        def edit(j):
            self.write_core('fx', j)
            ch = h.host.rescan()
            self.assertEqual((len(ch), len(h.host.running()), h.host.rescan()), (1, 2, []))   # said once
            return ch[0]
        c = edit(dict(good, every_min='five'))
        self.assertEqual((c.action, c.detail), ('refused', 'every_min must be a whole number from 1 to 1440, not "five"; it runs on with its settings'))
        self.assertEqual(edit('{ broken').action, 'refused')
        c = edit(dict(good, limits={'max_open_contracts': 40}))
        self.assertEqual(c.action, 'refused')
        self.assertIn('max_daily_loss: 750 -> 2000', c.detail)
        self.assertEqual(edit(dict(good, starting_cash='5')).action, 'refused')
        j = dict(good, take=1, limits={'max_daily_loss': '750', 'max_open_contracts': 60})
        c = edit(j)
        self.assertEqual(c.action, 'updated')
        self.assertIn('LOOSER limits.max_open_contracts: 40 -> 60', c.detail)
        self.assertIn('not a setting: take', c.detail)
        self.assertIn('{"after":60,"before":40,"key":"limits.max_open_contracts"}', open(os.path.join(self.root, 'changes.jsonl')).read())
        h.feed(at('2026-12-14T10:30:00', '1.20', '1.30'))   # the entry of before the edits is still managed
        h.host.stop_all()
        self.assertIn(STC + '1.2', self.journal())
        self.write_core('fx', dict(j, every_min=500))   # edited while no host runs: on record too
        h = LiveHost(self.root, '2026-12-14T11:00:00')
        self.assertEqual(h.actions(), 'fx started, fx updated, other started')
        h.host.stop_all()

    def test_drains_before_it_stops(self):
        def quotes(t, bid, ask):
            return [opt(t, C105, '0.80', '0.90')] + at(t, bid, ask)
        for remove in (False, True):
            self.fresh()
            self.assertEqual(core_add(self.root, 'other', OTHER), '')
            self.one_entry_core(LONG_CALL + ', ' + entry(C105, '"limit": 0.10, ', '[waits] test'), every_min=5)
            h = LiveHost(self.root, '2026-12-14T10:00:00')
            h.host.rescan()
            h.feed(quotes('2026-12-14T10:00:00', '2.00', '2.10'))
            self.assertEqual(self.journal().count(FILL), 1)
            self.assertEqual(core_remove(self.root, 'fx') if remove else core_set_enabled(self.root, 'fx', False), '')
            self.assertEqual(h.actions(), 'fx draining')
            self.assertTrue(json.load(open(os.path.join(self.root, 'host.json')))['cores'][0]['draining'])
            self.assertEqual(self.journal().count('"event": "cancelled"'), 1)   # the waiting entry
            self.assertEqual((h.actions(), len(h.host.running())), ('', 2))
            os.remove(self.bought)   # its agent would enter again
            h.feed(quotes('2026-12-14T10:10:00', '2.00', '2.10'))
            self.assertEqual(self.journal().count(ORDER), 2)   # nothing new
            h.host.snapshot_all()
            held = self.journal()   # the host ends here (a replay's stop would run on to the expiry)
            h.host.stop_all()
            with open(self.path('fx', 'journal.jsonl'), 'w') as f:
                f.write(held)
            if remove:
                self.assertIn('still holds 1 position', core_move_removed(self.root, 'fx')[1])
            h = LiveHost(self.root, '2026-12-14T11:00:00')
            self.assertEqual(h.actions(), 'fx started, fx draining, other started')
            h.feed(quotes('2026-12-14T11:00:00', '2.00', '2.10'))
            self.assertEqual(self.journal().count(ORDER), 2)
            h.feed(quotes('2026-12-14T11:10:00', '1.20', '1.30'))   # its stop
            self.assertIn(STC + '1.2', self.journal())
            self.assertEqual(h.actions(), 'fx stopped, fx removed' if remove else 'fx stopped')
            self.assertEqual((len(h.host.running()), h.actions()), (1, ''))
            h.host.stop_all()

    def test_resume_and_kill_of_a_hot_added_core(self):
        self.assertEqual(core_add(self.root, 'other', OTHER), '')
        self.one_entry_core(every_min=5)
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        h.feed(at('2026-12-14T10:00:00', '2.00', '2.10'))
        core_set_enabled(self.root, 'fx', False)
        self.assertEqual(h.actions(), 'fx draining')
        core_set_enabled(self.root, 'fx', True)
        self.assertEqual(h.actions(), 'fx resumed')
        os.remove(self.bought)
        h.feed(at('2026-12-14T10:10:00', '2.00', '2.10'))
        self.assertEqual(self.journal().count(FILL), 2)
        self.assertEqual(core_add(self.root, 'hot', self.manifest()), '')
        with open(self.path('hot', 'KILL'), 'w') as f:
            f.write('test\n')
        self.assertEqual(h.actions(), 'hot started')
        os.remove(self.bought)
        h.feed(at('2026-12-14T10:11:00', '2.00', '2.10'))
        h.host.stop_all()
        self.assertNotIn(ORDER, self.journal('hot'))
        self.assertIn('skipped: killed', self.text('hot', 'runs.log'))

    def test_added_and_removed_repeatedly(self):
        self.assertEqual(core_add(self.root, 'keep', OTHER), '')
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        for i in range(5):
            self.assertEqual(core_add(self.root, 'temp', dict(OTHER, model={'backend': 'stub', 'style': 'naked'})), '')
            self.assertEqual(h.actions(), 'temp started')
            h.feed([und('2026-12-14T10:%02d:00' % (2 * i), 'XYZ', '100')])
            self.assertEqual(core_remove(self.root, 'temp'), '')
            self.assertEqual(h.actions(), 'temp stopped, temp removed')
            h.feed([und('2026-12-14T10:%02d:00' % (2 * i + 1), 'XYZ', '100')])
        self.assertEqual(h.host.running(), ['keep'])
        h.host.stop_all()
        self.assertEqual(len(os.listdir(os.path.join(self.root, '_removed'))), 5)

    def test_held_names_stay_polled(self):
        self.one_entry_core()
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        h.feed(at('2026-12-14T10:00:00', '2.00', '2.10'))
        self.assertEqual(core_set(self.root, 'fx', [('underlyings', '["ABC"]')], False)[1], '')
        self.assertEqual((h.actions(), h.host.underlyings()), ('fx updated', ['ABC', 'XYZ']))
        h.host.stop_all()

    def test_a_core_for_a_broker_is_not_started(self):
        self.assertEqual(core_add(self.root, 'b', dict(OTHER, broker={'name': 'x'})), '')
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        c = h.host.rescan()
        self.assertEqual((c[0].action, h.host.running()), ('refused', []))
        self.assertIn('this build sends no orders outside the fill simulator', c[0].detail)

    def test_core_set(self):
        self.assertEqual(core_add(self.root, 'c', dict(OTHER, limits={'max_open_contracts': 10})), '')
        before = self.text('c', 'core.json')
        for kv, loose in (([('every_min', '5'), ('limits.max_open_contracts', 'x')], True), ([('every_mins', '5')], False),
                          ([('limits.max_open_contracts', 'null')], True), ([('limits.max_open_contracts', '20')], False)):
            done, err = core_set(self.root, 'c', kv, loose)
            self.assertTrue(done is None and err)
        self.assertIn('--allow-looser', err)
        self.assertEqual(self.text('c', 'core.json'), before)
        done, err = core_set(self.root, 'c', [('limits.max_open_contracts', '20'), ('flat_by', '15:45')], True)
        self.assertEqual((len(done), self.manifest('c')['limits']['max_open_contracts']), (2, 20))

    def test_shared_settings_change_with_an_open_position(self):
        self.one_entry_core()
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        h.feed(at('2026-12-14T10:00:00', '2.00', '2.10'))
        h.host.set_shared(base_config(60), 'new instructions')
        self.assertEqual(h.actions(), '')   # no restart, no change of the core itself
        h.feed([made(opt('2026-12-14T10:10:00', C100, '1.00', '1.10'), '2026-12-14T10:05:00'), und('2026-12-14T10:10:00', 'XYZ', '95')])
        self.assertNotIn('"intent": "STC"', self.journal())
        h.feed(at('2026-12-14T10:10:15', '1.20', '1.30'))
        self.assertIn(STC + '1.2', self.journal())
        h.host.log(Change('(host)', 'updated', 'test', [{'key': 'poll_seconds', 'before': 15, 'after': 20}]))
        h.host.stop_all()
        self.assertIn('poll_seconds', open(os.path.join(self.root, 'changes.jsonl')).read())

    def test_removed_during_an_outage(self):
        self.assertEqual(core_add(self.root, 'other', OTHER), '')
        self.one_entry_core(flat_by='15:45')
        h = LiveHost(self.root, '2026-12-14T10:00:00', 60)
        h.host.rescan()
        h.feed(at('2026-12-14T10:00:00', '2.00', '2.10'))
        core_remove(self.root, 'fx')
        self.assertEqual(h.actions(), 'fx draining')
        h.feed([und('2026-12-14T15:46:00', 'XYZ', '90')])   # only the stock answers: the exit is sent and waits
        self.assertEqual((h.actions(), len(h.host.running())), ('', 2))
        self.assertNotIn(STC, self.journal())
        h.feed(at('2026-12-14T15:46:30', '1.80', '1.90'))
        self.assertIn(STC + '1.8', self.journal())
        self.assertEqual(h.actions(), 'fx stopped, fx removed')
        h.host.stop_all()

    def test_a_busy_core_does_not_hold_the_others_up(self):
        self.one_entry_core()
        self.assertEqual(core_add(self.root, 'other', OTHER), '')
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        self.write_core('fx', dict(self.manifest(), every_min=7))
        core_set_enabled(self.root, 'other', False)
        held, done = threading.Event(), threading.Event()

        def busy():   # a model run holds the session
            with h.host.running_['fx'].session.mutex:
                held.set()
                done.wait(30)
        t = threading.Thread(target=busy)
        t.start()
        held.wait(30)
        self.assertEqual(h.actions(), 'other stopped')
        done.set()
        t.join()
        self.assertEqual(h.actions(), 'fx updated')
        h.host.stop_all()


class HostSettingsTest(HostCase):
    def test_checked_whole(self):
        start = HostSettings()
        h, why = read_host_settings({'poll_seconds': 20, 'feed': 'indicative', 'comment': 'x'}, start)
        self.assertEqual((why, h.poll_seconds, h.feed, h.max_quote_age_sec), ('', 20, 'indicative', 60))
        self.assertTrue(read_host_settings({'poll_seconds': 'fast'}, start)[1].startswith('poll_seconds must be'))
        for t in ('{"poll_seconds": 0}', '{"poll_seconds": 1e99}', '{"poll_seconds": 15.5}', '{"poll_secs": 20}', '{"feed": "sip"}', '{"strike_pct": 1}',
                  '{"poll_seconds": 20, "strike_pct": -4}', '{"max_quote_age_sec": 20}', '{"fees": "/no/such/file"}', '{"prompt": 5}', '[1]', '{broken'):
            got, why = read_host_settings(parse(t), start)
            self.assertTrue(got is None and why, t)
        tight, loose = HostSettings(max_quote_age_sec=40), HostSettings()
        self.assertTrue(host_settings_refusal(tight, loose, {}))
        self.assertFalse(host_settings_refusal(tight, loose, {'max_quote_age_sec': 60}))
        self.assertFalse(host_settings_refusal(loose, tight, {'max_quote_age_sec': 40}))

    def test_host_set(self):
        os.makedirs(self.root)
        p = os.path.join(self.root, 'host_settings.json')
        self.assertEqual(len(host_settings_set(self.root, [('poll_seconds', '20'), ('feed', 'indicative')], False)[0]), 2)
        before = open(p).read()
        for kv in (('poll_seconds', '0'), ('no_such', '1'), ('max_quote_age_sec', '0')):
            done, err = host_settings_set(self.root, [kv], False)
            self.assertIsNone(done)
        self.assertIn('--allow-looser', err)
        self.assertEqual(open(p).read(), before)
        self.assertEqual(host_settings_set(self.root, [('max_quote_age_sec', '90')], True)[1], '')
        self.assertEqual(host_settings_set(self.root, [('poll_seconds', 'null')], False)[1], '')
        self.assertNotIn('poll_seconds', json.load(open(p)))

    def cli(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = cores_cli.main(list(args) + ['--root', self.root])
        return rc, out.getvalue() + err.getvalue()

    def test_cli(self):
        self.assertEqual(core_add(self.root, 'c', dict(OTHER, limits={'max_open_contracts': 10})), '')
        self.assertEqual(self.cli('set', 'c', 'every_min=five')[0], 1)
        rc, out = self.cli('set', 'c', 'every_min=5')
        self.assertEqual(rc, 0)
        self.assertIn('c every_min: 30 -> 5', out)
        self.assertEqual(self.cli('check'), (0, 'c: ok\n'))
        bad = os.path.join(self.dir, 'bad.json')
        with open(bad, 'w') as f:
            f.write('{"underlyings": []}')
        self.assertEqual(self.cli('check', '--file', bad)[0], 1)
        self.assertIn('"max_quote_age_sec": 60', self.cli('host-show')[1])
        self.assertEqual(self.cli('host-set', 'fees=/no/such/file')[0], 1)
        self.assertEqual(self.cli('reload-keys')[0], 1)   # no host runs

    def test_a_live_host_takes_settings_and_keys(self):
        """The settings file, a wrong one, and new keys while a host polls a fake Alpaca; no value in any log."""
        fx = os.path.join(self.dir, 'fx')
        fixtures(random.Random(4), fx, ['SPY'], {'SPY': 600.5}, '')
        self.assertEqual(core_add(self.root, 'a', {'model': {'backend': 'stub'}, 'underlyings': ['SPY']}), '')
        saved = {k: os.environ.get(k) for k in ('APCA_API_KEY_ID', 'APCA_API_SECRET_KEY', 'OOA_KEYS_REFRESH')}
        os.environ.update(APCA_API_KEY_ID='made-up-old', APCA_API_SECRET_KEY='made-up-secret')
        key_source.reset_key_source()
        seen, out, log = [], io.StringIO(), os.path.join(self.root, 'host.log')

        def get(url, headers):
            k = dict(headers).get('APCA-API-KEY-ID', '')
            seen.append(k)
            if k == 'made-up-bad':
                return 403, '{}', ''
            path = url.split('alpaca.markets')[1]
            f = 'stock_SPY' if '/snapshot' in path and '/v2/stocks/' in path else 'opt_SPY_' + (url.split('&page_token=') + ['first'])[1]
            p = os.path.join(fx, f + '.json')
            return (200, open(p).read(), '') if os.path.exists(p) else (404, '{}', '')

        def wait(what):
            end = time.monotonic() + 30
            while what not in (open(log).read() if os.path.exists(log) else ''):
                self.assertLess(time.monotonic(), end, what)
                time.sleep(0.05)

        def host():
            with redirect_stdout(out):
                cores_cli.cores_host({'polls': '40', 'poll-seconds': '1', 'rescan-sec': '1', 'osa-data': os.path.join(self.dir, 'osa'), 'db-min-free-gb': '0'},
                                     self.root, http_get=get)
        t = threading.Thread(target=host, daemon=True)
        t.start()
        try:
            wait('a started')
            self.assertEqual(host_settings_set(self.root, [('snapshot_sec', '120')], False)[1], '')
            wait('(host) updated: snapshot_sec 300 -> 120')
            with open(os.path.join(self.root, 'host_settings.json'), 'w') as f:
                f.write('{"snapshot_sec": "often"}')
            wait('(host) refused: host_settings.json: snapshot_sec must be')
            prog = os.path.join(self.dir, 'refresh.sh')   # a node whose keys come from a loader

            def loader(key_id):
                with open(prog, 'w') as f:
                    f.write('#!/bin/sh\n[ "$1" = APCA_API_KEY_ID ] && echo %s || echo made-up-secret2\n' % key_id)
                os.chmod(prog, 0o700)
            loader('made-up-bad')
            os.environ['OOA_KEYS_REFRESH'] = prog
            open(os.path.join(self.root, 'RELOAD_KEYS'), 'w').close()
            wait('the new Alpaca key is not used, the old one stays: Alpaca answered HTTP 403')
            loader('made-up-new')
            open(os.path.join(self.root, 'RELOAD_KEYS'), 'w').close()
            wait('a new Alpaca key works and is used from the next poll')
            n, end = len(seen), time.monotonic() + 10
            while len(seen) < n + 6 and time.monotonic() < end:
                time.sleep(0.05)
            self.assertEqual(seen[-1], 'made-up-new')
        finally:
            t.join(90)
            key_source.reset_key_source()
            for k, v in saved.items():
                os.environ.pop(k, None) if v is None else os.environ.__setitem__(k, v)
        self.assertFalse(t.is_alive())
        for text in (out.getvalue(), open(log).read(), open(os.path.join(self.root, 'changes.jsonl')).read()):
            self.assertNotIn('made-up', text)


if __name__ == '__main__':
    unittest.main()
