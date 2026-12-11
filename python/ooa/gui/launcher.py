# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OOA apps launcher (Tk; ooa_prod cpp/src/gui/ooa_launcher): one tile per app of the launcher config, grouped and
coloured by group, a dot for running (green) or cannot start (red); a click starts the app (its output in
~/.cache/ooa_public_launcher/<name>.log). The config is ~/.config/ooa/ooa_public_launcher.cfg ($OOA_LAUNCHER_CONFIG),
copied from automate/ooa_launcher.example.cfg on the first run; the same format as ooa_prod's.

    python3 -m ooa.gui.launcher [--config=FILE] [--snapshot=FILE] [--dump]
"""
import os
import re
import shlex
import shutil
import subprocess
import sys

from .common import GROUP_COLOURS, arm_snapshot, palette, tk_root

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
TILE, GAP, PAD, COLUMNS = 96, 6, 8, 9


def config_file():
    return os.environ.get('OOA_LAUNCHER_CONFIG') or os.path.expanduser('~/.config/ooa/ooa_public_launcher.cfg')


def example_file():
    return os.path.join(REPO, 'automate', 'ooa_launcher.example.cfg')


def parse_config(text):
    """(title, [app dicts], [errors]) as launcher_config.h's ParseConfig."""
    launcher, apps, errors, names = {}, [], [], set()
    section, app = '', None
    for n, line in enumerate(text.split('\n'), 1):
        t = line.strip(' \t\r\n')
        if not t or t[0] in '#;':
            continue
        if t[0] == '[':
            e = t.find(']')
            if e < 2:
                errors.append('line %d: a section without ]' % n)
                app, section = None, ''
                continue
            section = t[1:e].strip()
            if section == 'launcher':
                app = None
                continue
            if section in names:
                errors.append('line %d: [%s] again (the first one is kept)' % (n, section))
                app, section = None, '\x01'
                continue
            names.add(section)
            app = {'name': section, 'command': '', 'description': '', 'group': 'Apps', 'label': '', 'added': ''}
            apps.append(app)
            continue
        eq = t.find('=')
        if eq < 0:
            eq = t.find(':')
        if eq < 0:
            errors.append('line %d: not key = value' % n)
            continue
        k, v = t[:eq].strip().lower(), t[eq + 1:].strip()
        if section == 'launcher':
            launcher[k] = v
            continue
        if app is None:
            if section != '\x01':
                errors.append('line %d: %s outside a section' % (n, k))
            continue
        if k in ('command', 'description', 'label', 'added'):
            app[k] = v
        elif k == 'group':
            app['group'] = v or 'Apps'
    return launcher.get('title') or 'OOA apps', apps, errors


def short_label(name):
    skip = {'ooa', 'and', 'the', 'of', 'in', 'a'}
    base, extra = name, ''
    m = re.match(r'^(.*)\(([^()]*)\)\s*$', name)
    if m:
        base, extra = m.group(1).strip(), m.group(2)
    words_all = re.findall(r'[A-Za-z0-9]+', base)
    words = [w for w in words_all if w.lower() not in skip] or words_all or ['?']
    t = words[0][:3] if len(words) == 1 else ''.join(w[0] for w in words[:4])
    t = t.upper()
    return t + ('.' + extra[:2].lower() if extra else '')


def tile_name(name):
    return name[4:] if len(name) > 4 and name.startswith('OOA ') else name


def tile_order(apps):
    groups = []
    for a in apps:
        if a['group'] not in groups:
            groups.append(a['group'])
    return [a for g in groups for a in apps if a['group'] == g], groups


def expand(cmd):
    return (cmd.replace('{repo}', os.environ.get('OOA_PUBLIC_REPO') or REPO).replace('{home}', os.path.expanduser('~'))
            .replace('{data}', os.environ.get('OOA_DATA') or os.path.expanduser('~/ooa_data')))


def problem(cmd):
    """'' when the command's program can start, else why not."""
    try:
        argv = shlex.split(expand(cmd))
    except ValueError as e:
        return str(e)
    if not argv:
        return 'no command'
    p = argv[0]
    if os.sep in p:
        return '' if os.access(p, os.X_OK) else p + ' is not executable'
    return '' if shutil.which(p) else p + ' not found'


def read_config(path):
    if not os.path.exists(path) and os.path.exists(example_file()):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        shutil.copyfile(example_file(), path)
    try:
        return parse_config(open(path).read())
    except OSError:
        return 'OOA apps', [], ['cannot read ' + path]


