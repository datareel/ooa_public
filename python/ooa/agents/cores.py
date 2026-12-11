# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Model cores (port of cpp/src/agents/cores and ooa_prod's `ooa cores`): several AI trader cores under one root
(<root>/<name>/core.json, registry.json names the production core), added / removed / edited / promoted while one
host runs them, each with its own virtual account (journal.jsonl, resumed after a restart).

    python3 -m ooa.agents.cores_cli list|show|presets|add|enable|disable|remove|promote|scoreboard|site|admin|host
           [--root DIR]   (default $OOA_DATA/cores, else ~/ooa_data/cores)

The host replays a recorded or synthetic stream (--data csv:FILE|db:DIR|synthetic[:SEED], paced with --pace-ms) or
polls Alpaca live (ooa.marketdata.alpaca_live), as ooa_prod's host does (cores_cli.cores_host).
"""
import fcntl
import os
import re
import signal
import sys
import threading
import time

from ..core.calendar import eastern_iso
from ..core.clock import system_wall
from ..core.contract import default_contract
from ..core.occ import parse_occ
from ..trading.recovery import recover_journal
from ..trading.session import Session, SessionConfig
from . import njson
from .ai_trader import AiTrader, AiTraderConfig, trader_config_from_json
from .scoreboard import format_scoreboard, scoreboard


def _wall():
    return system_wall()


def _slurp(p):
    return njson.read_text(p) if os.path.isfile(p) else ''


def write_atomic(p, text):
    """'' or why: through a temporary file and a rename (a reader sees the old file or the new one)."""
    tmp = p + '.tmp.%d' % os.getpid()
    try:
        with open(tmp, 'w') as f:
            f.write(text)
    except OSError:
        return 'cannot write ' + tmp
    try:
        os.replace(tmp, p)
    except OSError as e:
        try:
            os.remove(tmp)
        except OSError:
            pass
        return 'cannot write %s: %s' % (p, e.strerror)
    return ''


def wall_stamp():
    t = eastern_iso(_wall())[:19]
    return ''.join(c if c.isdigit() else '-' for c in t if c.isdigit() or c == 'T')


def valid_core_name(name):
    if not name or len(name) > 64 or name[0] in '_-':
        return False
    return all(c.isascii() and (c.isalnum() or c in '_-') for c in name)


def production_core(root):
    r = njson.parse(_slurp(os.path.join(root, 'registry.json')))
    return njson.value(r, 'production', '') if isinstance(r, dict) else ''


class CoreInfo:
    def __init__(self):
        self.name, self.role, self.enabled, self.removed = '', 'candidate', True, False
        self.description, self.folder, self.manifest_text = '', '', ''
        self.cfg = AiTraderConfig()
        self.error = ''


def read_core(root, name):
    """(CoreInfo, '') or (None, error)."""
    folder = os.path.join(root, name)
    f = os.path.join(folder, 'core.json')
    if not valid_core_name(name) or not os.path.exists(f):
        return None, 'no core %s in %s' % (name, root)
    c = CoreInfo()
    c.name, c.folder, c.manifest_text = name, folder, _slurp(f)
    c.role = 'production' if production_core(root) == name else 'candidate'
    j = njson.parse(c.manifest_text)
    if not isinstance(j, dict):
        c.enabled, c.error = False, 'core.json is not a JSON object'
        return c, ''
    c.enabled = njson.value(j, 'enabled', True)
    c.removed = njson.value(j, 'removed', False)
    c.description = njson.value(j, 'description', '')
    c.cfg = trader_config_from_json(j)
    c.cfg.name, c.cfg.enabled = name, c.enabled
    if not c.cfg.underlyings:
        c.error = 'core.json has no underlyings'
    return c, ''


def list_cores(root):
    out = []
    try:
        names = os.listdir(root)
    except OSError:
        return out
    for n in names:
        if not os.path.isdir(os.path.join(root, n)) or not valid_core_name(n) or not os.path.exists(os.path.join(root, n, 'core.json')):
            continue
        c, _ = read_core(root, n)
        if c is not None:
            out.append(c)
    return sorted(out, key=lambda c: c.name.encode())


def core_add(root, name, manifest):
    if not valid_core_name(name):
        return "bad core name '%s' (letters, digits, _ and -)" % name
    if not isinstance(manifest, dict):
        return "a core's manifest must be a JSON object"
    folder = os.path.join(root, name)
    if os.path.exists(os.path.join(folder, 'core.json')):
        return 'core %s already exists' % name
    manifest['name'] = name
    if 'enabled' not in manifest:
        manifest['enabled'] = True
    if not trader_config_from_json(manifest).underlyings:
        return 'a core needs underlyings'
    try:
        os.makedirs(folder, exist_ok=True)
    except OSError as e:
        return 'cannot create %s: %s' % (folder, e.strerror)
    err = write_atomic(os.path.join(folder, 'core.json'), njson.dump(manifest, 2) + '\n')
    if err:
        return err
    if not production_core(root):   # the first core of a root is its production core
        return write_atomic(os.path.join(root, 'registry.json'), njson.dump({'production': name}, 2) + '\n')
    return ''


def core_set_enabled(root, name, enabled):
    c, err = read_core(root, name)
    if c is None:
        return err
    j = njson.parse(c.manifest_text)
    if not isinstance(j, dict):
        return name + ': core.json is not a JSON object'
    j['enabled'] = enabled
    return write_atomic(os.path.join(c.folder, 'core.json'), njson.dump(j, 2) + '\n')


def core_remove(root, name):
    c, err = read_core(root, name)
    if c is None:
        return err
    if c.role == 'production':
        return name + ' is the production core: promote another core first'
    j = njson.parse(c.manifest_text)
    if not isinstance(j, dict):
        j = {}
    j['removed'] = True
    return write_atomic(os.path.join(c.folder, 'core.json'), njson.dump(j, 2) + '\n')


def core_move_removed(root, name):
    """(moved_to, '') or ('', error)."""
    c, err = read_core(root, name)
    if c is None:
        return '', err
    if not c.removed:
        return '', name + ' is not removed'
    dest_dir = os.path.join(root, '_removed')
    os.makedirs(dest_dir, exist_ok=True)
    dest = os.path.join(dest_dir, name + '-' + wall_stamp())
    i = 2
    while os.path.exists(dest):
        dest = os.path.join(dest_dir, '%s-%s-%d' % (name, wall_stamp(), i))
        i += 1
    try:
        os.rename(c.folder, dest)
    except OSError as e:
        return '', 'cannot move %s: %s' % (c.folder, e.strerror)
    return dest, ''


def core_promote(root, name):
    c, err = read_core(root, name)
    if c is None:
        return err
    if c.error:
        return name + ': ' + c.error
    r = njson.parse(_slurp(os.path.join(root, 'registry.json')))
    if not isinstance(r, dict):
        r = {}
    r['production'] = name
    return write_atomic(os.path.join(root, 'registry.json'), njson.dump(r, 2) + '\n')


def load_preset(traders_file, preset):
    """(manifest, '') or (None, error)."""
    j = njson.parse(_slurp(traders_file))
    if not isinstance(j, dict) or not isinstance(j.get('traders'), list):
        return None, traders_file + ': expected {"traders": [...]}'
    for t in j['traders']:
        if isinstance(t, dict) and njson.value(t, 'name', '') == preset:
            return t, ''
    return None, 'no preset %s in %s' % (preset, traders_file)


def preset_names(traders_file):
    j = njson.parse(_slurp(traders_file))
    if isinstance(j, dict) and isinstance(j.get('traders'), list):
        return [njson.value(t, 'name', '') for t in j['traders'] if isinstance(t, dict)]
    return []


# ---- the host ----

class FeedQueue:
    """One core's market records (the host's feed): next() blocks until a record or the end."""

    def __init__(self):
        self._cv = threading.Condition()
        self._q = []
        self._done = False
        self.error = ''

    def push(self, r):
        with self._cv:
            self._q.append(r)
            self._cv.notify_all()

    def finish(self):
        with self._cv:
            self._done = True
            self._cv.notify_all()

    def next(self):
        with self._cv:
            while not self._q and not self._done:
                self._cv.wait()
            return self._q.pop(0) if self._q else None


class _Running:
    def __init__(self):
        self.name = self.manifest_text = ''
        self.journal = self.session = self.trader = self.queue = self.thread = None
        self.started = 0
        self.positions, self.have_positions, self.snapshot_due = [], False, False


class CoreHost:
    def __init__(self, root, base, prompt, clock):
        self.root, self.base, self.prompt, self.clock = root, base, prompt, clock
        os.makedirs(root, exist_ok=True)
        self._mu = threading.Lock()
        self._scan_mu = threading.Lock()
        self.running_ = {}
        self.refused = {}

    def log(self, core, action, detail):
        with open(os.path.join(self.root, 'host.log'), 'a') as f:
            f.write('%s %s %s%s\n' % (eastern_iso(_wall())[:19], core, action, ': ' + detail if detail else ''))

    def _start(self, c):
        """'' and why, or the refusal."""
        r = _Running()
        r.name, r.manifest_text = c.name, c.manifest_text
        jpath = os.path.join(c.folder, 'journal.jsonl')
        resume = os.path.exists(jpath) and os.path.getsize(jpath) > 0
        rec = None
        if resume:
            rec, err = recover_journal(jpath)
            if rec is None:
                return False, 'journal does not recover: ' + err
            if not rec.ok():
                return False, 'journal recovery check failed: ' + rec.check_json().dump()
        try:
            r.journal = open(jpath, 'a', buffering=1)   # every line reaches the file at once (recovery reads it)
        except OSError:
            return False, 'cannot write ' + jpath
        cfg = SessionConfig(starting_cash=c.cfg.starting_cash, account_type=c.cfg.account_type, fees=self.base.fees,
                            fill=self.base.fill, model_vol=self.base.model_vol, rate=self.base.rate,
                            check_invariants=self.base.check_invariants, early=self.base.early, dividends=self.base.dividends)
        r.started = self.clock()
        r.session = Session(cfg, r.journal, r.started)
        if resume:
            r.session.restore(rec.ledger, rec.working, rec.next_order_id, rec.check_json())
        r.trader = AiTrader(c.cfg, c.folder, self.prompt)
        r.trader.attach(r.session)
        r.queue = FeedQueue()
        with self._mu:
            self.running_[c.name] = r
        r.thread = threading.Thread(target=r.session.run, args=(r.queue,), daemon=True)
        r.thread.start()
        return True, 'resumed from its journal' if resume else 'new account'

    @staticmethod
    def _stop(r):
        r.queue.finish()   # the session takes what was fed to it, writes its final snapshot and returns
        r.thread.join()
        r.journal.close()

    def rescan(self):
        with self._scan_mu:
            changes, wanted, listed, removed = [], {}, set(), []
            for c in list_cores(self.root):
                listed.add(c.name)
                if c.removed:
                    removed.append(c.name)
                    continue
                if c.error:
                    if self.refused.get(c.name) != c.error:
                        changes.append((c.name, 'refused', c.error))
                    self.refused[c.name] = c.error
                    continue
                if c.enabled:
                    wanted[c.name] = c
            for k in [k for k in self.refused if k not in listed or k in wanted]:
                del self.refused[k]
            with self._mu:
                stopping = [self.running_.pop(k) for k in sorted(self.running_) if k not in wanted]
            for r in stopping:
                self._stop(r)
                changes.append((r.name, 'stopped', 'removed' if r.name not in listed or r.name in removed else 'disabled'))
            for n in removed:
                to, why = core_move_removed(self.root, n)
                changes.append((n, 'removed', 'moved to ' + to) if to else (n, 'refused', why))
            for name in sorted(wanted, key=lambda s: s.encode()):
                c = wanted[name]
                with self._mu:
                    r = self.running_.get(name)
                if r is not None:
                    if r.manifest_text != c.manifest_text:
                        with r.session.mutex:
                            r.trader.update_config(c.cfg)
                        r.manifest_text = c.manifest_text
                        changes.append((name, 'updated', 'core.json applied in place'))
                    continue
                ok, why = self._start(c)
                if ok:
                    self.refused.pop(name, None)
                    changes.append((name, 'started', why))
                elif self.refused.get(name) != why:
                    self.refused[name] = why
                    changes.append((name, 'refused', why))
            for ch in changes:
                self.log(*ch)
            self.write_status()
            return changes

    def feed(self, rec):
        with self._mu:
            for r in self.running_.values():
                r.queue.push(rec)

    def underlyings(self):
        with self._mu:
            return sorted({u for r in self.running_.values() for u in r.trader.underlyings()})

    def running(self):
        with self._mu:
            return sorted(self.running_)

    @staticmethod
    def _lock_soon(lock):
        """The lock when it is free within ~50 ms (a core in a model run holds its session lock for the whole run)."""
        for _ in range(50):
            if lock.acquire(blocking=False):
                return True
            time.sleep(0.001)
        return False

    def _positions(self):
        """Every running core's positions without blocking on a core busy in a model run (its last read is used)."""
        with self._scan_mu:
            with self._mu:
                rs = list(self.running_.values())
            out = []
            for r in rs:
                got = self._lock_soon(r.session.mutex)
                if not got and not r.have_positions:
                    r.session.mutex.acquire()
                    got = True
                if got:
                    try:
                        r.positions, r.have_positions = r.session.positions(), True
                    finally:
                        r.session.mutex.release()
                out += r.positions
            return out

    def snapshot_all(self):
        """A snapshot line in every running core's journal; a core busy in a model run is written by snapshot_due()
        once the run ends. Returns the cores still due."""
        with self._mu:
            for r in self.running_.values():
                r.snapshot_due = True
        return self.snapshot_due()

    def snapshot_due(self):
        with self._scan_mu:
            with self._mu:
                rs = [r for r in self.running_.values() if r.snapshot_due]
            due = 0
            for r in rs:
                done = False
                for _ in range(50):
                    done = r.session.try_snapshot_now()
                    if done:
                        break
                    time.sleep(0.001)
                if done:
                    r.snapshot_due = False
                else:
                    due += 1
            return due

    def held_strikes(self):
        out = {}
        for p in self._positions():
            if p.qty == 0 or not p.instrument.startswith('O:'):
                continue
            occ, _ = parse_occ(p.instrument[2:])
            if occ is None:
                continue
            und, k = default_contract(occ).underlying, occ.strike_milli / 1000.0
            lo, hi = out.get(und, (k, k))
            out[und] = (min(lo, k), max(hi, k))
        return out

    def held_contracts(self):
        return {p.instrument[2:] for p in self._positions() if p.qty != 0 and p.instrument.startswith('O:')}

    def stop_all(self):
        with self._mu:
            stopping = [self.running_[k] for k in sorted(self.running_)]
            self.running_.clear()
        for r in stopping:
            self._stop(r)
            self.log(r.name, 'stopped', 'host stopping')
        if stopping:
            self.write_status('stopped')

    def write_status(self, state='running'):
        s = {'pid': os.getpid(), 'time': eastern_iso(_wall())[:19], 'state': state, 'production': production_core(self.root),
             'cores': []}
        with self._mu:
            for k in sorted(self.running_, key=lambda s: s.encode()):
                s['cores'].append({'name': k, 'started': eastern_iso(self.running_[k].started)[:19]})
        if self.refused:
            s['refused'] = dict(self.refused)
        write_atomic(os.path.join(self.root, 'host.json'), njson.dump(s, 2) + '\n')
