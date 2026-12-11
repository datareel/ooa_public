#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""
ooa_standalone_feeds.py: OOA's own data sources for a node apart from OSA (the owner, 12/03/2026: "if on its own node it
would be paying for its own feeds running apart from OSA altogether"; built disabled). With OOA_STANDALONE=1,
automate/ooa_cores.sh host runs this instead of the OSA readers, and the cores host and the AI cores read its files
instead of OSA's. Every call is a read-only GET on OOA's own Alpaca account (APCA_API_KEY_ID / APCA_API_SECRET_KEY;
never printed or written): from the first line of standard input with --keys-stdin (`ooa keys exec --stdin`, so the
keys are in no process's environment), else from the environment.

  ooa_standalone_feeds.py news            Alpaca news (every symbol) since the last run ->
                                          $OOA_DATA/news/alpaca/items/<UTC day>.jsonl (the OSA news item shape:
                                          id, symbols, time, title, summary, url, source) and news/alpaca/cursor.json
  ooa_standalone_feeds.py ideas           Alpaca's most actives and top movers -> $OOA_DATA/ideas/alpaca_ideas.json
  ooa_standalone_feeds.py oi [SYM ...]    open interest from Alpaca's option contracts (default: the cores'
                                          underlyings) -> $OOA_DATA/standalone/all_stocks/<SYM>/<SYM>_options_<ts>.csv
                                          (contractSymbol, openInterest: the shape the host's OI loader reads; the
                                          3 newest kept per name)

  ooa_standalone_feeds.py loop [--keys-stdin]
                                          news and ideas every OOA_NEWS_EVERY (120) seconds, open interest every
                                          OOA_OI_EVERY (21600) seconds, until stopped (automate/ooa_cores.sh host)

