# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Open interest imports (cpp/src/marketdata/oi_import): a JSON map OCC -> OI, a yfinance chain dump, a list of
either; and OSA's daily option chain CSVs (the newest per name)."""
import json
import os

from ..core.occ import parse_occ


def _is_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def _take(j, out):
    if isinstance(j, list):
        for e in j:
            _take(e, out)
        return
    if not isinstance(j, dict):
        return
    chain = False
    for side in ('calls', 'puts'):
        if not isinstance(j.get(side), list):
            continue
        chain = True
        for c in j[side]:
            if not isinstance(c, dict) or not isinstance(c.get('contractSymbol'), str):
                continue
            occ, _ = parse_occ(c['contractSymbol'])
            if occ is not None and _is_num(c.get('openInterest')):
                out[occ.to_compact()] = int(float(c['openInterest']))
    if chain:
        return
    for k in sorted(j):
        occ, _ = parse_occ(k)
        if occ is not None and _is_num(j[k]):
            out[occ.to_compact()] = int(float(j[k]))


def parse_open_interest(text, out):
    """Merge into out; returns '' or why."""
    try:
        j = json.loads(text)
    except ValueError:
        return 'open interest: not JSON'
    _take(j, out)
    return ''


def load_open_interest(path, out):
    try:
        text = open(path).read()
    except OSError:
        return 'cannot open ' + path
    return parse_open_interest(text, out)


def load_osa_chain_open_interest(osa_data, underlyings, out):
    """Returns how many underlyings had a chain file."""
    found = 0
    for u in underlyings:
        d = os.path.join(osa_data, 'all_stocks', u)
        try:
            names = os.listdir(d)
        except OSError:
            continue
        newest = max((n for n in names if n.startswith(u + '_options_') and n.endswith('.csv')), default='')
        if not newest:
            continue
        lines = open(os.path.join(d, newest)).read().split('\n')
        if not lines or not lines[0]:
            continue
        head = lines[0].split(',')
        if 'contractSymbol' not in head or 'openInterest' not in head:
            continue
        sc, oc = head.index('contractSymbol'), head.index('openInterest')
        found += 1
        for line in lines[1:]:
            f = line.split(',')
            if len(f) <= max(sc, oc):
                continue
            occ, _ = parse_occ(f[sc])
            if occ is None:
                continue
            try:
                out[occ.to_compact()] = int(float(f[oc]))
            except ValueError:
                out[occ.to_compact()] = 0
    return found
