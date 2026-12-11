#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""yahoo_oi_dump.py TICKER [TICKER ...] --out FILE.json [--expiries N]

Write open interest by OCC symbol ({"AAPL250117C00190000": 1234, ...}) from Yahoo option chains (yfinance), for
`ooa live --oi FILE.json` (Alpaca's option snapshots carry no open interest). Open interest updates once a day,
so one run before the open is enough. Needs the yfinance package; no keys.
"""
import argparse
import json
import sys


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('tickers', nargs='+')
    ap.add_argument('--out', required=True)
    ap.add_argument('--expiries', type=int, default=4, help='nearest expirations per ticker (default 4)')
    a = ap.parse_args()
    try:
        import yfinance as yf
    except ImportError:
        print('yahoo_oi_dump: the yfinance package is not installed', file=sys.stderr)
        return 1
    out = {}
    for t in a.tickers:
        tk = yf.Ticker(t)
        for exp in list(tk.options)[:a.expiries]:
            ch = tk.option_chain(exp)
            for frame in (ch.calls, ch.puts):
                for sym, oi in zip(frame['contractSymbol'], frame['openInterest']):
                    try:
                        out[str(sym)] = int(oi)
                    except (TypeError, ValueError):
                        pass
    with open(a.out, 'w') as f:
        json.dump(out, f, sort_keys=True)
    print(f'wrote {len(out)} contracts to {a.out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
