# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OOA Manual Trader (Tk; ooa_prod cpp/src/gui/ooa_manual_trader): virtual option orders through the ooa engine's
API (preview, order, cancel, replace), so they pass the same checks, fill simulator and journal as the CLI.

  chain   an underlying's contracts for one expiry: bid / ask / size / volume / OI / IV / delta, calls and puts
          around the strike; click a bid to sell, an ask to buy (a leg of the ticket: BTO / STO, or BTC / STC
          against a position)
  ticket  legs, quantity, type, limit / stop, DAY / GTC, templates (vertical, straddle, strangle, iron condor,
          calendar at the selected strike); Preview shows fills, fees, buying power and margin before / after, the
          Greeks after, max profit / loss, breakevens and the payoff; Submit asks to confirm
  below   working orders (cancel, modify), positions (close to the ticket), the activity log

    python3 -m ooa.gui.manual_trader [--port=N] [--underlying=T] [--snapshot=FILE] [--dump]
"""
import sys

from .common import ApiClient, arm_snapshot, draw_payoff, dump_table, fill_table, jd, jmoney, js, make_table, num, palette, \
    parse_options, selected_row, tk_root

CHAIN_COLS = ['C bid', 'C ask', 'C size', 'C vol', 'C OI', 'C IV', 'C delta', 'Strike', 'P bid', 'P ask', 'P size', 'P vol', 'P OI',
              'P IV', 'P delta']
COL_C_BID, COL_C_ASK, COL_STRIKE, COL_P_BID, COL_P_ASK = 0, 1, 7, 8, 9
WORKING_COLS = [('#', 50), ('<Symbol', 200), ('<Intent', 70), ('<Type', 90), ('<TIF', 50), ('Qty', 50), ('Filled', 60), ('<State', 120)]
POSITION_COLS = [('Instrument', 200), ('Qty', 60), ('Basis', 100), ('Mark', 80), ('<Source', 60), ('Value', 100), ('Unrealized', 100)]
ACTIVITY_COLS = [('Time (ET)', 150), ('<Event', 110), ('<Detail', 700)]
TEMPLATES = ['Vertical call (bull)', 'Vertical put (bear)', 'Long straddle', 'Short straddle', 'Long strangle', 'Short strangle',
             'Iron condor', 'Calendar (call)']


def iv_text(q):
    return num(q['iv'] * 100, 1) + '%' if isinstance(q, dict) and isinstance(q.get('iv'), (int, float)) else '-'


def delta_text(q):
    return num(q['delta'], 2) if isinstance(q, dict) and isinstance(q.get('delta'), (int, float)) else '-'


def count_text(q, k):
    v = q.get(k) if isinstance(q, dict) else None
    if not isinstance(v, (int, float)) or isinstance(v, bool):
        return '-'
    return '-' if v < 0 else num(float(int(v)), 0)


# ---- the window's data ----

def account_line(a):
    line = ('Equity %s   Cash %s   Buying power %s   Realized %s   Unrealized %s   Fees %s' %
            (jmoney(a, 'equity'), jmoney(a, 'cash'), jmoney(a, 'buying_power'), jmoney(a, 'realized'), jmoney(a, 'unrealized'), jmoney(a, 'fees')))
    if js(a, 'account') == 'margin':
        line += '   Initial req %s   Excess %s%s' % (jmoney(a, 'initial_requirement'), jmoney(a, 'excess'),
                                                    '   MARGIN CALL' if a.get('margin_call') is True else '')
    return line + '   (' + js(a, 'account') + ' account, virtual)'


def working_rows(orders):
    return [[js(o, 'order_id'), js(o, 'symbol'), js(o, 'intent'), js(o, 'type'), js(o, 'tif'), js(o, 'qty'), js(o, 'filled'), js(o, 'state')]
            for o in reversed(orders) if js(o, 'state') in ('accepted', 'partially_filled')]


def position_rows(pos):
    return [[js(p, 'instrument'), js(p, 'qty'), jmoney(p, 'basis'), jmoney(p, 'mark'), js(p, 'mark_source'), jmoney(p, 'market_value'),
             jmoney(p, 'unrealized')] for p in pos]


def activity_rows(act):
    rows = []
    for e in reversed(act):
        if len(rows) >= 200:
            break
        ev = js(e, 'event')
        if ev in ('end_of_day', 'snapshot'):
            continue
        detail = ''.join('%s %s  ' % (k, js(e, k)) for k in ('order_id', 'symbol', 'intent', 'qty', 'price', 'net', 'fee', 'realized',
                                                            'state', 'reason') if k in e)
        rows.append([js(e, 'time'), ev, detail])
    return rows


def expiries(chain):
    return sorted({js(q, 'expiry') for q in chain.get('contracts', [])})


def pick_expiry(lst, reset):
    """The C++ choice: the second expiry when reset and there are two or more, else the first."""
    if not lst:
        return ''
    return lst[1] if reset and len(lst) > 1 else lst[0]


def chain_rows(chain, expiry):
    """(rows for the table, [(strike, call json, put json)])."""
    by = {}
    for q in chain.get('contracts', []):
        if js(q, 'expiry') != expiry:
            continue
        r = by.setdefault(jd(q, 'strike'), [None, None])
        r[0 if js(q, 'right') == 'C' else 1] = q
    rows, raw = [], []
    for k in sorted(by):
        c, p = by[k]
        raw.append((k, c, p))

        def side(q):
            return [jmoney(q, 'bid'), jmoney(q, 'ask'), count_text(q, 'bid_size') + 'x' + count_text(q, 'ask_size') if isinstance(q, dict) else '-',
                    count_text(q, 'volume'), count_text(q, 'open_interest'), iv_text(q), delta_text(q)]
        rows.append(side(c) + [num(k)] + side(p))
    return rows, raw


def template_legs(raw, row, choice, expiry_list=None, expiry=None, chain=None):
    """The ticket of a template at chain row `row` ([[symbol, intent, ratio]]) or (None, why)."""
    n = len(raw)
    up, dn, up2, dn2 = min(row + 1, n - 1), max(row - 1, 0), min(row + 2, n - 1), max(row - 2, 0)

    def sym(i, call):
        q = raw[i][1] if call else raw[i][2]
        return js(q, 'symbol') if isinstance(q, dict) else ''
    t = {0: [(sym(row, True), 'BTO'), (sym(up, True), 'STO')], 1: [(sym(row, False), 'BTO'), (sym(dn, False), 'STO')],
         2: [(sym(row, True), 'BTO'), (sym(row, False), 'BTO')], 3: [(sym(row, True), 'STO'), (sym(row, False), 'STO')],
         4: [(sym(up, True), 'BTO'), (sym(dn, False), 'BTO')], 5: [(sym(up, True), 'STO'), (sym(dn, False), 'STO')],
         6: [(sym(dn2, False), 'BTO'), (sym(dn, False), 'STO'), (sym(up, True), 'STO'), (sym(up2, True), 'BTO')]}.get(choice)
    if choice == 7:
        e = expiry_list.index(expiry) if expiry in (expiry_list or []) else -1
        if e < 0 or e + 1 >= len(expiry_list):
            return None, 'A calendar needs a later expiry in the chain.'
        far_exp = expiry_list[e + 1]
        far = ''
        for q in chain.get('contracts', []):
            if js(q, 'expiry') == far_exp and js(q, 'right') == 'C' and abs(jd(q, 'strike') - raw[row][0]) < 1e-9:
                far = js(q, 'symbol')
        if not far:
            return None, 'No call at this strike in %s.' % far_exp
        t = [(far, 'BTO'), (sym(row, True), 'STO')]
    return [[s, i, 1] for s, i in t if s], ''


def ticket_json(ticket, qty, typ, tif, lim, stop):
    """(order json, '') or (None, why)."""
    if not ticket:
        return None, 'Add a leg from the chain (click a bid or an ask) or build a template.'
    o = {'qty': qty, 'type': typ, 'tif': tif, 'tag': 'manual', 'decision': {'source': 'ooa_manual_trader'}}
    lim, stop = lim.strip(), stop.strip()
    if typ in ('limit', 'stop_limit') and not lim:
        return None, 'A limit order needs a limit price (for a combo: the net, debit positive, credit negative).'
    if typ in ('stop', 'stop_limit') and not stop:
        return None, 'A stop order needs a stop price.'
    if lim and typ not in ('market', 'stop'):
        o['limit'] = lim
    if stop and typ in ('stop', 'stop_limit'):
        o['stop'] = stop
    if len(ticket) == 1 and ticket[0][2] == 1:
        o['intent'], o['symbol'] = ticket[0][1], ticket[0][0]
    else:
        o['legs'] = [{'intent': i, 'symbol': s, 'ratio': r} for s, i, r in ticket]
    return o, ''


def preview_text(r):
    ok = r.get('ok') is True
    t = 'Would be ACCEPTED (virtual)\n' if ok else 'Would be REJECTED: ' + js(r, 'reason') + '\n'
    for l in r.get('legs', []):
        t += '  %s %s %s @ %s  (bid %s / ask %s)\n' % (js(l, 'intent'), js(l, 'qty'), js(l, 'symbol'), jmoney(l, 'price'), jmoney(l, 'bid'),
                                                     jmoney(l, 'ask'))
    t += 'Net %s per share   fees %s   cash change %s\n' % (jmoney(r, 'net'), jmoney(r, 'fees'), jmoney(r, 'cash_change'))
    t += 'Buying power %s -> %s   requirement %s -> %s\n' % (jmoney(r, 'buying_power_before'), jmoney(r, 'buying_power_after'),
                                                           jmoney(r, 'requirement_before'), jmoney(r, 'requirement_after'))
    ga, gb = r.get('greeks_after', {}), r.get('greeks_before', {})
    t += 'Greeks after: delta %s (was %s)  gamma %s  theta/day %s  vega/pt %s\n' % (
        num(jd(ga, 'delta'), 1), num(jd(gb, 'delta'), 1), num(jd(ga, 'gamma'), 3), num(jd(ga, 'theta')), num(jd(ga, 'vega')))
    pf = r.get('payoff', {})
    t += 'Max profit %s   max loss %s' % ('unlimited' if pf.get('unbounded_profit') is True else num(jd(pf, 'max_profit')),
                                       'UNLIMITED' if pf.get('unbounded_loss') is True else num(jd(pf, 'max_loss')))
    if pf.get('breakevens'):
        t += '   breakevens' + ''.join(' ' + num(b) for b in pf['breakevens'])
    return t, ok, [(p[0], p[1]) for p in pf.get('curve', [])]


def intent_for(positions, symbol, buy):
    pos = 0
    for p in positions:
        if js(p, 'instrument') == 'O:' + symbol:
            pos = int(p.get('qty', 0))
    if buy:
        return 'BTC' if pos < 0 else 'BTO'
    return 'STC' if pos > 0 else 'STO'


def dump(o):
    api = ApiClient(o['port'])
    a, err = api.get('/api/account')
    if a is None:
        return 'ooa engine: %s  (start one: automate/ooa_engine.sh demo)\n' % err
    out = account_line(a) + '\n'
    u = o['underlying'].upper()
    if u:
        c, err = api.get('/api/chain?underlying=' + u)
        if c is None:
            out += err + '\n'
        else:
            exp = pick_expiry(expiries(c), True)
            rows, _ = chain_rows(c, exp)
            out += '\n' + dump_table('Chain %s %s (%s)' % (u, exp, 'spot ' + num(jd(c, 'spot')) if isinstance(c.get('spot'), (int, float)) else 'no price yet'),
                                     ['Strike'] + CHAIN_COLS[:7] + CHAIN_COLS[8:], [[r[7]] + r[:7] + r[8:] for r in rows])
    ords, _ = api.get('/api/orders')
    pos, _ = api.get('/api/positions')
    act, _ = api.get('/api/activity')
    out += '\n' + dump_table('Working orders', [c for c, _ in WORKING_COLS], working_rows(ords or []))
    out += '\n' + dump_table('Positions', [c for c, _ in POSITION_COLS], position_rows(pos or []))
    out += '\n' + dump_table('Activity', [c for c, _ in ACTIVITY_COLS], activity_rows(act or [])[:20])
    return out


# ---- the window ----

class TraderApp:
    def __init__(self, o):
        import tkinter as tk
        from tkinter import ttk
        self.o, self.api, self.pal = o, ApiClient(o['port']), palette()
        self.root = root = tk_root('OOA Manual Trader (virtual)', (1500, 960), self.pal)
        self.chain_json, self.positions_json, self.raw, self.ticket, self.previewed = {}, [], [], [], None
        self.spot_value, self.have_account, self.demo_done, self.ticks = 0.0, False, False, 0
        self.account = ttk.Label(root, text='connecting to the ooa engine...', font=('Sans', 10, 'bold'))
        self.account.pack(fill='x', padx=6, pady=6)
        vsplit = ttk.PanedWindow(root, orient='vertical')
        vsplit.pack(fill='both', expand=True)
        top = ttk.PanedWindow(vsplit, orient='horizontal')
        vsplit.add(top, weight=3)
        # the chain
        cp = ttk.Frame(top)
        bar = ttk.Frame(cp)
        bar.pack(fill='x', padx=4, pady=4)
        ttk.Label(bar, text='Underlying').pack(side='left', padx=(0, 4))
        self.und = ttk.Entry(bar, width=10)
        self.und.insert(0, o['underlying'])
        self.und.pack(side='left', padx=(0, 8))
        ttk.Label(bar, text='Expiry').pack(side='left', padx=(0, 4))
        self.exp = ttk.Combobox(bar, width=12, state='readonly')
        self.exp.pack(side='left', padx=(0, 8))
        self.spot = ttk.Label(bar, text='')
        self.spot.pack(side='left')
        self.chain = make_table(cp, [(c, 70 if i == COL_STRIKE else 58) for i, c in enumerate(CHAIN_COLS)])
        self.chain.frame.pack(fill='both', expand=True, padx=4)
        ttk.Label(cp, text='Click a bid to sell, an ask to buy: it becomes a leg of the ticket.', foreground=self.pal['muted']).pack(anchor='w', padx=4,
                                                                                                                                 pady=4)
        top.add(cp, weight=3)
        # the ticket
        tp = ttk.Frame(top)
        ttk.Label(tp, text='Ticket').pack(anchor='w', padx=4, pady=(4, 0))
        self.legs = make_table(tp, [('Leg', 210), ('<Intent', 60), ('Ratio', 50)])
        self.legs.configure(height=4)
        self.legs.frame.pack(fill='x', padx=4, pady=4)
        lb = ttk.Frame(tp)
        lb.pack(anchor='w', padx=4)
        ttk.Button(lb, text='Flip side', command=self.flip).pack(side='left', padx=(0, 4))
        ttk.Button(lb, text='Remove leg', command=self.remove).pack(side='left', padx=(0, 4))
        ttk.Button(lb, text='Clear', command=lambda: self.set_ticket([])).pack(side='left')
        tb = ttk.Frame(tp)
        tb.pack(anchor='w', padx=4, pady=4)
        self.template = ttk.Combobox(tb, values=TEMPLATES, state='readonly', width=22)
        self.template.current(0)
        self.template.pack(side='left', padx=(0, 4))
        ttk.Button(tb, text='Build at selected strike', command=self.build).pack(side='left')
        fg = ttk.Frame(tp)
        fg.pack(anchor='w', padx=4, pady=4)
        self.qty = tk.Spinbox(fg, from_=1, to=10000, width=8)
        self.type = ttk.Combobox(fg, values=['market', 'limit', 'stop', 'stop_limit'], state='readonly', width=10)
        self.type.current(1)
        self.limit = ttk.Entry(fg, width=10)
        self.stop = ttk.Entry(fg, width=10)
        self.tif = ttk.Combobox(fg, values=['DAY', 'GTC'], state='readonly', width=6)
        self.tif.current(0)
        for i, (label, w) in enumerate((('Quantity', self.qty), ('Type', self.type), ('Limit (net: debit +, credit -)', self.limit),
                                        ('Stop', self.stop), ('Time in force', self.tif))):
            ttk.Label(fg, text=label).grid(row=i // 2, column=(i % 2) * 2, sticky='w', padx=(0, 6), pady=2)
            w.grid(row=i // 2, column=(i % 2) * 2 + 1, sticky='w', padx=(0, 12), pady=2)
        pb = ttk.Frame(tp)
        pb.pack(anchor='w', padx=4, pady=4)
        ttk.Button(pb, text='Preview', command=self.preview).pack(side='left', padx=(0, 6))
        self.submit = ttk.Button(pb, text='Submit...', command=self.do_submit, state='disabled')
        self.submit.pack(side='left')
        self.preview_box = tk.Text(tp, height=8, font=('Monospace', 9), wrap='none', bg=self.pal['surface'], fg=self.pal['text'])
        self.preview_box.pack(fill='x', padx=4, pady=4)
        self.payoff = tk.Canvas(tp, height=180, highlightthickness=0, bg=self.pal['surface'])
        self.payoff.pack(fill='both', expand=True, padx=4, pady=4)
        top.add(tp, weight=2)
        # working orders, positions, activity
        nb = ttk.Notebook(vsplit)
        wp = ttk.Frame(nb)
        self.working = make_table(wp, WORKING_COLS)
        self.working.configure(height=6)
        self.working.frame.pack(fill='both', expand=True)
        wb = ttk.Frame(wp)
        wb.pack(anchor='w', padx=4, pady=4)
        ttk.Button(wb, text='Cancel order', command=self.cancel).pack(side='left', padx=(0, 4))
        ttk.Button(wb, text='Modify...', command=self.modify).pack(side='left')
        pp = ttk.Frame(nb)
        self.positions = make_table(pp, POSITION_COLS)
        self.positions.configure(height=6)
        self.positions.frame.pack(fill='both', expand=True)
        ttk.Button(pp, text='Close position (to ticket)', command=self.close_position).pack(anchor='w', padx=4, pady=4)
        ap = ttk.Frame(nb)
        self.activity = make_table(ap, ACTIVITY_COLS)
        self.activity.frame.pack(fill='both', expand=True)
        nb.add(wp, text='Working orders')
        nb.add(pp, text='Positions')
        nb.add(ap, text='Activity')
        vsplit.add(nb, weight=1)
        # the lists below keep about 240 pixels; the chain and ticket the rest (the C++ window's split)
        root.after(200, lambda: vsplit.sashpos(0, max(root.winfo_height() - 290, 300)))
        root.after(250, lambda: top.sashpos(0, 900))
        self.und.bind('<Return>', lambda e: self.load_chain(True))
        self.exp.bind('<<ComboboxSelected>>', lambda e: self.fill_chain())
        self.chain.bind('<Button-1>', self.on_chain_click)
        for w in (self.qty, self.limit, self.stop):
            w.bind('<KeyRelease>', lambda e: self.submit.configure(state='disabled'))
        for w in (self.type, self.tif):
            w.bind('<<ComboboxSelected>>', lambda e: self.submit.configure(state='disabled'))
        self.refresh()
        if o['underlying']:
            self.load_chain(True)
        self.tick()

    def tick(self):
        self.root.after(2000, lambda: (self.refresh(), self.tick()))

    def has_data(self):
        return self.have_account and (not self.o['underlying'] or bool(self.raw))

    def refresh(self):
        a, err = self.api.get('/api/account')
        if a is None:
            self.account.configure(text='ooa engine: %s  (start one: automate/ooa_engine.sh demo)' % err, foreground=self.pal['down'])
            self.have_account = False
            return
        self.have_account = True
        self.account.configure(text=account_line(a), foreground=self.pal['text'])
        ords, _ = self.api.get('/api/orders')
        if ords is not None:
            fill_table(self.working, working_rows(ords))
        pos, _ = self.api.get('/api/positions')
        if pos is not None:
            self.positions_json = pos
            fill_table(self.positions, position_rows(pos))
        act, _ = self.api.get('/api/activity')
        if act is not None:
            fill_table(self.activity, activity_rows(act))
        self.ticks += 1
        if self.ticks % 3 == 0:
            self.load_chain(False)

    def load_chain(self, reset):
        u = self.und.get().strip().upper()
        if not u:
            return
        c, err = self.api.get('/api/chain?underlying=' + u)
        if c is None:
            self.spot.configure(text=err)
            return
        self.chain_json = c
        self.spot_value = jd(c, 'spot')
        self.spot.configure(text='spot ' + num(self.spot_value) if isinstance(c.get('spot'), (int, float)) else 'no price yet')
        lst = expiries(c)
        keep = self.exp.get()
        self.exp.configure(values=lst)
        if reset or not keep:
            self.exp.set(pick_expiry(lst, reset))
        elif keep in lst:
            self.exp.set(keep)
        self.fill_chain()

    def fill_chain(self):
        rows, self.raw = chain_rows(self.chain_json, self.exp.get())
        fill_table(self.chain, rows)

    def on_chain_click(self, ev):
        iid = self.chain.identify_row(ev.y)
        col = self.chain.identify_column(ev.x)
        if not iid or not col:
            return
        row, c = self.chain.index(iid), int(col[1:]) - 1
        if row >= len(self.raw):
            return
        q, buy = None, False
        if c in (COL_C_BID, COL_C_ASK):
            q, buy = self.raw[row][1], c == COL_C_ASK
        elif c in (COL_P_BID, COL_P_ASK):
            q, buy = self.raw[row][2], c == COL_P_ASK
        if not isinstance(q, dict):
            return
        sym = js(q, 'symbol')
        self.add_leg(sym, intent_for(self.positions_json, sym, buy))
        if len(self.ticket) == 1:
            self.limit.delete(0, 'end')
            self.limit.insert(0, jmoney(q, 'ask' if buy else 'bid'))

    def add_leg(self, sym, intent):
        for l in self.ticket:
            if l[0] == sym and l[1] == intent:
                l[2] += 1
                self.set_ticket(self.ticket)
                return
        self.set_ticket(self.ticket + [[sym, intent, 1]])

    def set_ticket(self, t):
        self.ticket = t
        fill_table(self.legs, [[s, i, str(r)] for s, i, r in t])
        self.submit.configure(state='disabled')

    def _leg_index(self):
        sel = self.legs.selection()
        return self.legs.index(sel[0]) if sel else -1

    def flip(self):
        i = self._leg_index()
        if 0 <= i < len(self.ticket):
            self.ticket[i][1] = {'BTO': 'STO', 'STO': 'BTO', 'BTC': 'STC'}.get(self.ticket[i][1], 'BTC')
            self.set_ticket(self.ticket)

    def remove(self):
        i = self._leg_index()
        if 0 <= i < len(self.ticket):
            del self.ticket[i]
        self.set_ticket(self.ticket)

    def tell(self, title, text, warn=False):
        from tkinter import messagebox
        (messagebox.showwarning if warn else messagebox.showinfo)(title, text, parent=self.root)

    def build(self):
        sel = self.chain.selection()
        if not sel or not self.raw:
            self.tell('Template', 'Select a strike in the chain first.')
            return
        legs, why = template_legs(self.raw, self.chain.index(sel[0]), self.template.current(), list(self.exp.cget('values')),
                                  self.exp.get(), self.chain_json)
        if legs is None:
            self.tell('Calendar', why)
            return
        self.limit.delete(0, 'end')
        self.type.current(0)
        self.set_ticket(legs)

    def ticket_order(self):
        try:
            qty = int(self.qty.get())
        except ValueError:
            qty = 1
        return ticket_json(self.ticket, qty, self.type.get(), self.tif.get(), self.limit.get(), self.stop.get())

    def preview(self):
        o, why = self.ticket_order()
        if o is None:
            self.tell('Ticket', why)
            return
        st, r = self.api.post('/api/preview', o)
        self.preview_box.delete('1.0', 'end')
        if st != 200:
            self.preview_box.insert('1.0', 'Preview failed: ' + (js(r, 'error') if 'error' in r else 'HTTP %d' % st))
            self.submit.configure(state='disabled')
            return
        text, ok, curve = preview_text(r)
        self.preview_box.insert('1.0', text)
        draw_payoff(self.payoff, curve, self.spot_value, 'Ticket payoff at its first expiry', self.pal)
        self.previewed = o
        self.submit.configure(state='normal' if ok else 'disabled')

    def do_submit(self):
        from tkinter import messagebox
        o, _ = self.ticket_order()
        if o is None or o != self.previewed:
            self.submit.configure(state='disabled')
            self.tell('Submit', 'The ticket changed since its preview: preview it again.')
            return
        if not messagebox.askokcancel('Submit virtual order', 'Send this virtual order to the ooa engine?\n\n' + self.preview_box.get('1.0', 'end'),
                                      parent=self.root):
            return
        st, r = self.api.post('/api/order', o)
        if st == 200:
            self.tell('Order', 'Order %s: %s' % (js(r, 'order_id'), js(r, 'state')))
        else:
            self.tell('Order', 'Order not accepted: ' + (js(r, 'reason') or js(r, 'error')), True)
        self.submit.configure(state='disabled')
        self.refresh()

    def _order_id(self):
        r = selected_row(self.working)
        return int(r[0]) if r else -1

    def cancel(self):
        i = self._order_id()
        if i >= 0:
            self.api.post('/api/cancel', {'order_id': i})
            self.refresh()

    def modify(self):
        from tkinter import simpledialog
        i = self._order_id()
        if i < 0:
            return
        lim = simpledialog.askstring('Modify order %d' % i, 'New limit (blank = unchanged)', parent=self.root) or ''
        qty = simpledialog.askstring('Modify order %d' % i, 'New total quantity (blank = unchanged)', parent=self.root) or ''
        body = {'order_id': i}
        if lim.strip():
            body['limit'] = lim.strip()
        if qty.strip():
            body['qty'] = int(qty) if qty.strip().lstrip('-').isdigit() else 0
        st, r = self.api.post('/api/replace', body)
        self.tell('Modify', 'Replaced by order %s (%s)' % (js(r, 'order_id'), js(r, 'state')) if st == 200 else
                  'Not replaced: ' + js(r, 'reason') + js(r, 'error'), st != 200)
        self.refresh()

    def close_position(self):
        r = selected_row(self.positions)
        if not r:
            return
        inst, q = r[0], int(r[1] or 0)
        if not inst.startswith('O:') or q == 0:
            self.tell('Close', 'Only option positions close from here.')
            return
        self.qty.delete(0, 'end')
        self.qty.insert(0, str(abs(q)))
        self.type.current(0)
        self.limit.delete(0, 'end')
        self.set_ticket([[inst[2:], 'STC' if q > 0 else 'BTC', 1]])
        self.preview()

    def demo_ticket(self):
        """For the snapshot: a bull call spread at the middle strike, previewed."""
        if not self.raw or self.demo_done:
            return
        self.demo_done = True
        kids = self.chain.get_children()
        self.chain.selection_set(kids[len(self.raw) // 2])
        self.template.current(0)
        self.build()
        self.preview()


def main(argv=None):
    o = parse_options(sys.argv[1:] if argv is None else argv, 'ooa_manual_trader',
                      'OOA Manual Trader: virtual option orders through the ooa engine')
    if o['dump']:
        sys.stdout.write(dump(o))
        return 0
    app = TraderApp(o)
    if o['snapshot']:
        def ready():
            if not app.has_data():
                return False
            if not app.demo_done:
                app.demo_ticket()
                return False
            return True
        arm_snapshot(app.root, o['snapshot'], o['snapshot_delay_ms'], ready)
    app.root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
