# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.agents.cores, cores_cli and site_export (the cores parity gate compares the registry commands, host replays
and exports with ooa_prod's; these pin the behaviour)."""
import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.agents import cores_cli  # noqa: E402
from ooa.agents.cores import (core_add, core_promote, core_remove, core_set_enabled, list_cores, production_core,  # noqa: E402
                              valid_core_name)
from ooa.agents.site_export import admin_export, round_trips, site_export, site_export_ai, write_site_export  # noqa: E402

STUB = {'model': {'backend': 'stub', 'style': 'directional'}, 'underlyings': ['SYN'],
        'limits': {'min_open_interest': 0, 'min_volume': 0, 'max_margin_pct': 90}}


def cli(*args):
    out = io.StringIO()
    with redirect_stdout(out):
        rc = cores_cli.main(list(args))
    return rc, out.getvalue()


class RegistryTest(unittest.TestCase):
    def test_add_promote_remove(self):
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertTrue(valid_core_name('claude_code_ai'))
            self.assertFalse(valid_core_name('_x') or valid_core_name('a b') or valid_core_name(''))
            self.assertEqual(core_add(root, 'a', dict(STUB)), '')
            self.assertEqual(production_core(root), 'a')          # the first core is production
            self.assertEqual(core_add(root, 'b', dict(STUB)), '')
            self.assertEqual(core_add(root, 'b', dict(STUB)), 'core b already exists')
            self.assertEqual(core_add(root, 'c', {'model': {}}), 'core.json has no underlyings')
            self.assertEqual(core_set_enabled(root, 'b', False), '')
            self.assertFalse([c for c in list_cores(root) if c.name == 'b'][0].enabled)
            self.assertIn('production core', core_remove(root, 'a'))
            self.assertEqual(core_promote(root, 'b'), '')
            self.assertEqual(production_core(root), 'b')
            self.assertEqual(core_remove(root, 'a'), '')
            rc, out = cli('remove', 'a', '--root', root)    # already marked: the CLI moves it
            self.assertEqual(json.load(open(os.path.join(root, 'b', 'core.json')))['enabled'], False)

    def test_cli_list_and_host_replay(self):
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertEqual(core_add(root, 'a', dict(STUB)), '')
            rc, out = cli('list', '--root', root)
            self.assertEqual(rc, 0)
            self.assertIn('production', out)
            self.assertIn('host: not running', out)
            rc, out = cli('host', '--root', root, '--data', 'synthetic:3', '--days', '2', '--rescan-sec', '1000')
            self.assertEqual(rc, 0)
            self.assertIn('a started: new account', out)
            self.assertTrue(os.path.getsize(os.path.join(root, 'a', 'journal.jsonl')) > 0)
            rc, out = cli('host', '--root', root, '--data', 'synthetic:4', '--days', '2', '--rescan-sec', '1000')
            self.assertIn('a started: resumed from its journal', out)
            self.assertEqual(json.load(open(os.path.join(root, 'host.json')))['state'], 'stopped')
            s = site_export(root)
            self.assertEqual(s['production']['name'], 'Rules Trader')
            self.assertEqual(s['production']['model_kind'], 'rules')
            self.assertNotIn('context_file', json.dumps(s))
            a = admin_export(root, d)
            self.assertEqual([c['name'] for c in a['cores']], ['a'])
            self.assertFalse(a['manager']['paused'])
            self.assertNotIn('context_file', json.dumps(a['cores'][0]['decisions']))

    def test_site_export_never_names_ai_models(self):
        """No AI model or vendor is named on the public site (owner 12/08/2026)."""
        def win(**kw):
            d = {'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 20}
            d.update(kw)
            return d
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertEqual(core_add(root, 'claude_code_ai', win(model={'backend': 'claude_code', 'model': 'claude-sonnet-5-5'},
                                                                   description='Claude AI options trader')), '')
            self.assertEqual(core_add(root, 'gemini_ai_trader', win(model={'backend': 'api', 'model': 'gemini-3-pro'})), '')
            self.assertEqual(core_add(root, 'personal_rules', win(model={'backend': 'rules', 'style': 'personal'})), '')
            with open(os.path.join(root, 'host.json'), 'w') as f:
                json.dump({'state': 'running', 'time': 't', 'cores': [{'name': n} for n in ('claude_code_ai', 'gemini_ai_trader', 'personal_rules')]}, f)
            with open(os.path.join(root, 'claude_code_ai', 'decisions.jsonl'), 'w') as f:
                f.write(json.dumps({'run': 1, 'time': 't', 'ok': True, 'entries': [],
                                    'plan_reason': 'Claude (claude-sonnet-5-5) via claude_code: buy a call; Gemini agrees'}) + '\n')
            banned = ('claude', 'gemini', 'anthropic', 'sonnet', 'openai', 'gpt')
            self.assertEqual(core_promote(root, 'claude_code_ai'), '')
            ai = site_export(root)
            self.assertFalse([w for w in banned if w in json.dumps(ai).lower()])
            self.assertEqual(ai['production']['name'], 'AI Trader')
            self.assertEqual(ai['production']['model_kind'], 'ai')
            self.assertTrue(ai['production']['running'])
            self.assertEqual(ai['host']['running'], ['AI Trader'])
            self.assertIn('buy a call', ai['runs'][0]['plan_reason'])
            self.assertEqual(core_promote(root, 'personal_rules'), '')
            rules = site_export(root)
            self.assertFalse([w for w in banned if w in json.dumps(rules).lower()])
            self.assertEqual(rules['production']['name'], 'Rules Trader')    # no code name yet
            self.assertNotIn('style', rules['production'])
            self.assertNotIn('personal', json.dumps(rules))
            self.assertEqual(rules['production']['model_kind'], 'rules')
            self.assertEqual(rules['host']['running'], ['Rules Trader'])
            self.assertEqual(rules['candidate_cores'], 2)

    def test_site_export_publishes_code_name_not_owner(self):
        """A rules core is published under its code name, never its core name, style or owner (owner 12/08/2026)."""
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertEqual(core_add(root, 'jdoe_rules', {
                'model': {'backend': 'rules', 'style': 'jdoe'}, 'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 5,
                'description': 'jdoe fixed rules core', 'public_name': 'Falcon', 'public_description': "Fixed rules: jdoe's trend entries",
                'owner': {'name': 'Jane Doe', 'email': 'jane.doe@example.com', 'phone': '555-0100'}}), '')
            with open(os.path.join(root, 'jdoe_rules', 'journal.jsonl'), 'w') as f:
                f.write(json.dumps({'time': '2026-12-08T10:00:00', 'event': 'fill', 'order_id': 1, 'symbol': 'XYZ261218C00100000',
                                    'intent': 'BTO', 'qty': 1, 'price': 2.5, 'fee': 0.65,
                                    'decision': {'method': 'long call', 'reason': "jdoe rules: Jane's trend turn"}}) + '\n')
            x = site_export(root)
            t = json.dumps(x).lower()
            self.assertEqual(x['production']['name'], 'Falcon')
            self.assertEqual(x['public_names'], 1)
            for w in ('jdoe', 'jane', 'doe', 'example.com', '555-0100'):
                self.assertNotIn(w, t)
            self.assertNotIn('trend entries', t)   # its rules are private too (12/24/2026)
            self.assertNotIn('trend turn', t)

    def test_site_export_keeps_a_rules_cores_reasons_private(self):
        """No description of its own and no trade, run or exit reason of a rules core in the export, while its results
        stay whole; an AI core's reasons are still published (12/24/2026)."""
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertEqual(core_add(root, 'a_rules', {
                'model': {'backend': 'rules', 'style': 'x'}, 'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 5,
                'public_name': 'tshark', 'description': 'SECRET-A own text', 'public_description': 'SECRET-B own rule'}), '')
            self.assertEqual(core_add(root, 'an_ai', {
                'model': {'backend': 'command', 'model': 'm'}, 'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 20,
                'public_ai': True}), '')

            def fill(hour, id, intent, price, decision, **kw):
                return dict({'time': '2026-12-07T%d:00:00' % hour, 'event': 'fill', 'order_id': id, 'symbol': 'XYZ261218C00100000',
                             'intent': intent, 'qty': 1, 'price': price, 'fee': 0.65, 'decision': decision}, **kw)
            rows = [fill(10, 1, 'BTO', 2.5, {'run': 1, 'method': 'calls', 'reason': 'SECRET-C stop tier'}),
                    fill(11, 2, 'STC', 3.0, {'entry_order': 1, 'exit': 'plan exit: SECRET-D trend turned'}, realized=50),
                    fill(12, 3, 'BTO', 2.5, {'reason': 'SECRET-C alone'}),
                    fill(13, 4, 'STC', 2.0, {'entry_order': 3, 'exit': 'stop loss'}, realized=-50)]
            for c in ('a_rules', 'an_ai'):
                with open(os.path.join(root, c, 'journal.jsonl'), 'w') as f:
                    f.write(''.join(json.dumps(r) + '\n' for r in rows))
                with open(os.path.join(root, c, 'decisions.jsonl'), 'w') as f:
                    f.write(json.dumps({'run': 1, 'time': '2026-12-07T10:00:00', 'ok': True, 'plan_reason': 'SECRET-E calls wait',
                                        'entries': [{'status': 'placed'}]}) + '\n')
            self.assertEqual(core_promote(root, 'a_rules'), '')
            x = site_export(root)
            t = json.dumps(x)
            for w in ('SECRET', '"reason"', 'plan_reason'):
                self.assertNotIn(w, t)
            self.assertEqual(x['production']['name'], 'tshark')
            self.assertEqual(x['production']['description'], 'Fixed rules options trader: no AI, the same rules every run')
            self.assertEqual(len(x['trades']), 4)                       # newest first
            self.assertEqual(x['trades'][3]['decision']['method'], 'calls')
            self.assertNotIn('decision', x['trades'][1])                # nothing public is left of it
            self.assertEqual(x['runs'][0]['entries'], 1)
            rt = x['validation']['round_trips']
            self.assertEqual([r['closed_reasons'] for r in rt], [['plan exit'], ['stop loss']])
            self.assertEqual((rt[0]['method'], rt[0]['net']), ('calls', 48.7))
            ai = json.dumps(site_export_ai(root))                       # the AI trader's reasons stay public
            for w in ('SECRET-C', 'SECRET-D', 'SECRET-E'):
                self.assertIn(w, ai)
            self.assertNotIn('SECRET-A', ai)

    def test_site_export_ai_trader_beside_production(self):
        """One public AI trader beside the rules production core, as "AI Trader" (owner 12/08/2026)."""
        def win(**kw):
            d = {'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 20}
            d.update(kw)
            return d
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertEqual(core_add(root, 'personal_rules', win(model={'backend': 'rules', 'style': 'personal'}, public_name='tshark')), '')
            self.assertEqual(core_add(root, 'claude_code_ai', win(model={'backend': 'claude_code', 'model': 'claude-sonnet-5-5'})), '')
            self.assertEqual(core_add(root, 'gemini_ai_trader', win(model={'backend': 'command', 'model': 'gemini-3'})), '')
            self.assertIsNone(site_export_ai(root)['production'])
            cj = os.path.join(root, 'claude_code_ai', 'core.json')
            m = json.load(open(cj))
            m['public_ai'] = True
            with open(cj, 'w') as f:
                json.dump(m, f)
            with open(os.path.join(root, 'claude_code_ai', 'decisions.jsonl'), 'w') as f:
                f.write(json.dumps({'run': 1, 'time': 't', 'ok': True, 'plan_reason': 'Claude: buy a call', 'entries': []}) + '\n')
            ai = site_export_ai(root)
            t = json.dumps(ai).lower()
            self.assertEqual(ai['production']['name'], 'AI Trader')
            self.assertEqual(ai['core_role'], 'ai')
            self.assertEqual(len(ai['runs']), 1)
            for w in ('claude', 'gemini', 'sonnet', 'personal'):
                self.assertNotIn(w, t)
            self.assertEqual(site_export(root)['production']['name'], 'tshark')
            self.assertEqual(write_site_export(root, os.path.join(d, 'web')), '')
            self.assertTrue(os.path.isfile(os.path.join(d, 'web', 'ooa_site_ai.json')))
            m = json.load(open(cj))
            m['public_name'] = 'mako'
            with open(cj, 'w') as f:
                json.dump(m, f)
            named = site_export_ai(root)
            self.assertEqual(named['production']['name'], 'mako')
            self.assertNotIn('claude', json.dumps(named).lower())
            self.assertEqual(core_promote(root, 'gemini_ai_trader'), '')
            self.assertIsNone(site_export_ai(root)['production'])
            self.assertEqual(site_export(root)['production']['name'], 'AI Trader')

    def test_snapshot_all(self):
        from ooa.agents.cores import CoreHost
        from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all
        from ooa.trading import SessionConfig
        from ooa.trading.recovery import recover_journal
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, 'cores')
            self.assertEqual(core_add(root, 'a', dict(STUB)), '')
            recs = read_all(SyntheticSource(SyntheticConfig(seed=5, days=1)))
            host = CoreHost(root, SessionConfig(), 'prompt', lambda: recs[0].ts)
            host.rescan()
            for r in recs[:200]:
                host.feed(r)
            j = os.path.join(root, 'a', 'journal.jsonl')
            self.assertEqual(host.snapshot_all(), 0)
            host.stop_all()
            self.assertGreaterEqual(open(j).read().count('"event": "snapshot"'), 2)
            rec, err = recover_journal(j)
            self.assertTrue(rec.ok(), rec.mismatches)

    def test_round_trips(self):
        with tempfile.TemporaryDirectory() as d:
            j = os.path.join(d, 'journal.jsonl')
            rows = [{'event': 'fill', 'order_id': 1, 'time': 't1', 'symbol': 'SPY261218C00600000', 'intent': 'BTO', 'qty': 1,
                     'price': 2.5, 'fee': 0.65, 'decision': {'method': 'long call', 'reason': 'r'}},
                    {'event': 'fill', 'order_id': 2, 'time': 't2', 'symbol': 'SPY261218C00600000', 'intent': 'STC', 'qty': 1,
                     'price': 3.0, 'fee': 0.65, 'realized': 50, 'decision': {'entry_order': '1', 'exit': 'take profit'}},
                    {'event': 'fill', 'order_id': 3, 'time': 't3', 'symbol': 'QQQ261218P00500000', 'intent': 'BTO', 'qty': 1,
                     'price': 1.0, 'fee': 0.65}]
            open(j, 'w').write('\n'.join(json.dumps(r) for r in rows) + '\n')
            trips, n_open = round_trips(j)
            self.assertEqual(n_open, 1)
            self.assertEqual(len(trips), 1)
            t = trips[0]
            self.assertEqual((t['underlying'], t['net'], t['result'], t['closed_reasons']), ('SPY', 48.7, 'win', ['take profit']))


if __name__ == '__main__':
    unittest.main()
