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
            out[norm(os.path.relpath(p, d))] = open(p, 'rb').read()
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
             ['promote', 'cond'], ['remove', 'cond'], ['remove', 'p_dir'], ['promote', 'ghost'], ['list'], ['scoreboard'], ['bogus']]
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
            json.dump({'production': cores[0][0]}, open(os.path.join(root, 'registry.json'), 'w'))
            r1 = run(side, ooa, ['host', '--root', root] + data, env, d)
            p = os.path.join(root, cores[edit][0], 'core.json')
            m = json.load(open(p))
            m['every_min'] = 25
            m['description'] = 'edited'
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
