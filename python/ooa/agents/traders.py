# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""`ooa traders` of the Python development version (ooa_prod cpp/src/api/ooa_cli.cpp cmd_traders):

  python3 -m ooa.agents.traders run --config FILE.json --data SRC --out DIR [--until TIME] [--prompt FILE] [--fees FILE]
         synthetic: [--underlying SYN] [--spot 100] [--vol 0.3] [--days 5] [--start ...] [--expiries ...] [--strikes ...]
  python3 -m ooa.agents.traders scoreboard --dir DIR
  python3 -m ooa.agents.traders kill NAME --dir DIR [--reason TEXT] | resume NAME --dir DIR

Live trading (`traders live`) runs from the cores host (step 5d).
"""
import os
import sys

from ..core.calendar import parse_time
from ..store.chain_store import ChainStore
from ..trading.run import make_source
from ..trading.session import INT64_MAX, SessionConfig
from . import njson
from .ai_trader import default_options_prompt, load_trader_configs
from .scoreboard import format_scoreboard, scoreboard
from .trader_runner import run_traders_replay


def parse_args(argv):
    a, pos, i = {}, [], 0
    while i < len(argv):
        k = argv[i]
        if k.startswith('--'):
            if i + 1 < len(argv) and not argv[i + 1].startswith('--'):
                a[k[2:]] = argv[i + 1]
                i += 2
            else:
                a[k[2:]] = ''
                i += 1
        else:
            pos.append(k)
            i += 1
    return a, pos


def load_prompt(a):
    path = a.get('prompt', '')
    if not path:
        base = os.environ.get('OOA_REPO') or (os.environ.get('HOME', '') + '/git/ooa_prod')
        path = base + '/cpp/prompts/options_plan.md'
    if not os.path.isfile(path):
        return default_options_prompt()
    return njson.read_text(path)


def fail(why):
    print('ooa: ' + why, file=sys.stderr)
    return 1


def main(argv):
    a, pos = parse_args(argv)
    sub = pos[0] if pos else ''
    if sub == 'scoreboard':
        if 'dir' not in a:
            return fail('traders scoreboard needs --dir DIR')
        sys.stdout.write(format_scoreboard(scoreboard(a['dir'])))
        return 0
    if sub in ('kill', 'resume'):
        if len(pos) < 2 or 'dir' not in a:
            return fail('traders %s NAME --dir DIR' % sub)
        f = a['dir'] + '/' + pos[1] + '/KILL'
        if sub == 'kill':
            try:
                with open(f, 'w') as out:
                    out.write(a.get('reason', 'stopped by hand') + '\n')
            except OSError:
                pass
            print(pos[1] + ': killed (no runs, no new entries; open positions are still managed)')
        else:
            try:
                os.remove(f)
            except OSError:
                pass
            print(pos[1] + ': resumed')
        return 0
    if sub != 'run':
        return fail('traders run|scoreboard|kill|resume')
    if 'config' not in a or 'out' not in a:
        return fail('traders run needs --config FILE --out DIR')
    traders, err = load_trader_configs(a['config'])
    if traders is None:
        return fail(err)
    base = SessionConfig()
    if 'fees' in a:
        err = base.fees.load(a['fees'])
        if err:
            return fail(err)
    prompt = load_prompt(a)
    if 'data' not in a:
        return fail('traders run needs --data csv:FILE|db:DIR|synthetic[:SEED]')
    store = ChainStore()
    if a['data'].startswith('db:'):
        err = store.open(a['data'][3:], False)
        if err:
            return fail(err)
    until = INT64_MAX
    if 'until' in a:
        until = parse_time(a['until'])
        if until is None:
            return fail('bad --until')
    res = run_traders_replay(traders, lambda: make_source(a, store), base, a['out'], prompt, until)
    bad = 0
    for r in res:
        print(r.name + ': ' + ('ran, %d events' % r.events if r.ran else 'not run (disabled or no data)'))
        for v in r.violations:
            print('  invariant violation: ' + v, file=sys.stderr)
            bad += 1
    sys.stdout.write(format_scoreboard(scoreboard(a['out'])))
    return 2 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
