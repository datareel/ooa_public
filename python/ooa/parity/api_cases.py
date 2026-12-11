#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The HTTP API parity gate (port step 6a): ooa_prod's `ooa run --api-port 0 --web DIR` and
`python3 -m ooa.trading.run ... --api-port 0 --web DIR` serve the same replay; the same requests (every GET endpoint,
orders / previews / cancels / replaces, bad bodies, static files) must get byte-identical HTTP responses (status
line, headers, body), and the journals and the summary lines must be byte-identical after the hold ends.

    api_cases.py run OOA_BIN DIR [N]     N scenarios (default 40; session_cases.py's markets and orders)

Exit 0 all identical, 1 otherwise.
"""
import json
import os
import random
import signal
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PY = os.path.join(HERE, '..', '..')
sys.path.insert(0, PY)
from ooa.parity.session_cases import scenario  # noqa: E402


def raw(port, method, target, body='', headers=None):
    """The raw HTTP answer; headers: extra header lines, Host / Content-Type replaced when given ({PORT} = the port)."""
    b = body.encode()
    h = {'Host': '127.0.0.1', 'Content-Type': 'application/json'}
    h.update({k: v.replace('{PORT}', str(port)) if v is not None else None for k, v in (headers or {}).items()})
    lines = ''.join('%s: %s\r\n' % (k, v) for k, v in h.items() if v is not None)
    c = socket.create_connection(('127.0.0.1', port), timeout=30)
    c.sendall(('%s %s HTTP/1.1\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n' % (method, target, lines, len(b))).encode() + b)
    data = b''
    while True:
        chunk = c.recv(65536)
        if not chunk:
            break
        data += chunk
    c.close()
    return data


def requests(rnd, args):
    a = dict(zip(args[::2], args[1::2]))
    exps = a['--expiries'].split(',')
    strikes = [float(k) for k in a['--strikes'].split(',')]
    sym = lambda: 'SYN%s%s%08d' % (rnd.choice(exps)[2:].replace('-', ''), rnd.choice('CP'), int(round(rnd.choice(strikes) * 1000)))  # noqa: E731
    gets = ['/api/account', '/api/pnl', '/api/clock', '/api/positions', '/api/orders', '/api/greeks', '/api/history', '/api/attribution',
            '/api/activity', '/api/payoff', '/api/chain?underlying=SYN', '/api/chain?underlying=XYZ', '/api/chain', '/api/surface?underlying=SYN',
            '/api/surface?underlying=NOPE', '/api/whatif', '/api/whatif?spot=-20,0,7.5&vol=0,10&days=3', '/api/whatif?spot=abc,5x&days=1e1',
            '/api/nope', '/', '/index.html', '/style.css', '/missing.js', '/../etc/passwd', '/api/quote?symbol=BAD']
    out = []
    for _ in range(rnd.randint(25, 45)):
        k = rnd.random()
        if k < .45:
            g = rnd.choice(gets + ['/api/quote?symbol=' + sym(), '/api/quote?symbol=' + sym().replace('SYN', 'SYN%20')])
            out.append(('GET', g, ''))
        elif k < .7:
            body = {'symbol': sym(), 'intent': rnd.choice(['BTO', 'STO', 'STC', 'BTC']), 'qty': rnd.choice([1, 2, 3, 2.7, '1'])}
            if rnd.random() < .4:
                body['type'], body['limit'] = 'limit', rnd.choice([0.05, 1.25, '2.5', 'x'])
            if rnd.random() < .2:
                body['tif'] = rnd.choice(['GTC', 'IOC'])
            if rnd.random() < .3:
                body = {'legs': [{'symbol': sym(), 'intent': 'BTO', 'ratio': 1}, {'symbol': sym(), 'intent': 'STO'}],
                        'qty': rnd.choice([1, 2]), 'limit': rnd.choice([None, 1.1, -0.5])}
            if rnd.random() < .2:
                body['decision'] = {'why': 'api test', 'n': 3, 'nested': {'b': [1, 2.5]}}
            out.append(('POST', rnd.choice(['/api/order', '/api/preview', '/api/preview']), json.dumps(body)))
        elif k < .82:
            out.append(('POST', '/api/cancel', json.dumps({'order_id': rnd.randint(1, 12)})))
        elif k < .94:
            out.append(('POST', '/api/replace', json.dumps({'order_id': rnd.randint(1, 12), 'qty': rnd.choice([0, 1, 4]),
                                                             'limit': rnd.choice([None, 0.1, '0.3', 'bad'])})))
        else:
            out.append(rnd.choice([('POST', '/api/order', 'not json'), ('POST', '/api/cancel', '[1]'), ('POST', '/api/cancel', '{"order_id": "1"}'),
                                   ('POST', '/api/order', '{"symbol": "NOPE", "intent": "BTO", "qty": 1}'), ('PUT', '/api/order', '{}'),
                                   ('POST', '/api/preview', '{"legs": [{"symbol": "BAD"}]}'), ('POST', '/elsewhere', '{}')]))
    # Requests from anything but this host's own programs are refused (Host, Origin, a POST that is not JSON)
    for hdr in ({'Host': 'evil.example'}, {'Host': 'localhost:{PORT}'}, {'Host': '[::1]'}, {'Origin': 'http://evil.example'},
                {'Origin': 'http://127.0.0.1:{PORT}'}, {'Origin': 'null'}, {'Content-Type': 'text/plain'}, {'Host': None}):
        out.insert(rnd.randrange(len(out) + 1), ('POST' if 'Content-Type' in hdr or rnd.random() < .5 else 'GET',
                                                 rnd.choice(['/api/account', '/api/order', '/api/cancel']), '{"order_id": 1}', hdr))
    return out


def serve(cmd, env, reqs):
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    line = p.stdout.readline()
    if not line.startswith('API on http://127.0.0.1:'):
        p.kill()
        return None, 'no API line: %r %r' % (line, p.stderr.read()[:300]), ''
    port = int(line.split(':')[2].rstrip('/\n'))
    deadline = time.time() + 600
    while time.time() < deadline:   # the replay ends with a snapshot line
        acts = json.loads(raw(port, 'GET', '/api/activity').split(b'\r\n\r\n', 1)[1] or b'[]')
        if acts and acts[-1].get('event') == 'snapshot':
            break
        time.sleep(0.1)
    answers = [raw(port, *r) for r in reqs]
    p.send_signal(signal.SIGINT)
    out, err = p.communicate(timeout=600)
    return answers, out, err


def main(argv):
    if len(argv) < 3 or argv[0] != 'run':
        print(__doc__)
        return 64
    ooa, d, n = argv[1], os.path.abspath(argv[2]), int(argv[3]) if len(argv) > 3 else 40
    os.makedirs(d, exist_ok=True)
    web = os.path.join(d, 'web')
    os.makedirs(web, exist_ok=True)
    open(os.path.join(web, 'index.html'), 'w').write('<!doctype html><title>OOA</title>\n')
    open(os.path.join(web, 'style.css'), 'w').write('body { margin: 0 }\n')
    env = dict(os.environ, PYTHONPATH=PY)
    rnd = random.Random(20261209)
    total = same = answers_n = 0
    bad = []
    for i in range(n):
        args = scenario(rnd, d, i)
        reqs = requests(rnd, args)
        res = {}
        for side, cmd in (('cpp', [ooa, 'run']), ('py', [sys.executable, '-m', 'ooa.trading.run'])):
            j = os.path.join(d, 'j%d_%s.jsonl' % (i, side))
            ans, out, err = serve(cmd + args + ['--journal', j, '--api-port', '0', '--web', web, '--hold', '0'], env, reqs)
            res[side] = (ans, out, err, open(j).read() if os.path.exists(j) else '')
        total += 1
        answers_n += len(reqs)
        c, p = res['cpp'], res['py']
        if c == p:
            same += 1
            continue
        bad.append(i)
        if len(bad) <= 3:
            if c[0] is None or p[0] is None:
                print('MISMATCH scenario %d: %r / %r' % (i, c[1:3], p[1:3]))
            elif c[0] != p[0]:
                k = next(k for k in range(len(reqs)) if c[0][k] != p[0][k])
                print('MISMATCH scenario %d request %d %s %s %s:\n  cpp    %r\n  python %r' % (i, k, reqs[k][0], reqs[k][1], str(reqs[k][2:])[:200],
                                                                                         c[0][k][:900], p[0][k][:900]))
            else:
                print('MISMATCH scenario %d after the hold: stdout %r / %r, journals equal %s' % (i, c[1], p[1], c[3] == p[3]))
    print('api parity: %d scenarios, %d requests, %d byte-identical scenarios, %d differ' % (total, answers_n, same, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
