# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Helpers of the tests (twin of cpp/tests/scenario.h and the helpers of test_agents.cpp): market records by hand, model
cores whose agent is a small shell script, a cores host fed record by record."""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
os.environ['OSA_DATA'] = '/nonexistent/ooa_test_osa_data'   # never the person's own (a live host writes there)
from ooa.agents.ai_trader import default_options_prompt  # noqa: E402
from ooa.agents.cores import CoreHost, core_add  # noqa: E402
from ooa.core.calendar import parse_time  # noqa: E402
from ooa.core.contract import default_contract  # noqa: E402
from ooa.core.money import parse_money  # noqa: E402
from ooa.core.occ import parse_occ  # noqa: E402
from ooa.marketdata.records import OPTION, UNDERLYING, MarketRecord  # noqa: E402
from ooa.trading.session import SessionConfig  # noqa: E402

C100, C105 = 'XYZ261218C00100000', 'XYZ261218C00105000'
P95, P90 = 'XYZ261218P00095000', 'XYZ261218P00090000'
OTHER = {'model': {'backend': 'stub', 'style': 'directional'}, 'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 30}


def usd(s):
    return parse_money(s)


def opt(t, occ, bid, ask, bid_size=50, ask_size=50, oi=1000, vol=900):
    c = parse_occ(occ)[0]
    return MarketRecord(parse_time(t), OPTION, c, default_contract(c).underlying, usd(bid), usd(ask), bid_size=bid_size, ask_size=ask_size,
                        volume=vol, open_interest=oi)


def und(t, ticker, price):
    return MarketRecord(parse_time(t), UNDERLYING, underlying=ticker, last=usd(price))


def made(r, t):
    """The poll answered; the exchange quote is from t."""
    r.quote_ts = parse_time(t)
    return r


def at(t, bid, ask):
    return [opt(t, C100, bid, ask), und(t, 'XYZ', '100')]


def entry(occ, extra='', reason='[t] t', qty=1):
    return '{"legs": [{"symbol": "%s", "intent": "BTO", "ratio": 1}], "qty": %d, %s"reason": "%s"}' % (occ, qty, extra, reason)


LONG_CALL = entry(C100, '"take_profit_pct": 200, "stop_loss_pct": 30, ', '[long call] test')


def base_config(quote_age=0):
    c = SessionConfig()
    c.starting_cash = usd('100000')
    c.fees.per_contract = usd('0.65')
    c.max_quote_age_sec, c.max_stock_age_sec = quote_age, 3 * quote_age
    return c


class LiveHost:
    """A host fed by hand; feed() returns when every core took and handled what it was given."""

    def __init__(self, root, t, quote_age=0):
        self.now = parse_time(t)
        self.host = CoreHost(root, base_config(quote_age), default_options_prompt(), lambda: self.now)

    def feed(self, recs):
        for r in recs:
            self.now = max(self.now, r.ts)
            self.host.feed(r)
            for x in list(self.host.running_.values()):
                q, end = x.queue, time.monotonic() + 60
                while (q._q or not q._cv._waiters) and x.thread.is_alive():
                    if time.monotonic() > end:
                        raise AssertionError(x.name + ' hangs')
                    time.sleep(0.001)
                if not x.thread.is_alive():
                    raise AssertionError(x.name + ': its session ended')

    def actions(self):
        return ', '.join(c.core + ' ' + c.action for c in self.host.rescan())


class HostCase(unittest.TestCase):
    def setUp(self):
        self.fresh()

    def fresh(self):
        self.dir = tempfile.mkdtemp(prefix='ooa_test_')
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.root = os.path.join(self.dir, 'cores')
        self.bought = os.path.join(self.dir, 'bought')

    def path(self, name, f):
        return os.path.join(self.root, name, f)

    def text(self, name, f):
        p = self.path(name, f)
        return open(p).read() if os.path.exists(p) else ''

    def journal(self, name='fx'):
        return self.text(name, 'journal.jsonl')

    def decisions(self, name='fx'):
        return self.text(name, 'decisions.jsonl')

    def manifest(self, name='fx'):
        return json.loads(self.text(name, 'core.json'))

    def write_core(self, name, j):
        with open(self.path(name, 'core.json'), 'w') as f:
            f.write(j if isinstance(j, str) else json.dumps(j))

    def context(self, name='fx', run=1):
        return json.loads(self.text(name, 'context/run_%d.json' % run))

    def script_core(self, name, script, **extra):
        agent = os.path.join(self.dir, name + '.sh')
        with open(agent, 'w') as f:
            f.write('#!/bin/sh\n' + script)
        os.chmod(agent, 0o700)
        m = {'model': {'backend': 'command', 'command': [agent, '{context_file}', '{decision_file}', '{prompt_file}']},
             'underlyings': ['XYZ'], 'windows': ['09:30-16:00'], 'every_min': 600}
        m.update(extra)
        self.assertEqual(core_add(self.root, name, m), '')

    def one_entry_core(self, e=LONG_CALL, name='fx', **extra):
        """Its agent asks for the entry at its first run, then holds."""
        self.script_core(name, 'if [ -f "%s" ]; then echo \'{"entries": []}\' > "$2"; exit 0; fi\ntouch "%s"\ncp "$3" "%s/prompt_seen.md"\n'
                               'echo \'{"entries": [%s]}\' > "$2"\n' % (self.bought, self.bought, self.dir, e), **extra)

    def every_run_core(self, name, e, **extra):
        self.script_core(name, 'echo \'{"entries": [%s]}\' > "$2"\n' % e, **dict({'every_min': 5}, **extra))

    def run_core(self, recs, quote_age=0):
        """(decisions.jsonl, journal.jsonl) of the core fx after a host fed it the records."""
        import datetime
        h = LiveHost(self.root, datetime.datetime.fromtimestamp(recs[0].ts // 10**9, datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'), quote_age)
        h.host.rescan()
        h.feed(recs)
        h.host.stop_all()
        return self.decisions(), self.journal()