def dump(path):
    title, apps, errors = read_config(path)
    ordered, groups = tile_order(apps)
    out = '%s (%s)\n' % (title, path)
    for a in ordered:
        why = problem(a['command'])
        out += '  [%s] %-6s %-28s %-8s %s\n' % (a['group'], a['label'] or short_label(a['name']), tile_name(a['name']),
                                                 'ok' if not why else 'PROBLEM', why or a['description'])
    for e in errors:
        out += '  config: ' + e + '\n'
    return out


class LauncherApp:
    def __init__(self, path):
        import tkinter as tk
        self.path, self.pal, self.procs = path, palette(), {}
        self.root = root = tk_root('OOA apps', (TILE * COLUMNS + GAP * (COLUMNS - 1) + 2 * PAD, 380), self.pal)
        self.canvas = tk.Canvas(root, highlightthickness=0, bg=self.pal['bg'])
        self.canvas.pack(fill='both', expand=True)
        self.canvas.bind('<Button-1>', self.click)
        menu = tk.Menu(root)
        menu.add_command(label='Reload', command=self.load)
        menu.add_command(label='Edit config', command=lambda: subprocess.Popen(['xdg-open', self.path]))
        root.config(menu=menu)
        self.load()
        self.tick()

    def load(self):
        title, apps, self.errors = read_config(self.path)
        self.root.title(title)
        self.apps, groups = tile_order(apps)
        self.colours = {g: GROUP_COLOURS[i % len(GROUP_COLOURS)] for i, g in enumerate(groups)}
        self.paint()

    def tick(self):
        self.root.after(2000, lambda: (self.paint(), self.tick()))

    def paint(self):
        c = self.canvas
        c.delete('all')
        cols = max(1, (max(c.winfo_width(), 400) - 2 * PAD + GAP) // (TILE + GAP))
        for i, a in enumerate(self.apps):
            x, y = PAD + (i % cols) * (TILE + GAP), PAD + (i // cols) * (TILE + GAP)
            col = self.colours[a['group']]
            c.create_rectangle(x, y, x + TILE, y + TILE, fill=col, outline=col)
            label = a['label'] or short_label(a['name'])
            c.create_text(x + TILE // 2, y + TILE // 2 - 6, text=label, fill='white', font=('Sans', 15 if len(label) > 4 else 19, 'bold'))
            c.create_text(x + TILE // 2, y + TILE - 14, text=tile_name(a['name'])[:16], fill='white', font=('Sans', 7))
            p = self.procs.get(a['name'])
            why = problem(a['command'])
            dot = '#dc3c3c' if why else '#46dc5a' if p is not None and p.poll() is None else '#c8c8c8'
            c.create_oval(x + TILE - 16, y + 6, x + TILE - 6, y + 16, fill=dot, outline='white')
        if self.errors:
            c.create_text(PAD, max(c.winfo_height(), 200) - 16, anchor='w', text='config: ' + '; '.join(self.errors), fill=self.pal['down'])

    def click(self, ev):
        cols = max(1, (max(self.canvas.winfo_width(), 400) - 2 * PAD + GAP) // (TILE + GAP))
        col, row = (ev.x - PAD) // (TILE + GAP), (ev.y - PAD) // (TILE + GAP)
        i = row * cols + col
        if ev.x < PAD or ev.y < PAD or col >= cols or i >= len(self.apps):
            return
        a = self.apps[i]
        if problem(a['command']):
            return
        logdir = os.path.expanduser('~/.cache/ooa_public_launcher')
        os.makedirs(logdir, exist_ok=True)
        log = open(os.path.join(logdir, re.sub(r'_+', '_', re.sub(r'[^A-Za-z0-9_.-]', '_', a['name'])).strip('_') + '.log'), 'a')
        env = dict(os.environ, PYTHONPATH=os.path.join(os.environ.get('OOA_PUBLIC_REPO') or REPO, 'python'))
        self.procs[a['name']] = subprocess.Popen(shlex.split(expand(a['command'])), stdout=log, stderr=log, env=env, start_new_session=True)
        self.paint()


def main(argv=None):
    path, snapshot, dump_only = config_file(), '', False
    for a in (sys.argv[1:] if argv is None else argv):
        k, _, v = a.partition('=')
        if k == '--config':
            path = v
        elif k == '--snapshot':
            snapshot = v
        elif k == '--dump':
            dump_only = True
        elif k in ('--help', '-?'):
            print(__doc__)
            return 0
        else:
            print('ERROR - Unknown argument ' + a, file=sys.stderr)
            return 1
    if dump_only:
        sys.stdout.write(dump(path))
        return 0
    app = LauncherApp(path)
    if snapshot:
        arm_snapshot(app.root, snapshot, 2500, lambda: True)
    app.root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
