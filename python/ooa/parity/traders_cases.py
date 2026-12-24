#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The AI traders parity gate (port step 5c): ooa_prod's `ooa traders run` and `python3 -m ooa.agents.traders run`
on the same configs and synthetic markets must write byte-identical folders (journal, decisions, context files,
runs.log, costs, outcomes, lessons, playbook, policy) and print the same scoreboard.

    traders_cases.py run OOA_BIN DIR [N]     N scenarios (default 24)

Each scenario: 2-5 traders (the stub's directional / premium / naked styles, and the scripted model fake_model.py
through the command backend), windows, cadences, cash and margin accounts, limits, AI policies with OSA screener
and news fixtures, pre-seeded playbooks / lessons / outcomes / policies / KILL files. Both sides run in the same
folder one after the other (the context file paths are in the records). Then `traders scoreboard`, `kill` and
`resume`. Exit 0 all identical, 1 otherwise.
"""
import filecmp
import json
import os
import random
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PY = os.path.join(HERE, '..', '..')


def trader(rnd, i):
    t = {'name': 't%d_%s' % (i, rnd.choice(['a', 'b'])), 'underlyings': ['SYN'], 'every_min': rnd.choice([20, 30, 45, 60, 90])}
    if rnd.random() < .55:
        t['model'] = {'backend': 'command', 'command': ['python3', '-I', os.path.join(HERE, 'fake_model.py'), '{context_file}', '{decision_file}'],
                      'model': 'scripted', 'timeout_sec': 60}
    else:
        t['model'] = {'backend': 'stub', 'style': rnd.choice(['directional', 'directional', 'premium', 'naked'])}
    if rnd.random() < .5:
        t['windows'] = rnd.choice([['09:30-16:15'], ['09:45-11:00', '13:00-15:30'], ['10:00-15:00'], ['bad', '9:30-12:00']])
    if rnd.random() < .5:
        t['account_type'] = rnd.choice(['cash', 'margin'])
    if rnd.random() < .4:
        t['starting_cash'] = rnd.choice(['5000', '25000', 250000])
    if rnd.random() < .4:
        t['max_cost_usd_per_day'] = rnd.choice([0.05, 0.1, 0, 4])
    if rnd.random() < .3:
        t['chain_strikes'], t['chain_expiries'], t['max_days'] = rnd.choice([2, 3, 8]), rnd.choice([1, 2, 4]), rnd.choice([5, 20, 45])
    if rnd.random() < .7:
        t['limits'] = {k: v for k, v in {'max_contracts_per_order': rnd.choice([2, 4, 10]), 'max_open_contracts': rnd.choice([3, 12, 40]),
                                         'max_daily_loss': rnd.choice(['250', 750, '2000']), 'max_margin_pct': rnd.choice([20, 50, 90]),
                                         'min_open_interest': rnd.choice([0, 100, 5000]), 'min_volume': rnd.choice([0, 10, 100]),
                                         'allow_unknown_liquidity': rnd.random() < .5, 'allow_naked_shorts': rnd.random() < .2,
                                         'max_shares_per_order': rnd.choice([100, 1000]), 'max_stock_pct': rnd.choice([5, 50, 90]),
                                         'allow_short_stock': rnd.random() < .5}.items()
                       if rnd.random() < .7}
    if rnd.random() < .35:
        t['ai_policy'] = True
    if rnd.random() < .6:   # the settings of 12/14 to 12/23/2026
        t.update({k: v for k, v in {
            'last_entry': rnd.choice(['14:30', '10:45', '', '25:00']), 'flat_by': rnd.choice(['15:45', '13:00', '']),
            'tp_sl_basis': rnd.choice(['mid', 'paid']), 'exit_style': rnd.choice(['mid_walk', 'mid_walk', 'market']),
            'exit_walk_steps': rnd.choice([1, 2, 4]), 'exit_walk_sec': rnd.choice([20, 300, 900]), 'combo_width_cap': rnd.random() < .7,
            'credit_stop_max_ratio': rnd.choice([0, 0.5, 1.0]), 'prompt_notes': rnd.choice(['one note', ['first', 'second']]),
            'technicals': rnd.random() < .7}.items() if rnd.random() < .5})
    if rnd.random() < .35:
        lim = t.setdefault('limits', {})
        lim['max_period_premium'] = rnd.choice(['300', '900', '4000'])
        lim['premium_period_months'] = rnd.choice([1, 3, 12])
        if rnd.random() < .5:
            lim['max_open_premium'] = rnd.choice(['250', '1500'])
        if rnd.random() < .4:
            lim['long_options_only'] = True
    if rnd.random() < .2:
        t['far_chain'] = {'right': rnd.choice(['put', 'call', 'both']), 'min_days': rnd.choice([5, 30]), 'max_days': 180,
                          'min_otm_pct': rnd.choice([0, 5]), 'max_otm_pct': 45}
    if rnd.random() < .08:
        t['enabled'] = False
    return t


def seed_folder(rnd, folder, t):
    os.makedirs(folder, exist_ok=True)
    if rnd.random() < .3:
        open(os.path.join(folder, 'playbook.md'), 'w').write('Seeded playbook for %s.' % t['name'])
    if rnd.random() < .3:
        open(os.path.join(folder, 'lessons.jsonl'), 'w').write('{"text": "seeded lesson"}\nnot json\n{"time": "x"}\n')
    if rnd.random() < .3:
        open(os.path.join(folder, 'outcomes.jsonl'), 'w').write(
            '{"method": "long C", "result": "win", "pnl_est": 12.5}\n{"method": "", "result": "loss", "pnl_est": -3}\n')
    if t.get('ai_policy') and rnd.random() < .5:
        open(os.path.join(folder, 'policy.json'), 'w').write(json.dumps(
            {'limits': {'max_contracts_per_order': 3, 'max_margin_pct': 60}, 'underlyings': ['SYN', 'abc'], 'notes': 'seeded'}))
    if rnd.random() < .1:
        open(os.path.join(folder, 'KILL'), 'w').write(rnd.choice(['stopped for the test\n', '']))
    if rnd.random() < .15:
        open(os.path.join(folder, 'costs.jsonl'), 'w').write('{"time": "2026-12-07T10:00:00", "cost_usd": 3.5}\n')


def fixtures(d):
    osa = os.path.join(d, 'osa')
    os.makedirs(osa + '/screeners/sip/reports', exist_ok=True)
    os.makedirs(osa + '/screeners/sip/gainers', exist_ok=True)
    # OSA daily bars (the price history in the context, 12/06/2026): SYN's long slide then a bounce, an older file, a
    # file with missing columns for XYZ
    bars = osa + '/all_stocks/SYN'
    os.makedirs(bars, exist_ok=True)
    rows = ['Date,Time,Timezone,Open,High,Low,Close,Volume,SMA_50,SMA_200,EMA_9,RSI_14,Trend,Trend_Change,Trend_Age,Action']
    px = 160.0
    for i in range(80):
        px = px * (0.985 if i < 60 else 1.02) + (0.37 if i % 7 == 0 else 0)
        rows.append('2026-%02d-%02d,00:00:00,America/New_York,%.2f,%.4f,%.4f,%.4f,%d,%s,%s,1,%s,%s,,%d,HOLD' % (
            8 + i // 28, i % 28 + 1, px, px * 1.01, px * 0.99, px, 1000 + i, '%.3f' % (px * 1.1) if i > 50 else '', '150.125',
            '%.2f' % (20 + i % 60), 'Bearish' if i < 60 else 'Bullish', i % 13))
    rows.append('2026-12-05,00:00:00,America/New_York,1,2')
    open(bars + '/SYN_bars_20261205_203000.csv', 'w').write('\n'.join(rows) + '\n')
    open(bars + '/SYN_bars_20261101_203000.csv', 'w').write(rows[0] + '\n2026-11-01,0,,1,1,1,999\n')
    open(bars + '/SYN_daily.txt', 'w').write('not bars\n')
    os.makedirs(osa + '/all_stocks/XYZ', exist_ok=True)
    open(osa + '/all_stocks/XYZ/XYZ_bars_20261205_203000.csv', 'w').write('Date,Close\n2026-12-04,10\n2026-12-05,10.5\n')
    # OSA's market feed and profile table (12/06/2026): SYN's daily bars and 5 minute bars with extended hours in two
    # day folders (the trader reads the newest up to its day), a bad line, a line missing a field; short interest
    import datetime
    import zoneinfo
    ny = zoneinfo.ZoneInfo('America/New_York')
    for folder, first_min_day, days in (('2026-12-06', 7, 3), ('2026-12-10', 10, 9)):
        fd = os.path.join(osa, 'market', 'feed', folder)
        os.makedirs(fd, exist_ok=True)
        lines = []
        day0 = datetime.date(2025, 12, 1)
        px = 80.0 + first_min_day
        for k in range(300):
            dd = day0 + datetime.timedelta(days=k)
            if dd.weekday() >= 5 or dd.isoformat() >= folder:
                continue
            px = px * (1.0 + 0.0123 * ((k * 7919) % 11 - 5) / 5)
            lines.append(json.dumps({'k': 'd', 's': 'SYN', 'd': dd.isoformat(), 'o': round(px * 0.99, 2), 'h': round(px * 1.013, 4),
                                     'l': round(px * 0.987, 4), 'c': round(px, 2), 'v': float(100000 + k), 'f': 1}))
        for di in range(days):
            dd = datetime.date(2026, 12, first_min_day + di)
            if dd.weekday() >= 5:
                continue
            for m in range(4 * 60, 20 * 60, 5):
                t = datetime.datetime(dd.year, dd.month, dd.day, m // 60, m % 60, tzinfo=ny)
                px = px * (1.0 + 0.0007 * ((m * 31 + di) % 9 - 4))
                lines.append(json.dumps({'k': 'm', 's': 'SYN', 'ts': int(t.timestamp()), 'o': round(px, 3), 'h': round(px * 1.002, 3),
                                         'l': round(px * 0.998, 3), 'c': round(px * 1.0004, 3), 'v': float((m * 13) % 977), 'f': 1}))
        lines += ['not json', json.dumps({'k': 'm', 's': 'SYN', 'ts': 1, 'o': 1}), json.dumps({'k': 'd', 's': 'OTHER', 'd': '2026-01-02',
                                                                                              'o': 1, 'h': 1, 'l': 1, 'c': 1, 'v': 1})]
        open(os.path.join(fd, 'bars.jsonl'), 'w').write('\n'.join(lines) + '\n')
    os.makedirs(os.path.join(osa, 'market', 'inputs'), exist_ok=True)
    json.dump({'updated': '2026-12-06T01:13:22', 'symbols': {'SYN': {'floatShares': 143280000.0, 'shortPercentOfFloat': 0.27649999999999997,
                                                                     'shortRatio': 7.78, 'sector': 'Technology'}}},
              open(os.path.join(osa, 'market', 'inputs', 'inputs.json'), 'w'))
    open(osa + '/screeners/sip/reports/sip_daytrade_top10_regular.csv', 'w').write(
        'Rank,Ticker,Score\n1,ABCD,9\n2,bad,8\n3,XY.Z,7\n4,TOOLONGX,6\n5,QQQ,5,\n')
    json.dump({'rows': [{'Ticker': 'NVDA', 'Change': 0.125}, {'Ticker': 'lower', 'Change': 0.5}, {'Ticker': 'AMD'}]},
              open(osa + '/screeners/sip/gainers/alpaca_gainers.json', 'w'))
    news = os.path.join(d, 'ooa', 'news', 'osa', 'items')
    os.makedirs(news, exist_ok=True)
    items = []
    for day in range(6, 18):
        for h in (13, 15, 17, 19, 21):
            for j, syms in enumerate([['SYN'], ['SPY', 'SYN'], ['QQQ'], ['AAPL', 'NVDA', 'SYN']]):
                items.append((day, {'time': '2026-12-%02dT%02d:%02d:00Z' % (day, h, 10 * j), 'title': 'Headline %d %d %d' % (day, h, j),
                                    'rating': ['up', 'down', 'neutral', 'upgrade'][j], 'symbols': syms}))
    for day in range(6, 18):
        with open(os.path.join(news, '2026-12-%02d.jsonl' % day), 'w') as f:
            for n, (dd, it) in enumerate(items):
                if dd == day:
                    f.write(json.dumps(it) + '\n')
                    if n % 3 == 0:   # given twice, the second time corrected (one item: the same id)
                        one = dict(it, id='n%d' % n)
                        f.write(json.dumps(one) + '\n' + json.dumps(dict(one, title=it['title'] + ' corrected', rating='down')) + '\n')
                elif dd == day - 1 and n % 6 == 0:   # given again the next day
                    f.write(json.dumps(dict(it, id='n%d' % n)) + '\n')
            f.write('not json\n')
    # Standalone (OOA_STANDALONE=1): its own Alpaca ideas and news under the OOA data folder
    ideas = os.path.join(d, 'ooa', 'ideas')
    os.makedirs(ideas, exist_ok=True)
    json.dump({'most_actives': [{'symbol': 'NVDA', 'volume': 1000}, {'symbol': 'SYN'}], 'gainers': [{'symbol': 'ABC', 'percent_change': 12.5}],
               'losers': []}, open(os.path.join(ideas, 'alpaca_ideas.json'), 'w'))
    anews = os.path.join(d, 'ooa', 'news', 'alpaca', 'items')
    os.makedirs(anews, exist_ok=True)
    for day in range(6, 18):
        with open(os.path.join(anews, '2026-12-%02d.jsonl' % day), 'w') as f:
            for h in (14, 18):
                f.write(json.dumps({'time': '2026-12-%02dT%02d:00:00Z' % (day, h), 'title': 'Alpaca headline %d %d' % (day, h),
                                    'symbols': ['SYN', 'NVDA'][: 1 + h % 2]}) + '\n')
    return osa, os.path.join(d, 'ooa')


# The price checklist's title differs between ooa_prod and its public copy
CHECKLIST = re.compile(rb'bars: the \w+ checklist \(')


def same_file(a, b):
    if filecmp.cmp(a, b, shallow=False):
        return True
    x, y = (CHECKLIST.sub(b'bars: the checklist (', open(f, 'rb').read()) for f in (a, b))
    return x == y


def same_tree(a, b):
    """'' when the folders hold the same files with the same bytes, else the first difference."""
    for root, dirs, files in os.walk(a):
        rel = os.path.relpath(root, a)
        other = os.path.join(b, rel)
        if not os.path.isdir(other):
            return 'missing folder ' + rel
        if sorted(dirs) != sorted(d for d in os.listdir(other) if os.path.isdir(os.path.join(other, d))) or \
                sorted(files) != sorted(f for f in os.listdir(other) if os.path.isfile(os.path.join(other, f))):
            return 'different entries in ' + rel
        for f in files:
            if not same_file(os.path.join(root, f), os.path.join(other, f)):
                return 'file differs: ' + os.path.join(rel, f)
    return ''


def main(argv):
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    ooa, d, n = argv[1], os.path.abspath(argv[2]), int(argv[3]) if len(argv) > 3 else 24
    os.makedirs(d, exist_ok=True)
    osa, ooa_data = fixtures(d)
    env = dict(os.environ, OSA_DATA=osa, OOA_DATA=ooa_data, PYTHONPATH=PY)
    rnd = random.Random(20261207)
    total = same = files = 0
    bad = []
    for i in range(n):
        traders = [trader(rnd, j) for j in range(rnd.randint(2, 5))]
        cfg = os.path.join(d, 'traders%d.json' % i)
        json.dump({'traders': traders}, open(cfg, 'w'))
        seed = os.path.join(d, 'seed%d' % i)
        shutil.rmtree(seed, ignore_errors=True)
        for t in traders:
            seed_folder(rnd, os.path.join(seed, t['name']), t)
        exps = ['2026-12-11', '2026-12-18'] + (['2026-12-24'] if rnd.random() < .6 else []) + (['2027-01-15'] if rnd.random() < .3 else [])
        spot = rnd.choice([50, 100, 250])
        strikes = ','.join('%g' % round(spot * (1 + 0.05 * k), 2) for k in range(-4, 5))
        args = ['--config', cfg, '--data', 'synthetic:%d' % rnd.randint(1, 10 ** 6), '--spot', str(spot), '--vol', rnd.choice(['0.2', '0.35', '0.6']),
                '--days', str(rnd.randint(2, 8)), '--expiries', ','.join(exps), '--strikes', strikes]
        if rnd.random() < .2:
            args += ['--until', '2026-12-09T12:00:00']
        elif i % 4 == 3:   # Christmas week: 12/24 closes at 1:00 PM
            args += ['--start', '2026-12-21']
            args[args.index('--expiries') + 1] = '2026-12-24,2026-12-31'
        out = os.path.join(d, 'out')
        results = {}
        env_i = dict(env, OOA_STANDALONE='1') if i % 3 == 2 else env   # a third standalone (own ideas and news)
        bars, hidden = os.path.join(osa, 'all_stocks', 'SYN'), os.path.join(osa, 'all_stocks', '_SYN')
        if i % 3 == 1:   # no all_stocks bars: the history comes from OSA's market feed (SPY, QQQ live)
            os.rename(bars, hidden)
        for side, cmd in (('cpp', [ooa, 'traders', 'run']), ('py', [sys.executable, '-m', 'ooa.agents.traders', 'run'])):
            shutil.rmtree(out, ignore_errors=True)
            shutil.copytree(seed, out)
            r = subprocess.run(cmd + args + ['--out', out], capture_output=True, text=True, env=env_i, cwd=d, timeout=1800)
            sb = subprocess.run(cmd[:-1] + ['scoreboard', '--dir', out], capture_output=True, text=True, env=env, cwd=d)
            dest = os.path.join(d, '%s%d' % (side, i))
            shutil.rmtree(dest, ignore_errors=True)
            shutil.move(out, dest)
            results[side] = (r.returncode, r.stdout, r.stderr, sb.stdout, dest)
        if os.path.isdir(hidden):
            os.rename(hidden, bars)
        c, p = results['cpp'], results['py']
        total += 1
        why = ''
        if c[:4] != p[:4]:
            why = 'output: cpp rc %d %r / python rc %d %r' % (c[0], (c[1] + c[2])[-300:], p[0], (p[1] + p[2])[-300:])
        else:
            why = same_tree(c[4], p[4]) or same_tree(p[4], c[4])
        files += sum(len(f) for _, _, f in os.walk(c[4]))
        if why:
            bad.append(i)
            if len(bad) <= 4:
                print('MISMATCH scenario %d: %s' % (i, why))
        else:
            same += 1
            shutil.rmtree(p[4], ignore_errors=True)
            shutil.rmtree(c[4], ignore_errors=True)
    # kill / resume
    for cmd in ([ooa, 'traders'], [sys.executable, '-m', 'ooa.agents.traders']):
        kd = os.path.join(d, 'kill_' + ('cpp' if cmd[0] == ooa else 'py'))
        os.makedirs(os.path.join(kd, 'x'), exist_ok=True)
        a = subprocess.run(cmd + ['kill', 'x', '--dir', kd, '--reason', 'by the gate'], capture_output=True, text=True, env=env, cwd=d).stdout
        k = open(os.path.join(kd, 'x', 'KILL')).read()
        b = subprocess.run(cmd + ['resume', 'x', '--dir', kd], capture_output=True, text=True, env=env, cwd=d).stdout
        results[cmd[0]] = (a, k, b, os.path.exists(os.path.join(kd, 'x', 'KILL')))
    total += 1
    if results[ooa] == results[sys.executable]:
        same += 1
    else:
        bad.append('kill/resume')
        print('MISMATCH kill/resume: %r %r' % (results[ooa], results[sys.executable]))
    print('traders parity: %d scenarios (%d files), %d byte-identical, %d differ' % (total, files, same, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
