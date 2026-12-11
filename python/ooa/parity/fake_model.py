#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""A scripted model for the traders parity gate (the `command` backend): reads the context file, writes a decision
chosen deterministically from the context (crc32 of the trader and the time), prints a cost line like the Claude
CLI's JSON output. It exercises what the stub never does: single legs and limits, bad symbols, exits, playbooks,
lessons, AI policies (valid and refused), watch lists (valid, refused, too many), non-JSON and empty decisions,
and shares (12/06/2026): buys, sales, shorts, covers, limits, covered calls on held shares, bad tickers and intents.

    fake_model.py CONTEXT_FILE DECISION_FILE
"""
import json
import sys
import zlib


def main(ctx_file, dec_file):
    ctx = json.load(open(ctx_file))
    h = zlib.crc32((ctx.get('trader', '') + ctx.get('time', '')).encode())
    pick = lambda n: (h >> 3) % n  # noqa: E731
    chain = [q for u in ctx.get('underlyings', []) for q in u.get('chain', []) if q.get('days', 0) > 1]
    plan = {'schema': 'options_plan/1', 'entries': [], 'exits': [], 'reason': 'scripted %d' % (h % 1000)}
    mode = h % 11
    if chain:
        q = chain[pick(len(chain))]
        if mode in (0, 1, 2):
            e = {'legs': [{'symbol': q['symbol'], 'intent': 'BTO', 'ratio': 1}], 'qty': 1 + h % 3, 'reason': '[long %s] test' % q['right'],
                 'take_profit_pct': [20, 50, 80][h % 3], 'stop_loss_pct': [10, 30, 60][(h >> 5) % 3]}
            if mode == 1:
                e['limit'] = round(q['ask'] + 0.05, 2)
            if mode == 2:
                e['limit'] = '%.2f' % max(q['bid'] - 0.5, 0.01)
            plan['entries'].append(e)
        elif mode == 3:
            same = [x for x in chain if x['expiry'] == q['expiry'] and x['right'] == q['right'] and x['strike'] != q['strike']]
            if same:
                o = same[pick(len(same))]
                plan['entries'].append({'legs': [{'symbol': q['symbol'], 'intent': 'BTO', 'ratio': 1},
                                                 {'symbol': o['symbol'], 'intent': 'STO', 'ratio': 1}], 'qty': 2,
                                        'reason': '[vertical] test', 'limit': None})
        elif mode == 4:
            plan['entries'].append({'legs': [{'symbol': 'NOTASYMBOL', 'intent': 'BTO'}], 'reason': 'bad'})
            plan['entries'].append({'legs': [], 'reason': 'no legs'})
            plan['entries'].append({'legs': [{'symbol': q['symbol'], 'intent': 'BTO', 'ratio': 1}], 'qty': 500, 'reason': 'too big'})
    smode = (h >> 12) % 6   # shares (12/06/2026)
    for u in ctx.get('underlyings', []):
        st = u.get('stock')
        if not st or smode > 3:
            continue
        held = st.get('position', 0)
        hist = u.get('history') or {}
        if smode == 0:
            e = {'stock': u['symbol'].lower() if h % 2 else u['symbol'], 'intent': ['BUY', 'buy', 'BTO'][h % 3],
                 'qty': [10, 100, 300, 5000][(h >> 4) % 4], 'reason': '[shares] %s' % hist.get('trend', 'none'),
                 'take_profit_pct': 5, 'stop_loss_pct': 3}
            if (h >> 6) % 3 == 0:
                e['limit'] = round(st['last'] * 0.995, 2)
            if (h >> 6) % 3 == 1:
                del e['take_profit_pct'], e['stop_loss_pct']
            plan['entries'].append(e)
        elif smode == 1:
            if held > 0:
                plan['entries'].append({'stock': u['symbol'], 'intent': 'SELL', 'qty': held if h % 2 else max(held // 2, 1), 'reason': '[shares] sell'})
            elif held < 0:
                plan['entries'].append({'stock': u['symbol'], 'intent': 'COVER', 'qty': -held, 'reason': '[shares] cover'})
            else:
                plan['entries'].append({'stock': u['symbol'], 'intent': 'SHORT', 'qty': 100, 'reason': '[short stock] fade',
                                        'stop_loss_pct': 4})
        elif smode == 2 and held >= 100:
            calls = [q for q in u.get('chain', []) if q['right'] == 'C' and q['strike'] > u['spot'] and q.get('days', 0) > 1]
            if calls:
                plan['entries'].append({'legs': [{'symbol': calls[0]['symbol'], 'intent': 'STO', 'ratio': 1}], 'qty': held // 100,
                                        'reason': '[covered call] test'})
        elif smode == 3:
            plan['entries'].append({'stock': 'not a ticker', 'intent': 'BUY', 'qty': 1, 'reason': 'bad'})
            plan['entries'].append({'stock': u['symbol'], 'intent': 'HOLD', 'qty': 1, 'reason': 'bad intent'})
    for p in ctx.get('positions', []):
        if mode in (5, 6):
            plan['exits'].append({'instrument': p['instrument'], 'reason': 'scripted exit'})
            if mode == 6:
                plan['exits'].append({'symbol': p['instrument'][2:], 'reason': 'again'})
    if mode == 7:
        plan['playbook'] = 'Playbook v%d: buy what flows. ' % (h % 97) * (1 + h % 3)
        plan['lessons'] = ['lesson %d' % (h % 50), {'text': 'object lesson'}, '', {'other': 1}]
    if mode in (8, 9):
        pol = {'max_contracts_per_order': [2, 5, 0, 2000][h % 4], 'max_daily_loss': [500, 1500.5][(h >> 4) % 2],
               'max_margin_pct': [30, 75.5][(h >> 6) % 2], 'min_open_interest': 0, 'min_volume': (h >> 8) % 3,
               'allow_unknown_liquidity': bool((h >> 9) % 2), 'allow_naked_shorts': True, 'notes': 'note %d' % (h % 10)}
        if (h >> 13) % 2:
            pol.update({'max_shares_per_order': [50, 500, 0][(h >> 14) % 3], 'max_stock_pct': [10, 60.5][(h >> 15) % 2],
                        'allow_short_stock': bool((h >> 16) % 2)})
        if (h >> 10) % 3 == 0:
            pol['underlyings'] = ['syn', 'SYN', 'XYZ']
        plan['policy'] = pol if (h >> 11) % 5 else 'not an object'
    if mode == 10:
        plan['underlyings'] = [['SYN', 'SPY'], ['SYN'], ['bad ticker'], [], ['T%d' % i for i in range(41)], 'SYN'][h % 6]
    cost = (h % 7) / 100.0
    if h % 23 == 0:
        open(dec_file, 'w').write('I cannot decide')
    elif h % 29 == 0:
        open(dec_file, 'w').write('[1, 2, 3]')
    elif h % 31 != 0:
        open(dec_file, 'w').write('```json\n' + json.dumps(plan) + '\n```')
    print(json.dumps({'type': 'result', 'total_cost_usd': cost}))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1], sys.argv[2]))
