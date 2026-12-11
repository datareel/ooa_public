# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OOA AI Traders (Tk; ooa_prod cpp/src/gui/ooa_ai_traders): the AI options traders' scoreboard (best net after AI
first), the selected trader's decisions and playbook, Kill / Resume (its KILL file). Reads the traders' folders
directly (ooa.agents.scoreboard).

    python3 -m ooa.gui.ai_traders [--dir=DIR] [--snapshot=FILE] [--dump]     DIR: default $OOA_DATA/traders
"""
import os
import sys

from ..agents import njson
from ..agents.scoreboard import scoreboard
from ..core.cxxsort import cxx_sort
from .common import arm_snapshot, dump_table, fill_table, js, make_table, num, palette, selected_row, tk_root

BOARD_COLS = [('Trader', 170), ('Equity', 100), ('P&L', 90), ('Win %', 70), ('W/L', 60), ('Max DD', 90), ('Fill cost', 90), ('AI cost', 80),
              ('Net after AI', 100), ('Runs', 60), ('Refused', 70), ('<Status', 220)]
DECISION_COLS = [('Time (ET)', 150), ('Run', 50), ('<Entry / exit', 420), ('<Outcome', 110), ('<Why / plan', 520)]


def board_rows(d):
    rows = cxx_sort(scoreboard(d), lambda a, b: a.net_after_ai > b.net_after_ai)
    return [[s.name, num(s.equity / 1e4), num(s.pnl / 1e4), num(s.win_rate, 1), '%d/%d' % (s.wins, s.losses), num(s.max_drawdown / 1e4),
             num((s.spread_cost + s.fees) / 1e4), num(s.ai_cost), num(s.net_after_ai), str(s.runs), str(s.refused), s.status] for s in rows]


def decision_rows(folder):
    rows = []
    for line in njson.lines(os.path.join(folder, 'decisions.jsonl')):
        j = njson.parse(line)
        if not isinstance(j, dict):
            continue
        time, run = js(j, 'time'), js(j, 'run')
        if 'exit' in j:
            rows.append([time, '', 'exit of order %s: %s' % (js(j, 'entry_order'), js(j, 'exit')), js(j, 'state'), js(j, 'reason')])
            continue
        if j.get('ok') is not True:
            rows.append([time, run, '(no plan)', 'model failed', js(j, 'why')])
            continue
        if not j.get('entries'):
            rows.append([time, run, '(no entries)', '', js(j, 'plan_reason')])
            continue
        for e in j['entries']:
            legs = ' '.join('%s %s' % (js(l, 'intent'), js(l, 'symbol')) for l in e.get('legs', []) if isinstance(l, dict)) if isinstance(e, dict) else ''
            why = js(e, 'why')
            rows.append([time, run, js(e, 'qty') + 'x ' + legs, js(e, 'status'), (why + '  |  ' if why else '') + js(e, 'reason')])
    rows.reverse()
    return rows[:300]


def playbook_text(folder, name):
    t = njson.read_text(os.path.join(folder, 'playbook.md'))
    return 'Playbook of %s:\n\n%s' % (name, t or '(none written yet)')


def default_dir():
    return (os.environ.get('OOA_DATA') or os.environ.get('HOME', '') + '/ooa_data') + '/traders'


def dump(d):
    rows = board_rows(d)
    if not rows:
        return 'No AI traders in %s yet: run automate/ooa_ai_traders.sh demo\n' % d
    out = dump_table('AI traders scoreboard (%d in %s)' % (len(rows), d), [c for c, _ in BOARD_COLS], rows)
    best = rows[0][0]
    out += '\n' + dump_table('Decisions of ' + best, [c for c, _ in DECISION_COLS], decision_rows(os.path.join(d, best))[:30])
    return out + '\n' + playbook_text(os.path.join(d, best), best) + '\n'


class TradersApp:
    def __init__(self, d):
        import tkinter as tk
        from tkinter import ttk
        self.d, self.pal = d, palette()
        self.root = root = tk_root('OOA AI Traders (virtual)', (1500, 820), self.pal)
        self.loaded = False
        bar = ttk.Frame(root)
        bar.pack(fill='x', padx=6, pady=6)
        self.title = ttk.Label(bar, text='Scoreboard: ' + d, font=('Sans', 10, 'bold'))
        self.title.pack(side='left', fill='x', expand=True)
        ttk.Button(bar, text='Kill...', command=self.kill).pack(side='left', padx=4)
        ttk.Button(bar, text='Resume', command=self.resume).pack(side='left', padx=4)
        ttk.Button(bar, text='Refresh', command=self.load).pack(side='left', padx=4)
        split = ttk.PanedWindow(root, orient='vertical')
        split.pack(fill='both', expand=True)
        bf = ttk.Frame(split)
        self.board = make_table(bf, BOARD_COLS)
        self.board.frame.pack(fill='both', expand=True)
        split.add(bf, weight=1)
        lower = ttk.PanedWindow(split, orient='horizontal')
        df = ttk.Frame(lower)
        self.decisions = make_table(df, DECISION_COLS)
        self.decisions.frame.pack(fill='both', expand=True)
        lower.add(df, weight=3)
        self.playbook = tk.Text(lower, wrap='word', bg=self.pal['surface'], fg=self.pal['text'])
        lower.add(self.playbook, weight=1)
        split.add(lower, weight=2)
        self.board.bind('<<TreeviewSelect>>', lambda e: self.load_trader())
        self.load()
        kids = self.board.get_children()
        if kids:
            self.board.selection_set(kids[0])   # the best trader first selected
            self.load_trader()
        self.tick()

    def tick(self):
        self.root.after(5000, lambda: (self.load(), self.tick()))

    def selected(self):
        r = selected_row(self.board)
        return r[0] if r else ''

    def load(self):
        rows = board_rows(self.d)
        fill_table(self.board, rows)
        self.title.configure(text='AI traders scoreboard (%d in %s)' % (len(rows), self.d) if rows else
                             'No AI traders in %s yet: run automate/ooa_ai_traders.sh demo' % self.d)
        self.load_trader()
        self.loaded = True

    def load_trader(self):
        t = self.selected()
        if not t:
            return
        fill_table(self.decisions, decision_rows(os.path.join(self.d, t)))
        self.playbook.delete('1.0', 'end')
        self.playbook.insert('1.0', playbook_text(os.path.join(self.d, t), t))

    def kill(self):
        from tkinter import simpledialog
        t = self.selected()
        if not t:
            return
        why = simpledialog.askstring('Kill ' + t, 'Why (kept in its KILL file)', initialvalue='stopped by hand', parent=self.root)
        if not why:
            return
        with open(os.path.join(self.d, t, 'KILL'), 'w') as f:
            f.write(why + '\n')
        self.load()

    def resume(self):
        t = self.selected()
        if not t:
            return
        try:
            os.remove(os.path.join(self.d, t, 'KILL'))
        except OSError:
            pass
        self.load()


def main(argv=None):
    d, snapshot, dump_only = default_dir(), '', False
    for a in (sys.argv[1:] if argv is None else argv):
        k, _, v = a.partition('=')
        if k == '--dir':
            d = v
        elif k == '--snapshot':
            snapshot = v
        elif k == '--dump':
            dump_only = True
        elif k in ('--help', '-?'):
            print('OOA AI Traders: the AI options traders\' scoreboard, decisions, playbooks and kill switch\n'
                  'Usage: ooa_ai_traders [--dir=DIR] [--snapshot=FILE] [--dump]\n'
                  '  --dir=DIR         the traders\' folders (default $OOA_DATA/traders)\n'
                  '  --snapshot=FILE   write the window to a PNG once it has its data, then exit\n'
                  '  --dump            print the scoreboard and the best trader\'s decisions as text and exit')
            return 0
        else:
            print('ERROR - Unknown argument ' + a, file=sys.stderr)
            return 1
    if dump_only:
        sys.stdout.write(dump(d))
        return 0
    app = TradersApp(d)
    if snapshot:
        arm_snapshot(app.root, snapshot, 2500, lambda: app.loaded)
    app.root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
