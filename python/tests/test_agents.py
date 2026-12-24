# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.agents: nlohmann-style JSON, the stub model, the risk gate, the AI trader on a short replay and the
scoreboard (the traders parity gate compares whole trader folders with ooa_prod's; these pin the behaviour)."""
import io
import json
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.agents import njson  # noqa: E402
from ooa.agents.ai_model import (ModelConfig, is_live_key_name, json_in, load_key, make_model,  # noqa: E402
                                 model_config_from_json, stub_plan)
from ooa.agents.ai_trader import (AiTraderConfig, RiskLimits, TraderDay, method_of, parse_window, risk_check,  # noqa: E402
                                  trader_config_from_json, valid_ticker)
from ooa.agents.scoreboard import format_scoreboard, scoreboard  # noqa: E402
from ooa.agents.trader_runner import run_traders_replay  # noqa: E402
from ooa.core import Date  # noqa: E402
from ooa.core.event_queue import OrderLegSpec, OrderSubmit  # noqa: E402
from ooa.core.occ import parse_occ  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.trading import Session, SessionConfig  # noqa: E402


def source():
    return SyntheticSource(SyntheticConfig(seed=7, days=4, expiries=[Date(2026, 12, 11), Date(2026, 12, 18)], start=Date(2026, 12, 7),
                                           strikes=[85, 90, 95, 100, 105, 110, 115]))


class NjsonTest(unittest.TestCase):
    def test_dump_like_nlohmann(self):
        self.assertEqual(njson.dump({'b': [1, 2.5, 'x'], 'a': {}, 'c': []}), '{"a":{},"b":[1,2.5,"x"],"c":[]}')
        self.assertEqual(njson.dump({'a': [1]}, 1), '{\n "a": [\n  1\n ]\n}')
        self.assertEqual(njson.float_text(100.0), '100.0')
        self.assertEqual(njson.float_text(1e15), '1e+15')
        self.assertEqual(njson.float_text(1e-5), '1e-05')
        self.assertEqual(njson.float_text(float('nan')), 'null')
        # grisu2 is not always the shortest: this one keeps 17 digits, as nlohmann prints it
        x = struct.unpack('<d', struct.pack('<Q', 0x3FD3C4E1D5A4B0E6))[0]
        self.assertEqual(float(njson.float_text(x)), x)

    def test_value_and_cut(self):
        self.assertEqual(njson.value({'q': 2.9}, 'q', 1), 2)
        self.assertEqual(njson.value({'q': 2}, 'q', 1.0), 2.0)
        self.assertEqual(njson.value({}, 'q', 'd'), 'd')
        with self.assertRaises(TypeError):
            njson.value({'q': 'x'}, 'q', 1)
        self.assertEqual(njson.cut('héllo', 2), 'h')
        self.assertIs(njson.parse('{bad'), njson.DISCARDED)


class ModelTest(unittest.TestCase):
    def test_json_in_and_keys(self):
        self.assertEqual(json_in('text ```json\n{"a": {"b": 1}}\n``` end'), '{"a": {"b": 1}}')
        self.assertEqual(json_in('none'), '')
        # Keys come only from the environment: no key file, no live trading key
        os.environ.pop('OOA_TEST_KEY', None)
        key, why = load_key('OOA_TEST_KEY')
        self.assertEqual(key, '')
        self.assertIn('not set', why)
        os.environ['OOA_TEST_KEY'] = 'secret-from-env\n'
        try:
            self.assertEqual(load_key('OOA_TEST_KEY'), ('secret-from-env', ''))
        finally:
            del os.environ['OOA_TEST_KEY']
        for live in ('ALPACA_LIVE_SECRET', 'COINBASE_TRADE_API_KEY', 'SCHWAB_APP_SECRET', 'WEBULL_LIVE_KEY', 'my_broker_key'):
            os.environ[live] = 'x'
            try:
                key, why = load_key(live)
                self.assertEqual(key, '')
                self.assertIn('live trading key', why)
                self.assertTrue(is_live_key_name(live))
            finally:
                del os.environ[live]
        for ok in ('APCA_API_KEY_ID', 'ANTHROPIC_API_KEY', 'GEMINI_API_KEY'):
            self.assertFalse(is_live_key_name(ok))
        with tempfile.TemporaryDirectory() as d:
            k = os.path.join(d, 'key')
            with open(k, 'w') as f:
                f.write('secret-from-file\n')
            os.chmod(k, 0o600)
            mc = model_config_from_json({'backend': 'command', 'command': ['/bin/true'], 'key_env': 'OOA_TEST_KEY',
                                         'key_file': k})
            self.assertTrue(mc.key_file_given)
            rep = make_model(mc).decide('p', os.path.join(d, 'ctx.json'), os.path.join(d, 'dec.json'), d)
            self.assertFalse(rep.ok)
            self.assertIn('key_file', rep.why)
            self.assertNotIn('secret-from-file', rep.why)
            rep = make_model(model_config_from_json({'backend': 'api', 'model': 'm', 'key_env': 'ALPACA_LIVE_SECRET'})).decide(
                'p', os.path.join(d, 'ctx.json'), os.path.join(d, 'dec.json'), d)
            self.assertFalse(rep.ok)
            self.assertIn('live trading key', rep.why)

    def test_stub_spreads(self):
        chain = [{'symbol': 'SYN261218%s%08d' % (r, k * 1000), 'expiry': '2026-12-18', 'days': 9, 'right': r, 'strike': float(k)}
                 for k in (90, 95, 100, 105, 110) for r in 'CP']
        ctx = {'positions': [], 'underlyings': [{'symbol': 'SYN', 'spot': 101.0, 'read': {'tag': 'heavy_calls', 'near_tag': 'thin'},
                                                 'chain': chain}]}
        p = stub_plan(ctx, 'directional')
        self.assertEqual([l['symbol'] for l in p['entries'][0]['legs']], ['SYN261218C00100000', 'SYN261218C00105000'])
        ctx['underlyings'][0]['read']['tag'] = 'balanced'
        self.assertEqual(len(stub_plan(ctx, 'premium')['entries'][0]['legs']), 4)
        ctx['positions'] = [{'underlying': 'SYN'}]
        self.assertEqual(stub_plan(ctx, 'directional')['reason'], 'stub directional: SYN: already holding')


class NewsTest(unittest.TestCase):
    def test_a_news_item_counts_once(self):
        """The reader gave the items again (OSA moved to the other computer), and one of them corrected."""
        from ooa.agents.ai_trader import news_context
        from ooa.core import eastern_to_utc

        def item(id, minute, title, rating):
            return json.dumps({'id': id, 'symbols': ['XYZ'], 'time': '2026-12-14T19:%02d:00Z' % minute, 'title': title, 'rating': rating}) + '\n'
        a, b, b2 = item('a', 0, 'one', 'up_big'), item('b', 30, 'two', 'up_big'), item('b', 30, 'two, corrected', 'down_big')
        with tempfile.TemporaryDirectory() as d:
            items = os.path.join(d, 'news', 'osa', 'items')
            os.makedirs(items)
            for day, text in ((13, a), (14, a + b + a + b + b2)):
                with open(os.path.join(items, '2026-12-%d.jsonl' % day), 'w') as f:
                    f.write(text)
            c = news_context(d, ['XYZ'], eastern_to_utc(Date(2026, 12, 14), 15, 0))
            self.assertEqual(c['hot'], [{'ticker': 'XYZ', 'items_6h': 2, 'rated_up': 1, 'rated_down': 1, 'latest': 'two, corrected'}])
            self.assertEqual(len(c['yours']['XYZ']), 2)


class TraderTest(unittest.TestCase):
    def test_config_and_helpers(self):
        c = trader_config_from_json({'name': 'x', 'windows': ['09:30-16:15', 'bad'], 'starting_cash': '25000',
                                     'limits': {'max_margin_pct': 40, 'max_daily_loss': 750}})
        self.assertEqual(c.windows, [(570, 975)])
        self.assertEqual(c.starting_cash, 25000 * 10000)
        self.assertEqual(c.limits.max_margin_pct, 40.0)
        self.assertEqual(c.limits.max_daily_loss, 750 * 10000)
        self.assertEqual(parse_window(' 9:5-10:0'), (545, 600))
        self.assertEqual(method_of('[iron condor] x'), 'iron condor')
        self.assertEqual(method_of('plain'), 'unnamed')
        self.assertTrue(valid_ticker('BRK.B'))
        self.assertFalse(valid_ticker('spy'))

    def test_risk_gate(self):
        s = Session(SessionConfig(account_type='margin'), io.StringIO(), read_all(source())[0].ts)
        s.run(source(), read_all(source())[0].ts + 3600 * 10 ** 9)
        c = parse_occ('SYN261218C00100000')[0]
        p = parse_occ('SYN261218P00095000')[0]
        lim = RiskLimits(min_open_interest=0, min_volume=0)
        self.assertEqual(risk_check(lim, OrderSubmit(contract=c, intent='BTO', quantity=1), s, TraderDay()), '')
        self.assertIn('max_contracts_per_order', risk_check(lim, OrderSubmit(contract=c, intent='BTO', quantity=11), s, TraderDay()))
        self.assertIn('naked short', risk_check(lim, OrderSubmit(contract=p, intent='STO', quantity=1), s, TraderDay()))
        spread = OrderSubmit(contract=c, intent='COMBO', quantity=1,
                             legs=[OrderLegSpec(c, 'BTO', 1), OrderLegSpec(parse_occ('SYN261218C00105000')[0], 'STO', 1)])
        self.assertEqual(risk_check(lim, spread, s, TraderDay()), '')
        self.assertIn('liquidity', risk_check(RiskLimits(min_open_interest=10 ** 6), OrderSubmit(contract=c, intent='BTO', quantity=1),
                                               s, TraderDay()))

    def test_risk_gate_shares_cover_once(self):
        """Shares cover short calls only once (12/09/2026 release review, as ooa_prod's risk_gate_shares_cover_once)."""
        s = Session(SessionConfig(account_type='margin'), io.StringIO(), read_all(source())[0].ts)
        s.run(source(), read_all(source())[0].ts + 3600 * 10 ** 9)
        c100, c105 = parse_occ('SYN261218C00100000')[0], parse_occ('SYN261218C00105000')[0]
        lim = RiskLimits(min_open_interest=0, min_volume=0, max_open_contracts=50)
        sto = lambda c, q: OrderSubmit(contract=c, intent='STO', quantity=q)  # noqa: E731
        s.submit_now(OrderSubmit(stock='SYN', intent='BTO', quantity=100))
        self.assertEqual(s.ledger.position('S:SYN'), 100)
        self.assertEqual(risk_check(lim, sto(c105, 1), s, TraderDay()), '')
        self.assertIn('naked short', risk_check(lim, sto(c105, 2), s, TraderDay()))
        s.submit_now(sto(c105, 1))
        self.assertEqual(s.ledger.position('O:SYN261218C00105000'), -1)
        self.assertIn('naked short SYN261218C00100000', risk_check(lim, sto(c100, 1), s, TraderDay()))
        s.submit_now(OrderSubmit(contract=c100, intent='BTO', quantity=1))
        self.assertEqual(risk_check(lim, sto(c105, 1), s, TraderDay()), '')

    def test_standalone_candidates(self):
        from ooa.agents.ai_trader import market_candidates
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, 'ideas'))
            json.dump({'most_actives': [{'symbol': 'NVDA'}], 'gainers': []}, open(os.path.join(d, 'ideas', 'alpaca_ideas.json'), 'w'))
            os.environ['OOA_STANDALONE'] = '1'
            try:
                c = market_candidates(d)
            finally:
                del os.environ['OOA_STANDALONE']
            self.assertEqual(c['most_actives'], [{'symbol': 'NVDA'}])
            self.assertEqual(c['losers'], [])
            self.assertNotIn('osa_gainers', c)

    def test_replay_and_scoreboard(self):
        with tempfile.TemporaryDirectory() as d:
            traders = [AiTraderConfig(name='dir', model=ModelConfig(style='directional'), underlyings=['SYN'],
                                      limits=RiskLimits(min_open_interest=0, min_volume=0, max_margin_pct=90)),
                       AiTraderConfig(name='off', enabled=False)]
            res = run_traders_replay(traders, source, SessionConfig(), d, 'prompt')
            self.assertTrue(res[0].ran)
            self.assertFalse(res[1].ran)
            self.assertEqual(res[0].violations, [])
            recs = [json.loads(l) for l in open(os.path.join(d, 'dir', 'decisions.jsonl'))]
            self.assertTrue(all(r['ok'] for r in recs if 'run' in r))
            self.assertTrue(os.path.exists(os.path.join(d, 'dir', 'context', 'run_1.json')))
            rows = scoreboard(d)
            self.assertEqual([r.name for r in rows], ['dir'])
            self.assertEqual(rows[0].runs, len([r for r in recs if 'run' in r]))
            self.assertTrue(format_scoreboard(rows).startswith('trader '))

    def test_shares_covered_call_and_history(self):
        """Shares (12/06/2026): 100 shares then a call they cover; the stock's daily history from OSA's bars."""
        with tempfile.TemporaryDirectory() as d:
            bars = os.path.join(d, 'osa', 'all_stocks', 'SYN')
            os.makedirs(bars)
            rows = ['Date,Time,Timezone,Open,High,Low,Close,Volume,SMA_50,SMA_200,RSI_14,Trend,Trend_Age']
            rows += ['2026-09-%02d,00:00:00,,1,%d,%d,%d,1000,150,140,25.5,Bearish,%d' % (i % 28 + 1, 161 - i, 159 - i, 160 - i, i + 1)
                     for i in range(70)]
            open(os.path.join(bars, 'SYN_bars_20261204_203000.csv'), 'w').write('\n'.join(rows) + '\n')
            agent = os.path.join(d, 'agent.py')
            open(agent, 'w').write(
                'import json, sys\n'
                'c = json.load(open(sys.argv[1]))\n'
                'u = c["underlyings"][0]\n'
                'calls = [q for q in u["chain"] if q["right"] == "C" and q["strike"] > u["spot"]]\n'
                'e = [{"stock": "syn", "intent": "BUY", "qty": 100, "reason": "[covered call] shares"},\n'
                '     {"stock": "SYN", "intent": "SHORT", "qty": 10, "reason": "[short] no"}]\n'
                'if u["stock"]["position"] == 0 and calls:\n'
                '    e.append({"legs": [{"symbol": calls[0]["symbol"], "intent": "STO"}], "qty": 1, "reason": "[covered call] call"})\n'
                'else:\n'
                '    e = []\n'
                'json.dump({"entries": e, "reason": "cc", "history": u.get("history")}, open(sys.argv[2], "w"))\n')
            os.environ['OSA_DATA'] = os.path.join(d, 'osa')
            try:
                t = AiTraderConfig(name='cc', model=ModelConfig(backend='command', command=[sys.executable, '-I', agent, '{context_file}',
                                                                                           '{decision_file}']),
                                   underlyings=['SYN'], every_min=1000,
                                   limits=RiskLimits(min_open_interest=0, min_volume=0, max_margin_pct=100))
                run_traders_replay([t], source, SessionConfig(), d, 'prompt')
            finally:
                os.environ['OSA_DATA'] = '/nonexistent/ooa_test_osa_data'
            rec = json.loads(open(os.path.join(d, 'cc', 'decisions.jsonl')).readline())
            self.assertTrue(rec['ok'], rec)
            self.assertEqual([e['status'] for e in rec['entries']], ['filled', 'refused', 'filled'])
            self.assertIn('allow_short_stock is off', rec['entries'][1]['why'])
            h = json.load(open(os.path.join(d, 'cc', 'context', 'run_1.json')))['underlyings'][0]['history']
            self.assertLess(h['change_60d_pct'], -30)
            self.assertLess(h['streak_days'], 0)
            self.assertEqual(h['trend'], 'Bearish')
            self.assertIn('"symbol": "SYN", "stock": true', open(os.path.join(d, 'cc', 'journal.jsonl')).read())


if __name__ == '__main__':
    unittest.main()
