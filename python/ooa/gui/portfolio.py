# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OOA Portfolio and P&L (Tk; ooa_prod cpp/src/gui/ooa_portfolio): account cards, positions with Greeks, daily
P&L with the equity line, Greek attribution since the close, the book's payoff.

    python3 -m ooa.gui.portfolio [--port=N] [--snapshot=FILE] [--dump]
"""
import sys

from .common import ApiClient, arm_snapshot, draw_payoff, dump_table, fill_table, jd, jmoney, js, make_table, num, palette, \
    parse_options, tk_root

CARDS = [('Equity', 'equity', False), ('Cash', 'cash', False), ('Buying power', 'buying_power', False), ('Realized', 'realized', True),
         ('Unrealized', 'unrealized', True), ('Fees', 'fees', False), ('Delta (shares)', '_delta', True), ('Theta / day', '_theta', True)]
GREEK_COLS = [('Instrument', 200), ('Qty', 60), ('IV', 70), ('Delta', 90), ('Gamma', 90), ('Theta/day', 90), ('Vega/pt', 90), ('Mark', 80),
              ('Value', 100), ('Unrealized', 100)]
DAY_COLS = [('Date', 110), ('Equity', 110), ('Day P&L', 100), ('Realized', 100), ('Unrealized', 100), ('Fees', 80)]
ATTR_COLS = [('Instrument', 200), ('Total', 90), ('Delta', 90), ('Gamma', 90), ('Vega', 90), ('Theta', 90), ('Other', 80), ('Residual', 80)]


def load(api):
    """Everything the window shows: dict, or (None, why)."""
    a, err = api.get('/api/account')
    if a is None:
        return None, 'ooa engine: %s (start one: automate/ooa_engine.sh demo)' % err
    g, _ = api.get('/api/greeks')
    pos, _ = api.get('/api/positions')
    g, pos = g or {}, pos or []
    total = g.get('total', {})
    cards = [(label, num(jd(total, key[1:]) if key[0] == '_' else jd(a, key)), signed,
              jd(total, key[1:]) if key[0] == '_' else jd(a, key)) for label, key, signed in CARDS]
    greeks = []
    for p in g.get('positions', []):
        inst = js(p, 'instrument')
        mark = value = unr = '-'
        for v in pos:
            if js(v, 'instrument') == inst:
                mark, value, unr = jmoney(v, 'mark'), jmoney(v, 'market_value'), jmoney(v, 'unrealized')
        greeks.append([inst, num(jd(p, 'qty'), 0), num(jd(p, 'iv') * 100, 1) + '%' if jd(p, 'iv') > 0 else '-', num(jd(p, 'delta'), 1),
                       num(jd(p, 'gamma'), 3), num(jd(p, 'theta')), num(jd(p, 'vega')), mark, value, unr])
    if 'total' in g:
        greeks.append(['Book', '', '', num(jd(total, 'delta'), 1), num(jd(total, 'gamma'), 3), num(jd(total, 'theta')), num(jd(total, 'vega')),
                       '', jmoney(a, 'market_value'), jmoney(a, 'unrealized')])
    days, eq = [], []
    h, _ = api.get('/api/history')
    if h is not None:
        prev, first = 0.0, True
        for d in h:
            e = jd(d, 'equity')
            eq.append(e)
            days.append([js(d, 'date'), num(e), '-' if first else num(e - prev), jmoney(d, 'realized'), jmoney(d, 'unrealized'), jmoney(d, 'fees')])
            prev, first = e, False
        days.reverse()
    attrib = []
    at, _ = api.get('/api/attribution')
    if at is not None:
        for p in at.get('positions', []):
            attrib.append([js(p, 'instrument')] + [num(jd(p, k)) for k in ('total', 'delta', 'gamma', 'vega', 'theta', 'other', 'residual')])
        t = at.get('total', {})
        if at.get('positions'):
            attrib.append(['Book (since %s)' % js(at, 'since')] + [num(jd(t, k)) for k in ('total', 'delta', 'gamma', 'vega', 'theta', 'other', 'residual')])
    curve, spot, title = [], 0.0, ''
    pf, _ = api.get('/api/payoff')
    if pf is not None and 'curve' in pf:
        curve = [(p[0], p[1]) for p in pf['curve']]
        if g.get('positions'):
            spot = jd(g['positions'][0], 'spot')
        title = 'Book payoff at %s (max loss %s)' % (js(pf, 'horizon'), 'unlimited' if pf.get('unbounded_loss') is True else num(jd(pf, 'max_loss')))
    return {'cards': cards, 'greeks': greeks, 'days': days, 'equity': eq, 'attribution': attrib, 'payoff': (curve, spot, title)}, ''


def dump(o):
    m, err = load(ApiClient(o['port']))
    if m is None:
        return err + '\n'
    out = '   '.join('%s %s' % (label, text) for label, text, _, _ in m['cards']) + '\n'
    out += '\n' + dump_table('Positions and Greeks', [c for c, _ in GREEK_COLS], m['greeks'])
    out += '\n' + dump_table('Daily P&L', [c for c, _ in DAY_COLS], m['days'])
    out += '\n' + dump_table('Attribution since the close', [c for c, _ in ATTR_COLS], m['attribution'])
    out += '\n' + (m['payoff'][2] or 'Book payoff: no positions') + '\n'
    return out


class PortfolioApp:
    def __init__(self, o):
        import tkinter as tk
        from tkinter import ttk
        self.o, self.api, self.pal = o, ApiClient(o['port']), palette()
        self.root = root = tk_root('OOA Portfolio and P&L (virtual)', (1150, 720), self.pal)
        self.loaded, self.m, self.err = False, None, ''
        self.cards = tk.Canvas(root, height=86, highlightthickness=0, bg=self.pal['bg'])
        self.cards.pack(fill='x')
        nb = ttk.Notebook(root)
        nb.pack(fill='both', expand=True, padx=4, pady=4)
        gp = ttk.Frame(nb)
        self.greeks = make_table(gp, GREEK_COLS)
        self.greeks.frame.pack(fill='both', expand=True)
        dp = ttk.Frame(nb)
        self.equity = tk.Canvas(dp, height=160, highlightthickness=0, bg=self.pal['surface'])
        self.equity.pack(fill='x', padx=4, pady=4)
        self.days = make_table(dp, DAY_COLS)
        self.days.frame.pack(fill='both', expand=True)
        ap = ttk.Frame(nb)
        self.attrib = make_table(ap, ATTR_COLS)
        self.attrib.frame.pack(fill='both', expand=True)
        self.payoff = tk.Canvas(nb, highlightthickness=0, bg=self.pal['surface'])
        nb.add(gp, text='Positions and Greeks')
        nb.add(dp, text='Daily P&L')
        nb.add(ap, text='Attribution since the close')
        nb.add(self.payoff, text='Book payoff')
        for c in (self.cards, self.equity, self.payoff):
            c.bind('<Configure>', lambda e: self.paint())
        self.load()
        self.tick()

    def tick(self):
        self.root.after(3000, lambda: (self.load(), self.tick()))

    def load(self):
        self.m, self.err = load(self.api)
        if self.m is not None:
            fill_table(self.greeks, self.m['greeks'])
            fill_table(self.days, self.m['days'])
            fill_table(self.attrib, self.m['attribution'])
            self.loaded = True
        self.paint()

    def paint(self):
        p, c = self.pal, self.cards
        c.delete('all')
        if self.m is None:
            c.create_text(10, 30, anchor='w', text=self.err or 'connecting...', fill=p['down'], font=('Sans', 10))
            return
        n = len(self.m['cards'])
        w = (max(c.winfo_width(), 800) - 10) // n - 6
        for i, (label, text, signed, v) in enumerate(self.m['cards']):
            x = 6 + i * (w + 6)
            col = (p['up'] if v > 0 else p['down'] if v < 0 else p['text']) if signed else p['text']
            c.create_rectangle(x, 6, x + w, 78, outline=p['border'], fill=p['surface'])
            c.create_text(x + 10, 12, anchor='nw', text=label, fill=p['muted'], font=('Sans', 8))
            c.create_text(x + 10, 34, anchor='nw', text=text, fill=col, font=('Sans', 14, 'bold'))
        e, pts = self.equity, self.m['equity']
        e.delete('all')
        ew, eh = max(e.winfo_width(), 400), max(e.winfo_height(), 160)
        e.create_text(8, 4, anchor='nw', text='Equity at each close', fill=p['text'], font=('Sans', 9, 'bold'))
        if len(pts) < 2:
            e.create_text(8, eh // 2, anchor='w', text='Needs two closes', fill=p['muted'])
        else:
            lo, hi = min(pts), max(pts)
            if hi - lo < 1:
                hi = lo + 1
            L, R, T, B = 70, 10, 24, 12
            X = lambda i: L + i * (ew - L - R) // (len(pts) - 1)  # noqa: E731
            Y = lambda v: T + round((hi - v) / (hi - lo) * (eh - T - B))  # noqa: E731
            e.create_text(4, T - 6, anchor='nw', text=num(hi), fill=p['muted'], font=('Sans', 8))
            e.create_text(4, eh - B - 10, anchor='nw', text=num(lo), fill=p['muted'], font=('Sans', 8))
            for i in range(1, len(pts)):
                e.create_line(X(i - 1), Y(pts[i - 1]), X(i), Y(pts[i]), fill=p['accent'], width=2)
        curve, spot, title = self.m['payoff']
        draw_payoff(self.payoff, curve, spot, title, p)


def main(argv=None):
    o = parse_options(sys.argv[1:] if argv is None else argv, 'ooa_portfolio', 'OOA Portfolio and P&L: positions, Greeks, daily P&L, attribution')
    if o['dump']:
        sys.stdout.write(dump(o))
        return 0
    app = PortfolioApp(o)
    if o['snapshot']:
        arm_snapshot(app.root, o['snapshot'], o['snapshot_delay_ms'], lambda: app.loaded)
    app.root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