Exit 0 = written. Rules-based research, not financial advice.
"""
import datetime
import glob
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request

DATA = os.environ.get('OOA_DATA') or os.path.join(os.path.expanduser('~'), 'ooa_data')
MARKET = os.environ.get('APCA_DATA_URL', 'https://data.alpaca.markets')
# Options contracts (reference data, read only) from the paper host by default: OOA never needs the live
# trading host (handoff 12/10); APCA_API_BASE_URL overrides
TRADING = os.environ.get('APCA_API_BASE_URL', 'https://paper-api.alpaca.markets')


KEYS = {}      # from --keys-stdin; else the environment


def read_keys_stdin(stdin=None):
    """{"keys": {NAME: VALUE}} on the first line of standard input (ooa keys exec --stdin)."""
    line = (stdin or sys.stdin).readline()
    try:
        j = json.loads(line) if line.strip() else None
    except ValueError:
        j = None
    if not (isinstance(j, dict) and isinstance(j.get('keys'), dict)):
        print('ooa_standalone_feeds: --keys-stdin: the first line of standard input is not {"keys": {...}}',
              file=sys.stderr)
        sys.exit(2)
    KEYS.clear()
    KEYS.update({str(k): str(v) for k, v in j['keys'].items()})


def headers():
    src = KEYS if KEYS else os.environ
    k, s = src.get('APCA_API_KEY_ID', ''), src.get('APCA_API_SECRET_KEY', '')
    if not k or not s:
        print('ooa_standalone_feeds: the Alpaca keys were not handed over (--keys-stdin) and are not in the environment',
              file=sys.stderr)
        sys.exit(2)
    return {'APCA-API-KEY-ID': k, 'APCA-API-SECRET-KEY': s, 'user-agent': 'ooa_standalone_feeds'}


def get(url, params):
    q = urllib.parse.urlencode({k: v for k, v in params.items() if v not in (None, '')})
    req = urllib.request.Request(url + ('?' + q if q else ''), headers=headers())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return json.loads(r.read().decode('utf-8', 'replace'))
    except urllib.error.HTTPError as e:
        raise SystemExit('ooa_standalone_feeds: HTTP %d from %s' % (e.code, url))
    except (urllib.error.URLError, OSError, ValueError) as e:
        raise SystemExit('ooa_standalone_feeds: %s: %s' % (url, str(e)[:200]))


def write_atomic(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = '%s.tmp%d' % (path, os.getpid())
    with open(tmp, 'w') as f:
        f.write(text)
    os.replace(tmp, path)


def news():
    root = os.path.join(DATA, 'news', 'alpaca')
    cur_file = os.path.join(root, 'cursor.json')
    try:
        cursor = json.load(open(cur_file)).get('since')
    except (OSError, ValueError):
        cursor = None
    now = datetime.datetime.now(datetime.timezone.utc)
    since = cursor or (now - datetime.timedelta(hours=8)).strftime('%Y-%m-%dT%H:%M:%SZ')
    token, items, newest = None, [], since
    for _ in range(20):
        d = get(MARKET + '/v1beta1/news', {'start': since, 'limit': 50, 'sort': 'asc', 'page_token': token})
        for n in d.get('news') or []:
            t = n.get('created_at') or ''
            items.append({'id': str(n.get('id')), 'symbols': n.get('symbols') or [], 'time': t,
                          'title': n.get('headline') or '', 'summary': (n.get('summary') or '')[:500],
                          'url': n.get('url') or '', 'source': n.get('source') or '', 'api': 'alpaca', 'kind': 'news'})
            newest = max(newest, t)
        token = d.get('next_page_token')
        if not token:
            break
    if items:
        day = now.strftime('%Y-%m-%d')
        os.makedirs(os.path.join(root, 'items'), exist_ok=True)
        with open(os.path.join(root, 'items', day + '.jsonl'), 'a') as f:
            for it in items:
                f.write(json.dumps(it) + '\n')
    # the next run starts one second after the newest item seen
    if newest != since:
        nt = datetime.datetime.strptime(newest[:19], '%Y-%m-%dT%H:%M:%S') + datetime.timedelta(seconds=1)
        newest = nt.strftime('%Y-%m-%dT%H:%M:%SZ')
    write_atomic(cur_file, json.dumps({'since': newest}))
    print('alpaca news: %d items' % len(items))


def ideas():
    a = get(MARKET + '/v1beta1/screener/stocks/most-actives', {'by': 'volume', 'top': 25})
    m = get(MARKET + '/v1beta1/screener/stocks/movers', {'top': 20})
    doc = {'time': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
           'most_actives': [x.get('symbol') for x in a.get('most_actives') or [] if x.get('symbol')],
           'gainers': [{'ticker': x.get('symbol'), 'change_pct': x.get('percent_change')} for x in m.get('gainers') or []],
           'losers': [{'ticker': x.get('symbol'), 'change_pct': x.get('percent_change')} for x in m.get('losers') or []]}
    write_atomic(os.path.join(DATA, 'ideas', 'alpaca_ideas.json'), json.dumps(doc, indent=1))
    print('alpaca ideas: %d most actives, %d gainers' % (len(doc['most_actives']), len(doc['gainers'])))


def cores_underlyings():
    names = set()
    for p in glob.glob(os.path.join(DATA, 'cores', '*', 'core.json')) + glob.glob(os.path.join(DATA, 'cores', '*', 'policy.json')):
        try:
            for u in json.load(open(p)).get('underlyings') or []:
                if isinstance(u, str):
                    names.add(u.upper())
        except (OSError, ValueError):
            pass
    return sorted(names)


def oi(symbols):
    symbols = [s.upper() for s in symbols] or cores_underlyings()
    lte = (datetime.date.today() + datetime.timedelta(days=45)).isoformat()
    stamp = datetime.datetime.now().strftime('%Y%m%d_%H%M%S')
    total = 0
    for sym in symbols:
        rows, token = [], None
        for _ in range(20):
            d = get(TRADING + '/v2/options/contracts', {'underlying_symbols': sym, 'expiration_date_lte': lte,
                                                         'limit': 10000, 'page_token': token})
            for c in d.get('option_contracts') or []:
                if c.get('open_interest') not in (None, ''):
                    rows.append('%s,%s,%s' % (c['symbol'], c['open_interest'], c.get('open_interest_date') or ''))
            token = d.get('next_page_token')
            if not token:
                break
        if not rows:
            continue
        folder = os.path.join(DATA, 'standalone', 'all_stocks', sym)
        write_atomic(os.path.join(folder, '%s_options_%s.csv' % (sym, stamp)),
                     'contractSymbol,openInterest,openInterestDate\n' + '\n'.join(rows) + '\n')
        for old in sorted(glob.glob(os.path.join(folder, '%s_options_*.csv' % sym)))[:-3]:
            os.remove(old)
        total += len(rows)
    print('alpaca open interest: %d contracts for %d names' % (total, len(symbols)))


def loop():
    """news and ideas every OOA_NEWS_EVERY seconds, open interest every OOA_OI_EVERY; one failure never ends it."""
    import time
    last_oi = 0.0
    while True:
        for name, fn in (('news', news), ('ideas', ideas)):
            try:
                fn()
            except SystemExit as e:
                print(e if isinstance(e.code, str) else 'ooa_standalone_feeds: %s exit %s' % (name, e.code),
                      file=sys.stderr)
        if time.time() - last_oi >= float(os.environ.get('OOA_OI_EVERY', '21600')):
            try:
                oi([])
                last_oi = time.time()
            except SystemExit as e:
                print(e if isinstance(e.code, str) else 'ooa_standalone_feeds: oi exit %s' % e.code, file=sys.stderr)
        sys.stdout.flush()
        time.sleep(float(os.environ.get('OOA_NEWS_EVERY', '120')))


def main(argv):
    if '--keys-stdin' in argv:
        argv = [a for a in argv if a != '--keys-stdin']
        read_keys_stdin()
    if not argv or argv[0] not in ('news', 'ideas', 'oi', 'loop'):
        print(__doc__.strip().split('\n\n')[1])
        return 64
    {'news': lambda: news(), 'ideas': lambda: ideas(), 'oi': lambda: oi(argv[1:]), 'loop': loop}[argv[0]]()
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
