# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The production changes of 12/14 to 12/23/2026 in a trading core (the twins of test_agents.cpp's): the loss fixes, quotes
that are too old, decisions on a complete poll, the expiry close, restarts, the premium budget and the far chain."""
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scenario import (C100, C105, LONG_CALL, P90, P95, HostCase, LiveHost, at, base_config, entry, made, opt, und, usd)  # noqa: E402
from ooa.agents.ai_trader import parse_hhmm, trader_config_from_json  # noqa: E402
from ooa.core.calendar import early_close_day, market_close_minute  # noqa: E402
from ooa.core.event_queue import POLL_COMPLETE, POLL_MORE  # noqa: E402
from ooa.core.occ import Date, parse_occ  # noqa: E402
from ooa.trading.orders import FillConfig, Intent, Order, OrderLeg, combo_payoff_range, simulate_combo  # noqa: E402
from ooa.trading.recovery import recover_journal_text  # noqa: E402

STC = '"intent": "STC", "qty": 1, "price": '
FILL = '"event": "fill"'
FAR_PUT = 'XYZ270618P00080000'
FAR_BUY = entry(FAR_PUT, '"take_profit_pct": 40, "stop_loss_pct": 100, ', '[far] test')


def far_at(t, bid, ask):
    return [opt(t, FAR_PUT, bid, ask), und(t, 'XYZ', '100')]


class SettingsTest(unittest.TestCase):
    def test_parse_and_legacy(self):
        c = trader_config_from_json({'name': 'x'})
        self.assertEqual((c.last_entry_min, c.flat_by_min, c.tp_sl_basis, c.combo_width_cap, c.exit_style, c.credit_stop_max_ratio,
                          len(c.prompt_notes), c.chain_expiries), (-1, -1, 'paid', False, 'market', 0.0, 0, 3))
        c = trader_config_from_json({'last_entry': '14:30', 'flat_by': '15:45', 'tp_sl_basis': 'mid', 'combo_width_cap': True, 'exit_style': 'mid_walk',
                                     'exit_walk_steps': 4, 'exit_walk_sec': 15, 'credit_stop_max_ratio': 1.0, 'prompt_notes': 'prefer verticals',
                                     'chain_expiries': 12})
        self.assertEqual((c.last_entry_min, c.flat_by_min, c.tp_sl_basis, c.combo_width_cap, c.exit_style, c.exit_walk_steps, c.exit_walk_sec,
                          c.credit_stop_max_ratio, len(c.prompt_notes), c.chain_expiries), (870, 945, 'mid', True, 'mid_walk', 4, 15, 1.0, 1, 12))
        c = trader_config_from_json({'last_entry': '', 'flat_by': '25:00', 'tp_sl_basis': 'x', 'exit_style': 'market'})
        self.assertEqual((c.last_entry_min, c.flat_by_min, c.tp_sl_basis), (-1, -1, 'paid'))
        self.assertEqual((parse_hhmm('9:45'), parse_hhmm('14:30x')), (585, -1))

    def test_early_closes(self):
        self.assertTrue(early_close_day(Date(2026, 11, 27)) and early_close_day(Date(2026, 12, 24)) and early_close_day(Date(2027, 11, 26)))
        self.assertFalse(early_close_day(Date(2026, 12, 23)) or early_close_day(Date(2027, 12, 24)))
        self.assertEqual((market_close_minute(Date(2026, 12, 24)), market_close_minute(Date(2026, 12, 18))), (780, 960))

    def test_combo_payoff_cap(self):
        def mk(*legs):
            ls = [OrderLeg(parse_occ(s)[0], i, 1) for s, i in legs]
            return Order(contract=ls[0].contract, quantity=1, legs=ls)

        def q(s, b, a):
            return opt('2026-12-14T10:00:00', s, b, a).quote()
        back, wide = mk((C100, Intent.BTC), (C105, Intent.STC)), [q(C100, '6.00', '7.00'), q(C105, '1.00', '1.20')]
        f, cap = FillConfig(), FillConfig(combo_payoff_cap=True)
        self.assertEqual(simulate_combo(back, wide, f).net, usd('6.00'))
        cf = simulate_combo(back, wide, cap)
        self.assertEqual((cf.net, list(cf.leg_prices)), (usd('5.00'), [usd('7.00'), usd('2.00')]))
        sell, cross = mk((C100, Intent.STC), (C105, Intent.BTC)), [q(C100, '1.00', '1.10'), q(C105, '1.40', '1.50')]
        self.assertEqual((simulate_combo(sell, cross, cap).net, simulate_combo(sell, cross, f).net), (0, usd('0.50')))
        self.assertEqual(simulate_combo(back, [q(C100, '2.00', '2.10'), q(C105, '0.80', '0.90')], cap).net, usd('1.30'))
        self.assertIsNone(combo_payoff_range(mk((C100, Intent.BTO), (P95, Intent.STO))))
        self.assertEqual(combo_payoff_range(mk((C100, Intent.BTO), (C105, Intent.STO), (P95, Intent.BTO), (P90, Intent.STO))), (0, usd('5.00')))


class LossFixTest(HostCase):
    def test_flat_by_and_last_entry(self):
        recs = [r for a in (('10:00', '2.00', '2.10'), ('15:44', '2.20', '2.30'), ('15:46', '2.20', '2.30')) for r in at('2026-12-14T%s:00' % a[0], *a[1:])]
        self.one_entry_core()
        self.assertNotIn('"intent": "STC"', self.run_core(recs)[1])   # legacy: held overnight
        self.fresh()
        self.one_entry_core(flat_by='15:45')
        dec, j = self.run_core(recs)
        self.assertEqual(dec.count('"exit":"flat by 15:45","exit_order"'), 1)
        self.assertIn(STC + '2.2', j)
        self.fresh()
        self.one_entry_core(last_entry='09:45')
        dec, j = self.run_core(recs)
        self.assertIn('no new entries from 09:45 (last_entry)', dec)
        self.assertNotIn(FILL, j)

    def test_basis_mid(self):
        recs = at('2026-12-14T10:00:00', '2.00', '2.10') + at('2026-12-14T10:30:00', '1.40', '1.50') + at('2026-12-14T11:00:00', '1.35', '1.45')
        self.one_entry_core()
        dec, j = self.run_core(recs)
        self.assertIn(STC + '1.4', j)
        self.assertIn('"entry_mid":2.05', dec)
        self.fresh()
        self.one_entry_core(tp_sl_basis='mid')
        j = self.run_core(recs)[1]
        self.assertIn(STC + '1.35', j)
        self.assertEqual(j.count('"intent": "STC"'), 2)

    def test_credit_stop_ratio(self):
        e = ('{"legs": [{"symbol": "%s", "intent": "STO", "ratio": 1}, {"symbol": "%s", "intent": "BTO", "ratio": 1}], "qty": 1, '
             '"take_profit_pct": 50, "stop_loss_pct": 200, "reason": "[credit] test"}' % (C100, C105))
        for ratio in (0, 1):
            recs = []
            for t, b, a in (('2026-12-14T10:00:00', '2.00', '2.10'), ('2026-12-14T10:30:00', '2.50', '2.60')):
                recs += [opt(t, C100, b, a), opt(t, C105, '0.80', '0.90'), und(t, 'XYZ', '100')]
            self.fresh()
            self.one_entry_core(e, **({'credit_stop_max_ratio': 1.0} if ratio else {}))
            self.assertEqual(self.run_core(recs)[0].count('"exit":"stop loss"'), ratio)

    def test_mid_walk(self):
        start = [('2026-12-14T10:00:00', '2.00', '2.10'), ('2026-12-14T10:30:00', '1.20', '1.40')]
        walk = {'exit_style': 'mid_walk', 'exit_walk_steps': 2, 'exit_walk_sec': 20}
        self.one_entry_core(**walk)
        dec, j = self.run_core([r for a in start for r in at(*a)] + [und('2026-12-14T10:30:' + s, 'XYZ', '100') for s in ('10', '25', '50')])
        self.assertIn('"limit":1.3,', dec)
        self.assertIn('"limit":1.25,', dec)
        self.assertEqual((j.count('"event": "cancelled"'), j.count(FILL)), (2, 2))
        self.assertIn(STC + '1.2,', j)
        self.fresh()
        self.one_entry_core(**walk)
        j = self.run_core([r for a in start for r in at(*a)] + at('2026-12-14T10:30:10', '1.30', '1.40'))[1]
        self.assertIn(STC + '1.3,', j)
        self.assertNotIn('"event": "cancelled"', j)

    def test_prompt_notes(self):
        self.one_entry_core(prompt_notes=['Prefer directional verticals.'])
        self.run_core(at('2026-12-14T10:00:00', '2.00', '2.10'))
        p = open(os.path.join(self.dir, 'prompt_seen.md')).read()
        self.assertIn("## This core's guidance", p)
        self.assertIn('- Prefer directional verticals.', p)


class StaleQuoteTest(HostCase):
    def test_no_entry_on_a_stale_quote(self):
        self.one_entry_core()
        dec, j = self.run_core([made(opt('2026-12-14T10:05:45', C100, '2.00', '2.10'), '2026-12-14T10:00:00'), und('2026-12-14T10:05:45', 'XYZ', '100')], 60)
        self.assertIn('stale quote %s 345s' % C100, dec)
        self.assertNotIn('"event": "order"', j)
        q = self.context()['underlyings'][0]['chain'][0]
        self.assertEqual((q['stale'], q['quote_age_sec']), (True, 345))

    def test_the_stop_waits(self):
        self.one_entry_core()
        recs = at('2026-12-14T10:00:00', '2.00', '2.10')
        for t in ('2026-12-14T10:10:00', '2026-12-14T10:10:15'):
            recs += [made(opt(t, C100, '1.00', '1.10'), '2026-12-14T10:05:00'), und(t, 'XYZ', '95')]
        dec, j = self.run_core(recs + at('2026-12-14T10:10:30', '1.20', '1.30'), 60)
        self.assertEqual([dec.count(x) for x in ('"state":"waiting"', '"state":"resumed"', '"exit":"stop loss"')], [1, 1, 1])
        self.assertIn(STC + '1.2', j)

    def test_a_forced_exit_waits(self):
        self.one_entry_core(flat_by='15:45')
        dec, j = self.run_core(at('2026-12-14T10:00:00', '2.00', '2.10') + [und('2026-12-14T15:46:00', 'XYZ', '100'), und('2026-12-14T15:46:15', 'XYZ', '100')] +
                               at('2026-12-14T15:46:30', '2.20', '2.30'), 60)
        self.assertEqual((dec.count('"exit":"flat by 15:45"'), j.count('"event": "quote_stale"')), (1, 1))
        self.assertIn(STC + '2.2', j)

    def test_decides_on_the_complete_poll(self):
        def poll(t, bid, ask):
            a, z = und(t, 'XYZ', '100'), und(t, 'OTHER', '50')   # the closing record may be another core's name
            a.poll, z.poll = POLL_MORE, POLL_COMPLETE
            return [a, opt(t, C100, bid, ask), z]
        self.one_entry_core(windows=['10:01-16:00'])
        j = self.run_core(poll('2026-12-14T10:00:45', '2.00', '2.10') + poll('2026-12-14T10:01:00', '3.00', '3.10'), 60)[1]
        self.assertEqual(self.context()['underlyings'][0]['chain'][0]['bid'], 3.0)
        self.assertIn('"intent": "BTO", "qty": 1, "price": 3.1', j)
        self.assertEqual(self.text('fx', 'runs.log').count(' run 1 '), 1)


class ExitTest(HostCase):
    def test_no_same_day_expiry_after_the_expiry_close(self):
        def status(t, occ):
            self.fresh()
            self.one_entry_core(entry(occ))
            e = json.loads(self.run_core([opt(t, occ, '1.00', '1.10'), und(t, 'XYZ', '100')])[0].split('\n')[0])['entries'][0]
            return e.get('status', '') + '|' + e.get('why', '')
        self.assertEqual(status('2026-12-18T15:29:00', C100), 'filled|')
        self.assertEqual(status('2026-12-18T15:31:00', C100), 'refused|%s expires today, after the expiry close time (15:30)' % C100)
        self.assertEqual(status('2026-12-18T15:31:00', 'XYZ261221C00100000'), 'filled|')
        early = 'XYZ261224C00100000'   # Christmas Eve closes at 1:00 PM
        self.assertEqual(status('2026-12-24T12:29:00', early), 'filled|')
        self.assertEqual(status('2026-12-24T12:31:00', early), 'refused|%s expires today, after the expiry close time (12:30)' % early)

    def test_waiting_entry_is_cancelled_at_the_close_time(self):
        def run(occ, after, **kw):
            self.fresh()
            self.one_entry_core(entry(occ, '"limit": 1.00, '), **kw)
            t = '2026-12-18T15:25:00'
            j = self.run_core([opt(t, occ, '1.00', '1.10'), und(t, 'XYZ', '100'), und(after, 'XYZ', '100'),
                               opt('2026-12-18T15:50:00', occ, '0.80', '0.90'), und('2026-12-18T15:50:00', 'XYZ', '100')])[1]
            return j.count('"event": "cancelled"'), j.count(FILL)
        self.assertEqual(run(C100, '2026-12-18T15:30:10'), (1, 0))
        self.assertEqual(run('XYZ261221C00100000', '2026-12-18T15:30:10'), (0, 1))
        self.assertEqual(run('XYZ261221C00100000', '2026-12-18T15:45:10', flat_by='15:45'), (1, 0))

    def test_partly_filled_entry(self):
        self.one_entry_core(entry(C100, '"limit": 2.10, "take_profit_pct": 200, "stop_loss_pct": 30, ', qty=5))
        j = self.run_core([opt('2026-12-14T10:00:00', C100, '2.00', '2.10', 50, 2), und('2026-12-14T10:00:00', 'XYZ', '100'),
                           opt('2026-12-14T10:10:00', C100, '1.00', '1.10', 50, 0), und('2026-12-14T10:10:00', 'XYZ', '95'),
                           opt('2026-12-14T10:10:15', C100, '1.00', '1.10'), und('2026-12-14T10:10:15', 'XYZ', '95')])[1]
        self.assertEqual([j.count(x) for x in ('not enough long contracts to close', '"intent": "BTO", "qty": 2, "price": 2.1',
                                               '"intent": "STC", "qty": 2, "price": 1', FILL, '"event": "cancelled"')], [0, 1, 1, 2, 1])

    def test_kill_switch_with_an_open_position(self):
        for n in ('killme', 'other'):
            self.every_run_core(n, LONG_CALL)
        h = LiveHost(self.root, '2026-12-18T10:00:00', 60)
        h.host.rescan()
        h.feed(at('2026-12-18T10:00:00', '2.00', '2.10'))

        def fills(n, i):
            return self.journal(n).count('"intent": "%s", "qty": 1, "price"' % i)
        self.assertEqual(fills('killme', 'BTO'), 1)
        with open(self.path('killme', 'KILL'), 'w') as f:
            f.write('test\n')
        h.feed(at('2026-12-18T10:10:00', '2.00', '2.10') + at('2026-12-18T10:20:00', '2.00', '2.10'))
        self.assertEqual((fills('killme', 'BTO'), fills('other', 'BTO')), (1, 3))
        h.feed(at('2026-12-18T15:31:00', '2.20', '2.30'))
        self.assertEqual(fills('killme', 'STC'), 1)
        self.assertIn('"exit":"expiry day close"', self.decisions('killme'))
        self.assertIn('skipped: killed (test)', self.text('killme', 'runs.log'))
        h.host.stop_all()


class RestartTest(HostCase):
    def held(self, e, recs):
        """A first host buys; the journal is kept as a live stop leaves it (up to the first close)."""
        self.one_entry_core(e)
        j = self.run_core(recs)[1].splitlines(True)
        n = next((i for i, l in enumerate(j) if '"end_of_day"' in l), len(j) - 1)
        with open(self.path('fx', 'journal.jsonl'), 'w') as f:
            f.write(''.join(j[:n + 1]))

    def test_model_price_does_not_fire_the_stop(self):
        self.held(LONG_CALL, at('2026-12-14T10:00:00', '2.00', '2.10'))
        dec, j = self.run_core([und('2026-12-15T09:30:05', 'XYZ', '92')] + at('2026-12-15T09:35:00', '1.95', '2.05') +
                               [opt('2026-12-15T10:00:00', C100, '0.50', '0.60'), und('2026-12-15T10:00:00', 'XYZ', '92')])
        self.assertEqual((dec.count('"exit":"stop loss"'), dec.count('"state":"deferred"'), j.count('"event": "fill", "ts"')), (1, 0, 2))
        self.assertIn(STC + '0.5', j)

    def test_deferred_close(self):
        c15 = 'XYZ261215C00100000'
        self.held(entry(c15, '"take_profit_pct": 200, "stop_loss_pct": 90, '), [opt('2026-12-14T10:00:00', c15, '2.00', '2.10'), und('2026-12-14T10:00:00', 'XYZ', '101')])
        dec, j = self.run_core([und('2026-12-15T15:31:00', 'XYZ', '101'), und('2026-12-15T15:32:00', 'XYZ', '101'),
                                opt('2026-12-15T15:33:00', c15, '1.00', '1.05'), und('2026-12-15T15:33:00', 'XYZ', '101')])
        self.assertEqual(dec.count('"state":"deferred"'), 1)
        self.assertIn('"exit":"expiry day close","exit_order"', dec)
        self.assertIn(STC + '1', j)

    def test_killed_after_its_first_fill(self):
        self.one_entry_core()
        cut, bare = '', ''
        for line in self.run_core(at('2026-12-14T10:00:00', '2.00', '2.10'))[1].splitlines(True):
            cut += line
            if '"event": "snapshot"' not in line:
                bare += line
            if FILL in line:
                break
        for t in (cut, bare):
            with open(self.path('fx', 'journal.jsonl'), 'w') as f:
                f.write(t)
            rec, err = recover_journal_text(t)
            self.assertEqual((err, rec.mismatches, rec.ledger.position('O:' + C100)), ('', [], 1))
            h = LiveHost(self.root, '2026-12-14T10:05:00')
            self.assertEqual(h.host.rescan()[0].detail, 'resumed from its journal')
            h.host.stop_all()


class PremiumTest(HostCase):
    def test_budget_across_sales_and_restarts(self):
        self.every_run_core('fx', FAR_BUY, limits={'max_period_premium': '450', 'long_options_only': True})

        def bought():
            return self.journal().count('"intent": "BTO", "qty": 1, "price": 2.1')
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        h.feed(far_at('2026-12-14T10:00:00', '2.00', '2.10'))
        h.feed(far_at('2026-12-14T10:01:00', '3.20', '3.30'))   # sold with a gain: nothing comes back into the budget
        self.assertIn(STC + '3.2', self.journal())
        h.feed(far_at('2026-12-14T10:10:00', '2.00', '2.10') + far_at('2026-12-14T10:20:00', '2.00', '2.10'))
        self.assertEqual(bought(), 2)
        self.assertIn('max_period_premium: ', self.decisions())
        self.assertFalse(h.host.snapshot_all())
        kept = self.journal()
        h.host.stop_all()
        with open(self.path('fx', 'journal.jsonl'), 'w') as f:
            f.write(kept)
        refused = self.decisions().count('max_period_premium: ')
        h = LiveHost(self.root, '2026-12-15T10:00:00')
        h.host.rescan()
        h.feed(far_at('2026-12-15T10:00:00', '2.00', '2.10') + far_at('2026-12-15T10:10:00', '2.00', '2.10'))
        self.assertEqual((bought(), self.decisions().count('max_period_premium: ')), (2, refused + 2))
        m = self.manifest()
        del m['limits']['max_period_premium']
        self.write_core('fx', m)
        self.assertEqual(h.actions(), 'fx refused')   # a looser budget only in writing, never by leaving it out
        m['limits']['max_period_premium'] = '450'
        self.write_core('fx', m)
        h.host.rescan()
        h.feed(far_at('2027-01-04T10:00:00', '2.00', '2.10'))   # a new month
        self.assertEqual(bought(), 3)
        h.host.stop_all()

    def test_open_premium_and_long_options_only(self):
        self.every_run_core('fx', FAR_BUY, limits={'max_open_premium': '250', 'long_options_only': True})
        self.every_run_core('short', '{"legs": [{"symbol": "%s", "intent": "BTO", "ratio": 1}, {"symbol": "XYZ270618P00070000", "intent": "STO", "ratio": 1}], '
                            '"qty": 1, "reason": "[spread] test"}, {"stock": "XYZ", "intent": "BUY", "qty": 1}' % FAR_PUT,
                            limits={'long_options_only': True, 'allow_unknown_liquidity': True, 'allow_naked_shorts': True})
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        for t in ('2026-12-14T10:00:00', '2026-12-14T10:10:00'):
            h.feed([opt(t, 'XYZ270618P00070000', '1.00', '1.10')] + far_at(t, '2.00', '2.10'))
        h.host.stop_all()
        self.assertEqual(self.journal().count('"event": "order"'), 1)
        self.assertIn('max_open_premium: ', self.decisions())
        self.assertNotIn('"event": "order"', self.journal('short'))
        self.assertEqual(self.decisions('short').count('long_options_only: only single options'), 4)

    def test_far_chain_goes_to_its_core_only(self):
        self.every_run_core('far', FAR_BUY, every_min=600, far_chain={'right': 'put', 'min_days': 60, 'max_days': 200, 'min_otm_pct': 10, 'max_otm_pct': 40})
        self.every_run_core('near', '', chain_strikes=50, max_days=400, chain_expiries=50)
        h = LiveHost(self.root, '2026-12-14T10:00:00')
        h.host.rescan()
        r = h.host.far_ranges(30)
        self.assertEqual([(u, x.right, x.min_days, x.max_days) for u, x in r.items()], [('XYZ', 'P', 60, 200)])
        recs = far_at('2026-12-14T10:00:00', '2.00', '2.10')
        recs[0].far = True
        h.feed([opt('2026-12-14T10:00:00', C100, '2.00', '2.10')] + recs)
        self.assertEqual([q['symbol'] for q in self.context('near')['underlyings'][0]['chain']], [C100])
        self.assertEqual([q['symbol'] for q in self.context('far')['underlyings'][0]['chain']], [FAR_PUT])
        self.assertEqual(self.journal('far').count(FILL), 1)
        self.assertFalse(h.host.held_strikes(30))
        self.assertTrue(h.host.held_strikes())
        m = self.manifest('far')
        del m['far_chain']
        self.write_core('far', m)
        self.assertEqual(h.actions(), 'far updated')
        r = h.host.far_ranges(30)
        self.assertEqual([(x.keep_lo, x.min_days, x.max_days) for x in r.values()], [(80, 186, 186)])   # what it holds stays asked for
        h.host.stop_all()


if __name__ == '__main__':
    unittest.main()
