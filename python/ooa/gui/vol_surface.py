# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OOA Vol Surface and What-if (Tk; ooa_prod cpp/src/gui/ooa_vol_surface): implied vol smiles by expiry and the
book's P&L by spot shift and vol shift, days forward.

    python3 -m ooa.gui.vol_surface [--port=N] [--underlying=T] [--snapshot=FILE] [--dump]
"""
import sys

from .common import GROUP_COLOURS, ApiClient, arm_snapshot, dump_table, fill_table, jd, js, make_table, num, palette, parse_options, \
    tk_root

GRID_COLS = [('Spot', 90), ('vol -10', 110), ('vol -5', 110), ('vol 0', 110), ('vol +5', 110), ('vol +10', 110)]
SPOTS, VOLS = (-10.0, -5.0, -2.0, 0.0, 2.0, 5.0, 10.0), (-10.0, -5.0, 0.0, 5.0, 10.0)


def whatif_rows(w):
    rows = []
    for sp in SPOTS:
        row = [('+' if sp > 0 else '') + num(sp, 0) + '%']
        for v in VOLS:
            for g in w.get('grid', []):
                if abs(jd(g, 'spot_pct') - sp) < 1e-9 and abs(jd(g, 'vol_points') - v) < 1e-9:
                    row.append(num(jd(g, 'pnl')))
        rows.append(row)
    return rows


def load(api, underlying, days):
    s = None
    if underlying:
        s, _ = api.get('/api/surface?underlying=' + underlying)
    w, err = api.get('/api/whatif?spot=-10,-5,-2,0,2,5,10&vol=-10,-5,0,5,10&days=%d' % days)
    return s, (whatif_rows(w) if w is not None else None), err


def smile_title(s):
    return 'Implied volatility by strike (%s spot %s; calendar check %s)' % (js(s, 'underlying'), num(jd(s, 'spot')), js(s, 'calendar_check'))


def dump(o):
    s, rows, err = load(ApiClient(o['port']), o['underlying'].upper(), 0)
    out = ''
    if isinstance(s, dict) and s.get('smiles'):
        out += smile_title(s) + '\n'
        for sm in s['smiles']:
            out += '  %s  (%d)  %s\n' % (js(sm, 'expiry'), len(sm.get('points', [])),
                                         ' '.join('%s:%s%%' % (num(jd(p, 'strike')), num(jd(p, 'iv') * 100, 1)) for p in sm.get('points', [])))
    else:
        out += 'No smile yet: enter an underlying with two-sided quotes\n'
    if rows is None:
        return out + err + '\n'
    return out + '\n' + dump_table('Book P&L by spot shift (rows) and vol shift (columns, points)', [c for c, _ in GRID_COLS], rows)


class SurfaceApp:
    def __init__(self, o):
        import tkinter as tk
        from tkinter import ttk
        self.o, self.api, self.pal = o, ApiClient(o['port']), palette()
        self.root = root = tk_root('OOA Vol Surface and What-if', (1000, 720), self.pal)
        self.loaded, self.s = False, None
        bar = ttk.Frame(root)
        bar.pack(fill='x', padx=6, pady=6)
        ttk.Label(bar, text='Underlying').pack(side='left', padx=(0, 4))
        self.und = ttk.Entry(bar, width=10)
        self.und.insert(0, o['underlying'])
        self.und.pack(side='left', padx=(0, 16))
        ttk.Label(bar, text='What-if: days forward').pack(side='left', padx=(0, 4))
        self.days = tk.Spinbox(bar, from_=0, to=365, width=6, command=self.load)
        self.days.pack(side='left', padx=(0, 8))
        ttk.Button(bar, text='Refresh', command=self.load).pack(side='left')
        self.smile = tk.Canvas(root, highlightthickness=0, bg=self.pal['surface'])
        self.smile.pack(fill='both', expand=True, padx=4, pady=4)
        ttk.Label(root, text='Book P&L by spot shift (rows) and vol shift (columns, points)').pack(anchor='w', padx=6, pady=(6, 0))
        self.grid = make_table(root, GRID_COLS)
        self.grid.configure(height=8)
        self.grid.frame.pack(fill='x', padx=4, pady=4)
        self.und.bind('<Return>', lambda e: self.load())
        self.smile.bind('<Configure>', lambda e: self.paint())
        self.load()
        self.tick()

    def tick(self):
        self.root.after(10000, lambda: (self.load(), self.tick()))

    def load(self):
        u = self.und.get().strip().upper()
        try:
            days = int(self.days.get())
        except ValueError:
            days = 0
        s, rows, _ = load(self.api, u, days)
        if s is not None:
            self.s = s
        if rows is not None:
            fill_table(self.grid, rows)
            self.loaded = not u or isinstance(s, dict)
        self.paint()

    def paint(self):
        c, p, s = self.smile, self.pal, self.s
        c.delete('all')
        w, h = max(c.winfo_width(), 600), max(c.winfo_height(), 300)
        if not isinstance(s, dict) or not s.get('smiles'):
            c.create_text(10, h // 2, anchor='w', text='No smile yet: enter an underlying with two-sided quotes', fill=p['muted'])
            return
        pts = [q for sm in s['smiles'] for q in sm.get('points', [])]
        x0, x1 = min(jd(q, 'strike') for q in pts), max(jd(q, 'strike') for q in pts)
        y0, y1 = min(jd(q, 'iv') for q in pts), max(jd(q, 'iv') for q in pts)
        if x1 <= x0:
            x1 = x0 + 1
        if y1 - y0 < 0.01:
            y0, y1 = y0 - 0.01, y1 + 0.01
        L, R, T, B = 56, 160, 26, 24
        X = lambda v: L + round((v - x0) / (x1 - x0) * (w - L - R))  # noqa: E731
        Y = lambda v: T + round((y1 - v) / (y1 - y0) * (h - T - B))  # noqa: E731
        c.create_text(8, 4, anchor='nw', text=smile_title(s), fill=p['text'], font=('Sans', 9, 'bold'))
        for i in range(5):
            v = y0 + (y1 - y0) * i / 4
            c.create_line(L, Y(v), w - R, Y(v), fill=p['grid'])
            c.create_text(4, Y(v) - 7, anchor='nw', text=num(v * 100, 1) + '%', fill=p['muted'], font=('Sans', 8))
        c.create_text(L, h - B + 4, anchor='nw', text=num(x0), fill=p['muted'], font=('Sans', 8))
        c.create_text(w - R, h - B + 4, anchor='ne', text=num(x1), fill=p['muted'], font=('Sans', 8))
        for k, sm in enumerate(s['smiles']):
            col = GROUP_COLOURS[k % 7]
            q = sm.get('points', [])
            for i, pt in enumerate(q):
                x, y = X(jd(pt, 'strike')), Y(jd(pt, 'iv'))
                c.create_oval(x - 3, y - 3, x + 3, y + 3, fill=col, outline=col)
                if i:
                    c.create_line(X(jd(q[i - 1], 'strike')), Y(jd(q[i - 1], 'iv')), x, y, fill=col, width=2)
            c.create_text(w - R + 12, T + k * 18, anchor='nw', text='%s  (%d)' % (js(sm, 'expiry'), len(q)), fill=col, font=('Sans', 8))


def main(argv=None):
    o = parse_options(sys.argv[1:] if argv is None else argv, 'ooa_vol_surface', 'OOA Vol Surface and What-if')
    if o['dump']:
        sys.stdout.write(dump(o))
        return 0
    app = SurfaceApp(o)
    if o['snapshot']:
        arm_snapshot(app.root, o['snapshot'], o['snapshot_delay_ms'], lambda: app.loaded)
    app.root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
