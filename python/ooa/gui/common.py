# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Shared pieces of the OOA Tk windows (ooa_prod cpp/src/gui gui_common and view_common carried over): the API
client, the number formats, the colours (light or dark), the payoff chart, table helpers, window options and the
--snapshot PNG."""
import json
import os
import subprocess
import sys

from ..api.http_api import http_local_request


def num(v, decimals=2):
    """1,234.56 (C's %.*f with thousands separators)."""
    s = '%.*f' % (decimals, v)
    neg = s.startswith('-')
    body = s[1:] if neg else s
    ip, dot, fp = body.partition('.')
    groups = []
    while len(ip) > 3:
        groups.insert(0, ip[-3:])
        ip = ip[:-3]
    groups.insert(0, ip)
    return ('-' if neg else '') + ','.join(groups) + (dot + fp if dot else '')


def money(v, sign=False):
    """$1,234.56 / -$1,234.56, $1.23M from a million (view_common's Money)."""
    a = abs(v)
    pre = '-' if v < 0 else ('+' if sign else '')
    if a >= 1000000:
        return '%s$%.2fM' % (pre, a / 1000000)
    return pre + '$' + num(a)


def jd(j, k, d=0.0):
    v = j.get(k) if isinstance(j, dict) else None
    return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else d


def js(j, k):
    if not isinstance(j, dict) or k not in j or j[k] is None:
        return ''
    v = j[k]
    if isinstance(v, str):
        return v
    from ..agents import njson
    return njson.dump(v)


def jmoney(j, k):
    v = j.get(k) if isinstance(j, dict) else None
    if not isinstance(v, (int, float)) or isinstance(v, bool):
        return '-'
    return num(float(v))


class ApiClient:
    """The ooa engine's local API (127.0.0.1:PORT)."""

    def __init__(self, port=0):
        self.port = port if port > 0 else 8787

    def get(self, path):
        """(json, '') or (None, why)."""
        st, body = http_local_request(self.port, 'GET', path)
        if st == 0:
            return None, 'the ooa engine is not answering on 127.0.0.1:%d' % self.port
        try:
            out = json.loads(body)
        except ValueError:
            out = None
        if st != 200 or out is None:
            return None, out['error'] if isinstance(out, dict) and 'error' in out else 'HTTP %d' % st
        return out, ''

    def post(self, path, body):
        """(status, json): status 0 when the engine is not reachable."""
        st, resp = http_local_request(self.port, 'POST', path, json.dumps(body))
        try:
            out = json.loads(resp)
        except ValueError:
            out = {}
        return st, out if isinstance(out, dict) else {}


def parse_options(argv, program, description, extra=()):
    """--port=N --underlying=T --snapshot=FILE --snapshot-delay=MS --dump (and extra keys); exits on --help."""
    o = {'port': int(os.environ.get('OOA_API_PORT') or 8787), 'underlying': '', 'snapshot': '', 'snapshot_delay_ms': 3000, 'dump': False}
    for a in argv:
        k, _, v = a.partition('=')
        if k == '--port':
            o['port'] = int(v or 0)
        elif k == '--underlying':
            o['underlying'] = v
        elif k == '--snapshot':
            o['snapshot'] = v
        elif k == '--snapshot-delay':
            o['snapshot_delay_ms'] = int(v or 0)
        elif k == '--dump':
            o['dump'] = True
        elif k[2:] in extra:
            o[k[2:]] = v
        elif k in ('--help', '-?', '--version'):
            print('%s\nUsage: %s [--port=N] [--underlying=TICKER] [--snapshot=FILE.png] [--dump]\n'
                  '  --port=N           the ooa engine\'s API port (default $OOA_API_PORT or 8787)\n'
                  '  --underlying=T     the ticker to show first\n'
                  '  --snapshot=FILE    write the window to a PNG once it has its data, then exit\n'
                  '  --dump             print what the window shows as text and exit (no display needed)' % (description, program))
            sys.exit(0)
        else:
            print('ERROR - Unknown argument ' + a, file=sys.stderr)
            sys.exit(1)
    return o


def dump_table(title, cols, rows):
    """A table as text: a title, then the columns and rows separated by two spaces."""
    w = [len(c.lstrip('<')) for c in cols]
    for r in rows:
        for i, c in enumerate(r[:len(w)]):
            w[i] = max(w[i], len(c))
    out = [title] if title else []
    out.append('  '.join(c.lstrip('<').ljust(w[i]) for i, c in enumerate(cols)).rstrip())
    for r in rows:
        out.append('  '.join(str(c).ljust(w[i]) if (i == 0 or cols[i].startswith('<')) else str(c).rjust(w[i])
                             for i, c in enumerate(r[:len(w)])).rstrip())
    return '\n'.join(out) + '\n'


# ---- colours (view_common's palette) ----

LIGHT = dict(bg='#f6f5f1', surface='#fcfcfb', surface2='#f0efea', border='#e2e0d8', text='#0b0b0b', text2='#52514e', muted='#8a8880',
             accent='#2a78d6', up='#0b7a0b', down='#c0392b', warn='#8a5a00', grid='#e6e4dd')
DARK = dict(bg='#121211', surface='#1a1a19', surface2='#232321', border='#33322f', text='#f0efec', text2='#c3c2b7', muted='#8f8e86',
            accent='#3987e5', up='#4cc04c', down='#ef6b5e', warn='#f0c060', grid='#2b2b29')
GROUP_COLOURS = ['#2f6fb0', '#b0582f', '#3c8a4a', '#7a4fa8', '#a8862f', '#2f8f8f', '#a83f6a']


def palette():
    """Dark when the desktop prefers it (GNOME color-scheme / GTK_THEME), as the C++ windows follow it."""
    dark = 'dark' in os.environ.get('GTK_THEME', '').lower()
    if not dark:
        try:
            r = subprocess.run(['gsettings', 'get', 'org.gnome.desktop.interface', 'color-scheme'], capture_output=True, text=True,
                               timeout=2)
            dark = 'dark' in r.stdout
        except (OSError, subprocess.SubprocessError):
            pass
    return dict(DARK if dark else LIGHT)


# ---- Tk helpers (imported lazily so --dump needs no display) ----

def tk_root(title, size, pal):
    import tkinter as tk
    from tkinter import ttk
    root = tk.Tk(className=title.split(' (')[0].replace(' ', '_').lower())
    root.title(title)
    set_ooa_icon(root)
    add_help_menu(root)
    root.geometry('%dx%d' % size)
    root.configure(bg=pal['bg'])
    style = ttk.Style(root)
    try:
        style.theme_use('clam')
    except Exception:
        pass
    style.configure('.', background=pal['bg'], foreground=pal['text'], fieldbackground=pal['surface'])
    style.configure('Treeview', background=pal['surface'], foreground=pal['text'], fieldbackground=pal['surface'], rowheight=20)
    style.configure('Treeview.Heading', background=pal['surface2'], foreground=pal['text'])
    style.configure('TNotebook.Tab', background=pal['surface2'], foreground=pal['text'], padding=(10, 4))
    return root


REPO_DIR = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def _read(path):
    try:
        with open(path, encoding='utf-8') as f:
            return f.read()
    except OSError:
        return ''


def about_text():
    version = _read(os.path.join(REPO_DIR, 'version.txt')).strip() or 'unknown'
    return ('Open Options Analysis (OOA), part of ocacore\n'
            'ooa_public version %s\n'
            'Copyright (C) 2026 DataReel Software Development\n\n'
            'This program is free software under the GNU General Public License version 3 or (at your option) '
            'any later version, with the additional terms in NOTICE (Help > Legal Notices). It comes with NO '
            'WARRANTY. The full license is in the LICENSE file and at https://www.gnu.org/licenses/gpl-3.0.html.'
            '\n\nNOT FINANCIAL ADVICE: for data analysis only.' % version)


def _legal_window(win, title, text):
    """A scrolled, read-only text window (NOTICE is too long for a message box)."""
    import tkinter as tk
    from tkinter import ttk
    top = tk.Toplevel(win)
    top.title(title)
    frame = ttk.Frame(top, padding=8)
    frame.pack(fill='both', expand=True)
    box = tk.Text(frame, wrap='word', width=78, height=30)
    bar = ttk.Scrollbar(frame, orient='vertical', command=box.yview)
    box.configure(yscrollcommand=bar.set)
    box.insert('1.0', text)
    box.configure(state='disabled')
    bar.pack(side='right', fill='y')
    box.pack(side='left', fill='both', expand=True)
    ttk.Button(top, text='OK', command=top.destroy).pack(pady=(0, 8))
    top.bind('<Escape>', lambda _e: top.destroy())
    return top


def add_help_menu(win):
    """A Help menu on a Tk window's menu bar: Legal Notices shows NOTICE (the GNU GPL v3 or later with its section 7
    terms; not financial advice), About OOA the version and copyright (ooa_prod view_common AddOoaHelpMenu's twin)."""
    import tkinter as tk
    bar = tk.Menu(win, tearoff=False)
    helpm = tk.Menu(bar, tearoff=False)
    notice = os.path.join(REPO_DIR, 'NOTICE')
    helpm.add_command(label='Legal Notices', command=lambda: _legal_window(
        win, 'OOA legal notices', _read(notice) or 'NOTICE not found: %s' % notice))
    helpm.add_command(label='About OOA', command=lambda: _legal_window(win, 'About OOA', about_text()))
    bar.add_cascade(label='Help', menu=helpm)
    win.config(menu=bar)
    win._ooa_help_menu = bar
    return bar


ICON_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icons')
ICON_SIZES = (256, 128, 64, 48, 32, 16)


def set_ooa_icon(root):
    """The OOA site style icon (docs/images/ooa_icon, owner 12/08) on the title bar and task bar, as SetOoaIcons."""
    import tkinter as tk
    imgs = []
    for sz in ICON_SIZES:
        path = os.path.join(ICON_DIR, 'ooa_icon_%d.png' % sz)
        try:
            imgs.append(tk.PhotoImage(master=root, file=path))
        except Exception:
            pass
    if imgs:
        root.iconphoto(True, *imgs)
        root._ooa_icons = imgs      # Tk drops a PhotoImage with no Python reference


def make_table(parent, cols):
    """A ttk.Treeview with the C++ list's columns: (name, width); a leading '<' or the first column: left aligned."""
    from tkinter import ttk
    frame = ttk.Frame(parent)
    ids = ['c%d' % i for i in range(len(cols))]
    t = ttk.Treeview(frame, columns=ids, show='headings', selectmode='browse')
    for i, (name, width) in enumerate(cols):
        left = i == 0 or name.startswith('<')
        t.heading(ids[i], text=name.lstrip('<'))
        t.column(ids[i], width=width, anchor='w' if left else 'e', stretch=False)
    sb = ttk.Scrollbar(frame, orient='vertical', command=t.yview)
    t.configure(yscrollcommand=sb.set)
    t.pack(side='left', fill='both', expand=True)
    sb.pack(side='right', fill='y')
    t.frame = frame
    return t


def fill_table(t, rows):
    """Replace the rows, keeping the selected row (by its first cell)."""
    sel = t.selection()
    key = t.item(sel[0])['values'][0] if sel else None
    t.delete(*t.get_children())
    for r in rows:
        iid = t.insert('', 'end', values=[str(c) for c in r])
        if key is not None and r and str(r[0]) == str(key):
            t.selection_set(iid)


def selected_row(t):
    sel = t.selection()
    return [str(v) for v in t.item(sel[0])['values']] if sel else None


def draw_payoff(canvas, curve, spot, title, pal):
    """The payoff chart (PayoffPanel): green above zero, red below, the spot dashed."""
    c = canvas
    c.delete('all')
    w, h = max(c.winfo_width(), 360), max(c.winfo_height(), 180)
    c.create_rectangle(0, 0, w, h, fill=pal['surface'], outline='')
    c.create_text(8, 4, anchor='nw', text=title or 'Payoff at expiry', fill=pal['text'], font=('Sans', 9, 'bold'))
    if len(curve) < 2:
        c.create_text(8, h // 2, anchor='w', text='Preview an order (or hold positions) to see its payoff', fill=pal['muted'])
        return
    L, R, T, B = 62, 10, 24, 22
    x0, x1 = curve[0][0], curve[-1][0]
    y0, y1 = min(0.0, min(p[1] for p in curve)), max(0.0, max(p[1] for p in curve))
    if y1 - y0 < 1e-9:
        y1 = y0 + 1
    pad = (y1 - y0) * 0.08
    y0, y1 = y0 - pad, y1 + pad
    X = lambda v: L + round((v - x0) / (x1 - x0) * (w - L - R)) if x1 != x0 else L  # noqa: E731
    Y = lambda v: T + round((y1 - v) / (y1 - y0) * (h - T - B))  # noqa: E731
    c.create_line(L, Y(0), w - R, Y(0), fill=pal['grid'])
    c.create_text(L - 14, Y(0) - 7, anchor='nw', text='0', fill=pal['muted'], font=('Sans', 8))
    c.create_text(2, T - 6, anchor='nw', text=money(y1 - pad), fill=pal['muted'], font=('Sans', 8))
    c.create_text(2, h - B - 8, anchor='nw', text=money(y0 + pad), fill=pal['muted'], font=('Sans', 8))
    c.create_text(L, h - B + 4, anchor='nw', text=num(x0), fill=pal['muted'], font=('Sans', 8))
    c.create_text(w - R, h - B + 4, anchor='ne', text=num(x1), fill=pal['muted'], font=('Sans', 8))
    if x0 < spot < x1:
        c.create_line(X(spot), T, X(spot), h - B, fill=pal['accent'], dash=(4, 3))
        c.create_text(X(spot) + 4, T, anchor='nw', text='spot ' + num(spot), fill=pal['accent'], font=('Sans', 8))
    for i in range(1, len(curve)):
        a, b = curve[i - 1][1], curve[i][1]
        c.create_line(X(curve[i - 1][0]), Y(a), X(curve[i][0]), Y(b), fill=pal['up'] if (a + b) / 2 >= 0 else pal['down'], width=2)


def arm_snapshot(root, path, delay_ms, ready):
    """Write the window to a PNG (ImageMagick's import) once ready() and delay_ms passed (at most 30 s), then exit."""
    import time
    start = time.monotonic()

    def tick():
        el = (time.monotonic() - start) * 1000
        if el < delay_ms or (not ready() and el < 30000):
            root.after(250, tick)
            return
        root.update()
        ok, why = grab_window(root, path)
        print('Snapshot written: ' + path if ok else 'ERROR - Cannot write %s (%s)' % (path, why), file=sys.stderr)
        root.destroy()
        sys.exit(0 if ok else 1)
    root.after(250, tick)


def grab_window(root, path):
    """(True, '') or (False, why): the window's pixels to a PNG (Pillow's X grab, else ImageMagick's import)."""
    import time
    box = (root.winfo_rootx(), root.winfo_rooty(), root.winfo_rootx() + root.winfo_width(), root.winfo_rooty() + root.winfo_height())
    why = ''
    for attempt in range(5):   # the first grab of a fresh X server can fail: try again
        try:
            from PIL import ImageGrab
            ImageGrab.grab(bbox=box, xdisplay=os.environ.get('DISPLAY')).save(path)
            return True, ''
        except Exception as e:
            why = str(e)
        r = subprocess.run(['import', '-window', str(root.winfo_id()), path], capture_output=True, text=True)
        if r.returncode == 0:
            return True, ''
        why += '; import: ' + r.stderr.strip()
        time.sleep(1)
        root.update()
    return False, why
