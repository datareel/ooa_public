#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The model cores parity gate (port step 5d): ooa_prod's `ooa cores ...` and `python3 -m ooa.agents.cores_cli ...`
on the same roots, one after the other in the same folder:

  1. the registry commands (presets, add from a preset / a file / with flags, refusals, list, show, enable,
     disable, promote, remove), their output and exit codes and the root's files;
  2. the host replaying a synthetic day for 2-4 cores (stub styles and the scripted model), then a second host run
     on the same root after a core.json edit (journals resumed, open entries restored, the edit applied), the
     core folders byte-identical (host.json / host.log / host.lock hold wall clock times and pids: not compared);
  3. the site and admin exports of the same roots, with process manager fixtures (generated_* times dropped).

    cores_cases.py run OOA_BIN DIR [N]    N host scenarios (default 6)

Exit 0 all identical, 1 otherwise.
"""
import json
import os
import random
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PY = os.path.join(HERE, '..', '..')
sys.path.insert(0, PY)
from ooa.parity.traders_cases import fixtures, same_tree  # noqa: E402

STAMP = re.compile(r'\d{8}-\d{6}')
CHANGED = re.compile(rb'"time":"[^"]*"')
PID = re.compile(r'\(pid \d+\)')


def norm(s):
    return PID.sub('(pid N)', STAMP.sub('STAMP', s))


def run(side, ooa, args, env, cwd):
    cmd = [ooa, 'cores'] if side == 'cpp' else [sys.executable, '-m', 'ooa.agents.cores_cli']
    r = subprocess.run(cmd + args, capture_output=True, text=True, env=env, cwd=cwd, timeout=3600)
    return r.returncode, norm(r.stdout), norm(r.stderr)


def tree_files(d, skip=('host.json', 'host.log', 'host.lock')):
    out = {}
    for root, dirs, files in os.walk(d):
        for f in files:
            if f in skip:
                continue
            p = os.path.join(root, f)
            b = open(p, 'rb').read()
            out[norm(os.path.relpath(p, d))] = CHANGED.sub(b'"time":"T"', b) if f == 'changes.jsonl' else b
    return out


def scripted():
    return {'backend': 'command', 'command': ['python3', '-I', os.path.join(HERE, 'fake_model.py'), '{context_file}', '{decision_file}'],
            'model': 'scripted', 'timeout_sec': 60}


def main(argv):
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    ooa, d, n = argv[1], os.path.abspath(argv[2]), int(argv[3]) if len(argv) > 3 else 6
    os.makedirs(d, exist_ok=True)
    osa, ooa_data = fixtures(d)
    env = dict(os.environ, OSA_DATA=osa, OOA_DATA=ooa_data, PYTHONPATH=PY)
    env.pop('OOA_REPO', None)
    presets = os.path.join(d, 'presets.json')
    json.dump({'traders': [{'name': 'p_dir', 'model': {'backend': 'stub', 'style': 'directional'}, 'underlyings': ['SYN'],
                            'limits': {'min_open_interest': 0, 'min_volume': 0}},
                           {'name': 'p_scripted', 'model': scripted(), 'underlyings': ['SYN'], 'every_min': 45},
                           {'name': 'p_nounder', 'model': {'backend': 'stub'}}, 'not an object']}, open(presets, 'w'))
    manifest = os.path.join(d, 'm.json')
    json.dump({'model': {'backend': 'stub', 'style': 'premium'}, 'underlyings': ['SYN'], 'every_min': 60, 'account_type': 'margin',
               'limits': {'min_open_interest': 0, 'min_volume': 0, 'allow_unknown_liquidity': True}}, open(manifest, 'w'))
    open(os.path.join(d, 'traders_file.json'), 'w').write('{"traders": []}')
    open(os.path.join(d, 'broken.json'), 'w').write('{broken')
    total = same = 0
    bad = []

    def check(tag, a, b):
        nonlocal total, same
        total += 1
        if a == b:
            same += 1
        else:
            bad.append(tag)
            if len(bad) <= 5:
                print('MISMATCH %s:\n  cpp    %r\n  python %r' % (tag, str(a)[:700], str(b)[:700]))

    # 1. the registry commands
    P = ['--presets', presets]
    steps = [['presets'] + P, ['list'], ['add', 'p_dir'] + P, ['add', 'p_dir'] + P, ['add', 'bad name'] + P, ['add', '_x'] + P,
             ['add', 'nope'] + P, ['add', 'p_nounder'] + P, ['add', 'cond', '--file', manifest, '--description', 'Condors', '--cash', '50000'],
             ['add', 'tf', '--file', os.path.join(d, 'traders_file.json')], ['add', 'br', '--file', os.path.join(d, 'broken.json')],
             ['add', 'sc', '--preset', 'p_scripted', '--underlyings', 'SYN,XYZ', '--disabled'] + P,
             ['list'], ['show', 'cond'], ['show', 'ghost'], ['disable', 'cond'], ['enable', 'sc'], ['enable', 'ghost'],
             ['promote', 'cond'], ['remove', 'cond'], ['remove', 'p_dir'], ['promote', 'ghost'], ['list'], ['scoreboard'], ['bogus'],
             ['set', 'cond', 'every_min=five'], ['set', 'cond', 'every_min=45', 'flat_by=15:45', 'limits.max_open_contracts=20'],
             ['set', 'cond', 'limits.max_open_contracts=80'], ['set', 'cond', 'limits.max_open_contracts=80', '--allow-looser'],
             ['set', 'cond', 'limits.max_open_contracts=null', '--allow-looser'], ['set', 'cond', 'every_mins=5'], ['set', 'cond', 'every_min=45'],
             ['set', 'cond', 'underlyings=["SYN","XYZ"]', 'last_entry=null', 'credit_stop_max_ratio=1.5'], ['set', 'cond', 'name=x'],
             ['set', 'cond', 'a..b=1'], ['set', 'cond', 'nokey'], ['set', 'cond'], ['set', 'ghost', 'every_min=5'], ['show', 'cond'],
             ['check'], ['check', 'cond'], ['check', '--file', manifest], ['check', '--file', os.path.join(d, 'broken.json')]]
    # One wrong or odd setting at a time: the same verdict and words from both
    ODD = {'every_min': [0, 2.5, 'x', 1441, True, None], 'flat_by': ['25:00', 9, '9:45'], 'last_entry': ['2pm'], 'enabled': ['yes'], 'underlyings': [
        'SYN', [], ['syn'], [5], ['SYN', 'SYN']], 'windows': ['x', ['9-16'], ['15:00-10:00'], [], [5]], 'starting_cash': ['0', 'x', -5, 25000.5, '1e9'],
        'account_type': ['both', 5], 'exit_style': ['slow'], 'tp_sl_basis': ['x'], 'model': [7, {'backend': 'magic'}, {'timeout': 5},
        {'backend': 'command'}, {'backend': 'command', 'command': []}, {'backend': 'stub', 'style': 5}, {'backend': 'api', 'key_file': 'x'}, {}],
        'prompt_notes': [[1], 'one', 5], 'limits': [5, {'max_open_contract': 5}, {'max_daily_loss': 'lots'}, {'max_open_contracts': -1},
        {'max_period_premium': '-1'}, {'premium_period_months': 2}, {'long_options_only': 'x'}, {'max_margin_pct': 1000}],
        'far_chain': [5, {}, {'right': 'x'}, {'min_days': 90, 'max_days': 30}, {'min_otm_pct': -1}, {'right': 'put', 'more': 1}],
        'exit_walk_steps': [0, 99], 'exit_walk_sec': [0], 'credit_stop_max_ratio': [-1, 'x'], 'chain_expiries': [0, 1000], 'chain_strikes': [0, 'x'],
        'max_days': [0, 5000], 'max_cost_usd_per_day': [-1, 'x'], 'broker': ['x', 5], 'typo': [1], 'removed': ['x'], 'technicals': [1],
        'combo_width_cap': ['x'], 'ai_policy': ['x'], 'description': [5], 'public_name': [5], 'owner': ['x']}
    base = json.load(open(manifest))
    for k in sorted(ODD):
        for v in ODD[k]:
            f = os.path.join(d, 'odd_%d.json' % len(steps))
            json.dump(dict(base, **{k: v}), open(f, 'w'))
            steps.append(['check', '--file', f])
    # The host's own settings (no host runs)
    steps += [['host-show'], ['host-set', 'poll_seconds=20', 'feed=indicative'], ['host-show'], ['host-set', 'poll_seconds=0'],
              ['host-set', 'no_such=1'], ['host-set', 'max_quote_age_sec=0'], ['host-set', 'max_quote_age_sec=90', '--allow-looser'],
              ['host-set', 'strike_pct=1'], ['host-set', 'feed=sip'], ['host-set', 'fees=/no/such/file'], ['host-set', 'poll_seconds=null'],
              ['host-set', 'max_quote_age_sec=null'], ['host-set', 'snapshot_sec=often'], ['host-set', 'db_min_free_gb=12.5', 'rescan_sec=2'],
              ['host-set'], ['host-set', 'x'], ['host-show'], ['reload-keys']]
    root = os.path.join(d, 'reg', 'cores')
    outs = {}
    for side in ('cpp', 'py'):
        shutil.rmtree(os.path.join(d, 'reg'), ignore_errors=True)
        res = [run(side, ooa, s + ['--root', root], env, d) for s in steps]
        open(os.path.join(root, 'broken_core_dir_marker'), 'w').close()
        os.makedirs(os.path.join(root, 'bad'), exist_ok=True)
        open(os.path.join(root, 'bad', 'core.json'), 'w').write('[1]')
        res.append(run(side, ooa, ['list', '--root', root], env, d))
        res.append(run(side, ooa, ['promote', 'bad', '--root', root], env, d))
        outs[side] = (res, tree_files(root))
    for i, s in enumerate(steps + [['list (broken core)'], ['promote bad']]):
        check('registry %s' % ' '.join(s[:2]), outs['cpp'][0][i], outs['py'][0][i])
    check('registry files', outs['cpp'][1], outs['py'][1])

    # 2. the host, twice per root, then 3. the exports
    rnd = random.Random(20261208)
    for i in range(n):
        cores = []
        for j in range(rnd.randint(2, 4)):
            m = {'underlyings': ['SYN'], 'every_min': rnd.choice([20, 30, 60]),
                 'model': scripted() if rnd.random() < .5 else {'backend': 'stub', 'style': rnd.choice(['directional', 'premium'])},
                 'limits': {'min_open_interest': 0, 'min_volume': 0, 'max_margin_pct': 90, 'allow_unknown_liquidity': True}}
            if rnd.random() < .4:
                m['ai_policy'] = True
            if rnd.random() < .3:
                m['account_type'] = 'cash'
            if rnd.random() < .2:
                m['windows'] = ['09:30-16:15']
            if rnd.random() < .5:
                m.update({'exit_style': 'mid_walk', 'tp_sl_basis': 'mid', 'combo_width_cap': True, 'flat_by': rnd.choice(['', '15:45'])})
            if rnd.random() < .3:
                m['limits']['max_period_premium'] = '2000'
            cores.append(('c%d' % j, m))
        exps = ['2026-12-11', '2026-12-18'] + (['2026-12-24'] if rnd.random() < .6 else [])
        spot = rnd.choice([50, 100, 250])
        data = ['--data', 'synthetic:%d' % rnd.randint(1, 10 ** 6), '--spot', str(spot), '--days', str(rnd.randint(2, 5)),
                '--expiries', ','.join(exps), '--strikes', ','.join('%g' % round(spot * (1 + 0.05 * k), 2) for k in range(-4, 5)),
                '--rescan-sec', '100000']
        exps2 = [e for e in exps if e >= '2026-12-11'][1:] + ['2027-01-15']   # the second day: later expiries
        data2 = ['--data', 'synthetic:%d' % rnd.randint(1, 10 ** 6), '--start', '2026-12-10', '--spot', str(spot), '--days',
                 str(rnd.randint(2, 4)), '--expiries', ','.join(exps2), '--strikes', data[9], '--rescan-sec', '100000']
        edit = rnd.randrange(len(cores))
        work = os.path.join(d, 'h%d' % i)
        res = {}
        for side in ('cpp', 'py'):
            shutil.rmtree(work, ignore_errors=True)
            root = os.path.join(work, 'cores')
            os.makedirs(root)
            for name, m in cores:
                os.makedirs(os.path.join(root, name))
                json.dump(m, open(os.path.join(root, name, 'core.json'), 'w'), indent=2)
                if name == 'c1':   # edited while no host ran: on record in changes.jsonl
                    json.dump(dict(m, every_min=15, limits=dict(m['limits'], max_open_contracts=2)), open(os.path.join(root, name, 'core.applied.json'), 'w'))
            json.dump({'production': cores[0][0]}, open(os.path.join(root, 'registry.json'), 'w'))
            r1 = run(side, ooa, ['host', '--root', root] + data, env, d)
            p = os.path.join(root, cores[edit][0], 'core.json')
            m = json.load(open(p))
            m['every_min'] = 25
            m['description'] = 'edited'
            if edit == 1:
                m['enabled'] = False   # drains when its journal still holds something, else it does not start
            json.dump(m, open(p, 'w'), indent=2)
            r2 = run(side, ooa, ['host', '--root', root] + data2, env, d)
            res[side] = (r1, r2, tree_files(root))
            dest = os.path.join(d, 'h%d_%s' % (i, side))
            shutil.rmtree(dest, ignore_errors=True)
            shutil.move(work, dest)
        check('host %d first run' % i, res['cpp'][0], res['py'][0])
        check('host %d second run' % i, res['cpp'][1], res['py'][1])
        check('host %d core folders' % i, res['cpp'][2], res['py'][2])
        # the exports of the C++ root, by both
        root = os.path.join(d, 'h%d_cpp' % i, 'cores')
        data_dir = os.path.dirname(root)
        os.makedirs(os.path.join(data_dir, 'var', 'ooa_manager'), exist_ok=True)
        json.dump({'state': 'running', 'host_pid': 1}, open(os.path.join(data_dir, 'var', 'ooa_manager', 'status.json'), 'w'))
        if i % 2:
            open(os.path.join(data_dir, 'var', 'ooa_manager', 'PAUSE'), 'w').close()
        os.makedirs(os.path.join(data_dir, 'logs'), exist_ok=True)
        open(os.path.join(data_dir, 'logs', 'ooa_manager.log'), 'w').write('\n'.join('manager line %d' % k for k in range(60)) + '\n')
        for day in ('20261203', '20261204'):
            open(os.path.join(data_dir, 'logs', 'ooa_cores_host_%s.log' % day), 'w').write('host %s\n' % day)
        json.dump({'window': '09:30-16:15', 'holidays': ['2026-12-25']}, open(os.path.join(data_dir, 'etc_tmp.json'), 'w'))
        os.makedirs(os.path.join(data_dir, 'etc'), exist_ok=True)
        shutil.move(os.path.join(data_dir, 'etc_tmp.json'), os.path.join(data_dir, 'etc', 'ooa_manager.json'))
        ex = {}
        for side in ('cpp', 'py'):
            out = os.path.join(d, 'ex_%s' % side)
            shutil.rmtree(out, ignore_errors=True)
            a = run(side, ooa, ['site', '--root', root, '--out', out, '--max-trades', '50', '--max-runs', '7'], env, d)
            b = run(side, ooa, ['admin', '--root', root, '--out', out + '/admin'], env, d)
            files = []
            for f in ('ooa_site.json', 'admin/ooa_admin.json'):
                t = open(os.path.join(out, f)).read() if os.path.exists(os.path.join(out, f)) else ''
                files.append(re.sub(r'\n "generated_(utc|epoch)": [^\n]*', '', t))
            ex[side] = (a[0], a[1].replace(out, 'OUT'), b[0], b[1].replace(out, 'OUT'), files)
        check('exports %d' % i, ex['cpp'], ex['py'])
        if not [b for b in bad if str(b).startswith('host %d' % i)]:
            shutil.rmtree(os.path.join(d, 'h%d_py' % i), ignore_errors=True)
    print('cores parity: %d checks (registry commands, %d host scenarios run twice, exports), %d byte-identical, %d differ'
          % (total, n, same, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
