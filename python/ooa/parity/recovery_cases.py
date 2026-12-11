#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The recovery and report parity gate (port step 5a): ooa_prod's `ooa recover` and `ooa report` against
ooa.trading.recovery and ooa.trading.report on the same journals; stdout and exit codes must be byte-identical.

    recovery_cases.py run OOA_BIN DIR [N]    N session scenarios (default 150, session_cases.py's generator), each
                                             journal as written plus damaged copies

The damaged copies are what a restart meets: cut after a random line (no snapshot yet, or an older one), a torn last
line (a crash mid-write), a dropped fill or settlement (the books no longer match the snapshot), a changed snapshot
cash, a snapshot position removed, no start record, blank and CR-ended lines. Exit 0 all identical, 1 otherwise.
"""
import io
import os
import random
import subprocess
import sys
from contextlib import redirect_stdout, redirect_stderr

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
from ooa.parity.session_cases import scenario  # noqa: E402
from ooa.trading import recovery, report  # noqa: E402


def damaged(rnd, text):
    lines = text.split('\n')[:-1]
    out = [('as_written', text)]
    if len(lines) > 2:
        k = rnd.randint(1, len(lines) - 1)
        out.append(('cut_%d' % k, '\n'.join(lines[:k]) + '\n'))
        last = lines[k]
        out.append(('torn_%d' % k, '\n'.join(lines[:k]) + '\n' + last[:rnd.randint(1, max(1, len(last) - 1))]))
    for ev in ('"event": "fill"', '"event": "exercise"', '"event": "assignment"', '"event": "expired_worthless"',
               '"event": "early_assignment"'):
        idx = [i for i, l in enumerate(lines) if ev in l]
        if idx:
            i = rnd.choice(idx)
            out.append(('drop_%d' % i, '\n'.join(lines[:i] + lines[i + 1:]) + '\n'))
    snaps = [i for i, l in enumerate(lines) if '"event": "end_of_day"' in l or '"event": "snapshot"' in l]
    if snaps:
        i = snaps[-1]
        l = lines[i]
        a = l.find('"cash": ')
        if a >= 0:
            b = a + 8
            e = b
            while e < len(l) and l[e] in '-0123456789.':
                e += 1
            out.append(('cash_%d' % i, '\n'.join(lines[:i] + [l[:b] + '1' + l[b:]] + lines[i + 1:]) + '\n'))
        p = l.find('{"instrument"')
        if p >= 0:
            q = l.find('}', p)
            cut = l[:p] + l[q + 1:].lstrip(', ')
            out.append(('pos_%d' % i, '\n'.join(lines[:i] + [cut.replace('[, ', '[').replace(', ]', ']')] + lines[i + 1:]) + '\n'))
    out.append(('no_start', '\n'.join(l for l in lines if '"event": "start"' not in l) + '\n'))
    out.append(('blank_cr', '\n'.join(l + ('\r' if j % 3 == 0 else '') + ('\n' if j % 4 == 0 else '')
                                      for j, l in enumerate(lines)) + '\n'))
    return out


def python_cli(mod, path):
    o, e = io.StringIO(), io.StringIO()
    with redirect_stdout(o), redirect_stderr(e):
        rc = mod.main(['--journal', path])
    return rc, o.getvalue(), e.getvalue()


def main(argv):
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    ooa, d, n = argv[1], argv[2], int(argv[3]) if len(argv) > 3 else 150
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(20261205)
    total = same = 0
    lines = 0
    bad = []
    for i in range(n):
        args = scenario(rnd, d, i)
        cj = os.path.join(d, 'j%d.jsonl' % i)
        subprocess.run([ooa, 'run'] + args + ['--journal', cj], capture_output=True)
        if not os.path.exists(cj):
            continue
        for tag, text in damaged(rnd, open(cj).read()):
            path = os.path.join(d, 'j%d_%s.jsonl' % (i, tag))
            with open(path, 'w', newline='') as f:
                f.write(text)
            lines += text.count('\n')
            for cmd, mod in (('recover', recovery), ('report', report)):
                total += 1
                c = subprocess.run([ooa, cmd, '--journal', path], capture_output=True, text=True)
                p = python_cli(mod, path)
                if (c.returncode, c.stdout, c.stderr) == p:
                    same += 1
                else:
                    bad.append((path, cmd))
                    if len(bad) <= 4:
                        print('MISMATCH %s %s\n  cpp    rc %d %r %r\n  python rc %d %r %r' % (
                            cmd, path, c.returncode, c.stdout[:600], c.stderr[:200], p[0], p[1][:600], p[2][:200]))
    for cmd, mod in (('recover', recovery), ('report', report)):    # a missing journal
        total += 1
        path = os.path.join(d, 'missing.jsonl')
        c = subprocess.run([ooa, cmd, '--journal', path], capture_output=True, text=True)
        if (c.returncode, c.stdout, c.stderr) == python_cli(mod, path):
            same += 1
        else:
            bad.append((path, cmd))
            print('MISMATCH %s on a missing journal: cpp rc %d %r' % (cmd, c.returncode, c.stderr))
    print('recovery/report parity: %d runs (%d journal lines), %d byte-identical, %d differ' % (total, lines, same, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
