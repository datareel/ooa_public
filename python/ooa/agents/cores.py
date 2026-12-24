# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Model cores (port of cpp/src/agents/cores and ooa_prod's `ooa cores`): several AI trader cores under one root
(<root>/<name>/core.json, registry.json names the production core), added / removed / edited / promoted while one
host runs them, each with its own virtual account (journal.jsonl, resumed after a restart).

    python3 -m ooa.agents.cores_cli list|show|presets|add|set|check|enable|disable|remove|promote|host-show|host-set
           |reload-keys|scoreboard|site|admin|host [--root DIR]   (default $OOA_DATA/cores, else ~/ooa_data/cores)

A removed or disabled core stops once it holds nothing; until then it drains: no new entries, waiting entry orders
cancelled, open entries managed to their exit (also after a restart). An edited core.json is checked first
(core_manifest.py): one that is wrong, or that loosens a risk limit without stating it, is refused and the core runs on
with its settings. Every change is in host.log and, with each setting before and after, in changes.jsonl;
<name>/core.applied.json is what the host last ran the core with.

The host replays a recorded or synthetic stream (--data csv:FILE|db:DIR|synthetic[:SEED], paced with --pace-ms) or
polls Alpaca live (ooa.marketdata.alpaca_live), as ooa_prod's host does (cores_cli.cores_host).
"""
import os
import threading
import time
from collections import namedtuple
from dataclasses import replace

from ..core.calendar import days_from_civil, eastern_iso, utc_to_eastern_date
from ..core.clock import system_wall
from ..core.contract import default_contract
from ..core.occ import parse_occ
from ..marketdata.alpaca_live import FarRange
from ..trading.orders import working
from ..trading.recovery import recover_journal
from ..trading.session import Session
from . import njson
from .ai_trader import AiTrader, AiTraderConfig, trader_config_from_json
from .core_manifest import check_core_manifest, limit_changes, manifest_diff, same_json, set_setting, unknown_core_settings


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


def journal_holds(journal):
    """What a core's journal still holds ("2 positions and 1 working order"), '' when nothing (or it does not recover)."""
    if not os.path.exists(journal) or os.path.getsize(journal) == 0:
        return ''
    rec, _ = recover_journal(journal)
    if rec is None:
        return ''

    def many(n, what):
        return '%d %s%s' % (n, what, '' if n == 1 else 's')
    out = []
    if rec.ledger.open_instruments():
        out.append(many(len(rec.ledger.open_instruments()), 'position'))
    if rec.working:
        out.append(many(len(rec.working), 'working order'))
    return ' and '.join(out)


def _lock_soon(lock, ms=250):
    """The lock when it is free soon: a session holds it for microseconds per market record, but for the whole of a model
    run (seconds to minutes), which the host's main loop must not wait out."""
    for _ in range(ms):
        if lock.acquire(blocking=False):
            return True
        time.sleep(0.001)
    return False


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
        self.broker = None   # core.json "broker": this version sends no orders to a broker, so such a core is not started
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
    # One of the wrong type is named by check_core_manifest below; it neither enables nor removes a core
    c.enabled = j['enabled'] is True if 'enabled' in j else True
    c.removed = j.get('removed') is True
    if isinstance(j.get('description'), str):
        c.description = j['description']
    c.broker = j.get('broker')
    c.error = check_core_manifest(j)
    if c.broker is not None and not isinstance(c.broker, dict):
        c.error = 'core.json "broker" must be an object'
    if not c.error:
        c.cfg = trader_config_from_json(j)
    c.cfg.name, c.cfg.enabled = name, c.enabled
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
    bad = check_core_manifest(manifest)
    if bad:
        return bad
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


def core_set(root, name, settings, allow_looser):
    """Set settings of a core by their dotted names ([('limits.max_open_contracts', '20')]); the whole result is checked
    first and nothing is written when it is wrong. allow_looser: a person said yes to a looser risk limit.
    (what changed, '') or (None, why)."""
    c, err = read_core(root, name)
    if c is None:
        return None, err
    before, j = njson.parse(c.manifest_text), njson.parse(c.manifest_text)
    if not isinstance(before, dict):
        return None, name + ': core.json is not a JSON object'
    for k, v in settings:
        if k in ('name', 'removed'):
            return None, k + ' is not set here (ooa cores add, remove)'
        bad = set_setting(j, k, v)
        if bad:
            return None, bad
    bad = check_core_manifest(j)
    if bad:
        return None, name + ': ' + bad
    for k, _ in settings:
        if '.' not in k and k not in before and k in unknown_core_settings(j):
            return None, k + ' is not a setting of a core'
    if not check_core_manifest(before):   # a broken file is only repaired: there is nothing to compare with
        loosened, silent = limit_changes(before, j)
        if silent:
            return None, 'this would loosen a risk limit through its default: ' + silent[0] + ' (write the value)'
        if loosened and not allow_looser:
            return None, 'this loosens a risk limit: ' + '; '.join(loosened) + ' (add --allow-looser to do it)'
    err = write_atomic(os.path.join(c.folder, 'core.json'), njson.dump(j, 2) + '\n')
    return (None, err) if err else (manifest_diff(before, j), '')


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
    held = journal_holds(os.path.join(c.folder, 'journal.jsonl'))
    if held:
        return '', name + ' still holds ' + held + ': the host manages it until it holds nothing, then moves it'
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


# action: started | stopped | updated | refused | removed | draining | resumed; settings: updated: manifest_diff's list
Change = namedtuple('Change', 'core action detail settings', defaults=(None,))


class _Running:
    def __init__(self):
        self.name = self.manifest_text = ''
        self.journal = self.session = self.trader = self.queue = self.thread = None
        self.started = 0
        self.positions, self.have_positions, self.snapshot_due = [], False, False
        self.refused_text = ''   # the last edit that was refused (logged once until the file changes)
        self.draining = False
        self.far = {}            # its far chain by underlying (under _mu; the feeder reads it)
        self.shared = 0          # the version of the shared settings it has


class CoreHost:
    def __init__(self, root, base, prompt, clock):
        self.root, self.base, self.prompt, self.clock = root, base, prompt, clock
        os.makedirs(root, exist_ok=True)
        self._mu = threading.Lock()        # running_
        self._scan_mu = threading.Lock()   # one rescan at a time; held while a _Running is used outside _mu
        self.running_ = {}
        self.refused = {}                  # core -> why (logged once until it changes)
        self._held = {}                    # core -> (its journal's size and time, holds something)
        self._shared = 0

    def log(self, c):
        """A change to host.log and changes.jsonl."""
        now = eastern_iso(_wall())[:19]
        with open(os.path.join(self.root, 'host.log'), 'a') as f:
            f.write('%s %s %s%s\n' % (now, c.core, c.action, ': ' + c.detail if c.detail else ''))
        j = {'time': now, 'core': c.core, 'action': c.action, 'detail': c.detail}
        if c.settings is not None:
            j['settings'] = c.settings
        with open(os.path.join(self.root, 'changes.jsonl'), 'a') as f:
            f.write(njson.dump(j) + '\n')

    @staticmethod
    def _flat(r):
        """Nothing held and no order working; False too when the core is busy in a model run (asked again)."""
        if not _lock_soon(r.session.mutex, 2000):
            return False
        try:
            return not any(p.qty for p in r.session.positions()) and not any(working(o.state) for o in r.session.orders.values())
        finally:
            r.session.mutex.release()

    def _holds_something(self, c):
        """A core that is not running and not wanted: does its journal still hold something (read again when it changes)."""
        j = os.path.join(c.folder, 'journal.jsonl')
        try:
            st = os.stat(j)
        except OSError:
            return False
        stamp = (st.st_size, st.st_mtime_ns)
        if self._held.get(c.name, (None, False))[0] != stamp:
            self._held[c.name] = (stamp, bool(journal_holds(j)))
        return self._held[c.name][1]

    def _apply_edit(self, r, c, changes):
        """'' when the edit was applied, else why it was refused."""
        before, after = njson.parse(r.manifest_text), njson.parse(c.manifest_text)
        now = r.trader.cfg   # the account's own settings cannot change under its history
        if now.starting_cash != c.cfg.starting_cash or now.account_type != c.cfg.account_type:
            return 'starting_cash and account_type belong to the account (its history): add a new core for a new account'
        loosened, silent = limit_changes(before, after)
        if silent:
            return 'a risk limit would be loosened by its default: ' + silent[0] + ' (write the value in core.json)'
        detail = 'core.json applied in place'
        if c.broker is not None:
            detail += '; its "broker" change waits for this core\'s next start (disable, then enable; the host runs on)'
        detail += ''.join('; LOOSER ' + l for l in loosened) + ''.join('; not a setting: ' + u for u in unknown_core_settings(after))
        with r.session.mutex:
            r.trader.update_config(c.cfg)
        r.manifest_text = c.manifest_text
        write_atomic(os.path.join(c.folder, 'core.applied.json'), c.manifest_text)
        changes.append(Change(c.name, 'updated', detail, manifest_diff(before, after)))
        return ''

    def _start(self, c):
        """(started, why)."""
        r = _Running()
        r.name, r.manifest_text, r.shared = c.name, c.manifest_text, self._shared
        jpath = os.path.join(c.folder, 'journal.jsonl')
        resume = os.path.exists(jpath) and os.path.getsize(jpath) > 0
        rec = None
        if resume:
            rec, err = recover_journal(jpath)
            if rec is None:
                return False, 'journal does not recover: ' + err
            # A new core stopped hard before its first snapshot has none to compare with: its books come from its fills
            if rec.mismatches:
                return False, 'journal recovery check failed: ' + rec.check_json().dump()
        if c.broker is not None:
            return False, 'this build sends no orders outside the fill simulator (a core with a "broker" setting is not started)'
        try:
            r.journal = open(jpath, 'a', buffering=1)   # every line reaches the file at once (recovery reads it)
        except OSError:
            return False, 'cannot write ' + jpath
        cfg = replace(self.base, starting_cash=c.cfg.starting_cash, account_type=c.cfg.account_type)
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

    def set_shared(self, base, prompt):
        """New shared settings (fees, quote ages, the prompt) for every core, those that start later too. Each running core
        takes them between two decisions: one busy in a model run at the next rescan after it."""
        with self._scan_mu:
            self.base = replace(self.base, fees=base.fees, max_quote_age_sec=base.max_quote_age_sec, max_stock_age_sec=base.max_stock_age_sec)
            self.prompt = prompt
            self._shared += 1
            with self._mu:
                rs = [self.running_[k] for k in sorted(self.running_)]
            for r in rs:
                self._give_shared(r)

    def _give_shared(self, r):
        """False: busy, asked again at the next rescan."""
        if r.shared == self._shared:
            return True
        if not _lock_soon(r.session.mutex):
            return False
        try:
            r.session.set_fees(self.base.fees)
            r.session.set_max_quote_age(self.base.max_quote_age_sec, self.base.max_stock_age_sec)
            r.trader.set_prompt(self.prompt)
            r.shared = self._shared
        finally:
            r.session.mutex.release()
        return True

    def rescan(self):
        """Compare the root with the running cores and start / drain / stop / update them; the [Change]s."""
        with self._scan_mu:
            changes = []
            listed = {c.name: c for c in list_cores(self.root)}
            with self._mu:
                run = dict(self.running_)

            def order(d):
                return sorted(d, key=lambda s: s.encode())

            def refuse(name, why):   # said once until it changes
                if self.refused.get(name) != why:
                    changes.append(Change(name, 'refused', why))
                self.refused[name] = why

            def drains(c):
                return ('removed' if c is None or c.removed else 'disabled') + ': no new entries; it stops when what it holds is closed'
            # The cores that run: edited, drained or stopped. Each is asked only when it is free: one busy in a model run is
            # looked at again at the next rescan, and the others do not wait for it
            stop_now = []
            for name in order(run):
                r, c = run[name], listed.get(name)
                self._give_shared(r)
                gone = c is None or c.removed
                if not gone and c.error:   # a wrong edit: the core runs on with the settings it has
                    if r.refused_text != c.manifest_text:
                        changes.append(Change(name, 'refused', c.error + '; it runs on with its settings'))
                    r.refused_text = c.manifest_text
                    self.refused[name] = c.error
                    continue
                if gone or not c.enabled:
                    r.trader.stop_entries()
                    if self._flat(r):
                        stop_now.append(name)
                        continue
                    if not r.draining:
                        if not _lock_soon(r.session.mutex):
                            continue
                        r.session.mutex.release()
                        r.trader.set_draining(True)
                        r.draining = True
                        if self._flat(r):
                            stop_now.append(name)   # only waiting entry orders, cancelled now
                        else:
                            changes.append(Change(name, 'draining', drains(c)))
                    continue
                if not _lock_soon(r.session.mutex):
                    continue
                r.session.mutex.release()
                if r.manifest_text == c.manifest_text:
                    r.refused_text = ''
                    self.refused.pop(name, None)
                elif r.refused_text != c.manifest_text:
                    bad = self._apply_edit(r, c, changes)
                    if bad:
                        r.refused_text = c.manifest_text
                        self.refused[name] = bad
                        changes.append(Change(name, 'refused', bad + '; it runs on with its settings'))
                    else:
                        r.refused_text = ''
                        self.refused.pop(name, None)
                if r.draining or r.trader.draining:   # enabled again
                    r.trader.set_draining(False)
                    if r.draining:
                        changes.append(Change(name, 'resumed', 'enabled again: it plans new entries'))
                    r.draining = False
            with self._mu:
                stopping = [self.running_.pop(n) for n in stop_now]
            for r in stopping:
                self._stop(r)
                c = listed.get(r.name)
                changes.append(Change(r.name, 'stopped', 'removed' if c is None or c.removed else 'disabled'))
                del run[r.name]
            # The cores that do not run: started, or a removed one moved out
            for name in order(listed):
                c = listed[name]
                if name in run:
                    continue
                wanted = c.enabled and not c.removed
                if wanted and c.error:
                    refuse(name, c.error)
                    continue
                # Removed or disabled with something still held (a restart while it drained): it runs on, draining
                drain = not wanted and not c.error and self._holds_something(c)
                if wanted or drain:
                    ok, why = self._start(c)
                    if not ok:
                        refuse(name, why)
                        continue
                    self.refused.pop(name, None)
                    changes.append(Change(name, 'started', why))
                    if drain:
                        with self._mu:
                            r = self.running_[name]
                        r.trader.set_draining(True)
                        r.draining = True
                        changes.append(Change(name, 'draining', drains(c)))
                    # An edit made while no host ran is on record too. As in ooa_prod, only for a core edited in place
                    # before: its first start writes no core.applied.json (nlohmann's discarded != object is false)
                    applied = os.path.join(c.folder, 'core.applied.json')
                    before, after = njson.parse(_slurp(applied)), njson.parse(c.manifest_text)
                    if isinstance(before, dict) and not same_json(before, after):
                        detail = 'core.json was edited while it did not run'
                        if not check_core_manifest(before):
                            detail += ''.join('; LOOSER ' + l for l in limit_changes(before, after)[0])
                        changes.append(Change(name, 'updated', detail, manifest_diff(before, after)))
                        write_atomic(applied, c.manifest_text)
                    continue
                if not c.removed:
                    if c.error:
                        refuse(name, c.error)
                    else:
                        self.refused.pop(name, None)
                    continue
                to, why = core_move_removed(self.root, name)
                if to:
                    self.refused.pop(name, None)
                    changes.append(Change(name, 'removed', 'moved to ' + to))
                else:
                    refuse(name, why)
            for k in [k for k in self.refused if k not in listed]:   # forget cores that are gone
                del self.refused[k]
            for ch in changes:
                self.log(ch)
            self.write_status()
            return changes

    def feed(self, rec):
        with self._mu:
            for r in self.running_.values():
                if not rec.far or rec.underlying in r.far:
                    r.queue.push(rec)

    def far_ranges(self, common_max_days):
        """The cores' far chains (core.json "far_chain", and every contract held beyond the common poll's max_days), by
        underlying, for the poller; feed() gives each core the far quotes of its own names only."""
        out = {}
        today = days_from_civil(utc_to_eastern_date(self.clock())[0])
        with self._scan_mu:
            with self._mu:
                rs = [self.running_[k] for k in sorted(self.running_)]
            for r in rs:
                own = {}
                if not _lock_soon(r.session.mutex):   # busy: what it had
                    own = r.far
                else:
                    try:
                        f = r.trader.cfg.far
                        if f.on:
                            for u in r.trader.cfg.underlyings:
                                own[u] = FarRange(f.right, f.min_days, f.max_days, f.min_otm_pct, f.max_otm_pct)
                        for p in r.session.positions():
                            occ = parse_occ(p.instrument[2:])[0] if p.qty and p.instrument.startswith('O:') else None
                            days = days_from_civil(occ.expiry) - today if occ is not None else 0
                            if occ is None or days <= common_max_days:
                                continue
                            k = occ.strike_milli / 1000.0   # its own expiration and strike, whatever far_chain says now
                            x = FarRange(occ.right.value, days, days, 20.0, 20.0, k, k)
                            u = default_contract(occ).underlying
                            if u in own:
                                own[u].add(x)
                            else:
                                own[u] = x
                    finally:
                        r.session.mutex.release()
                for u, x in own.items():
                    if u in out:
                        out[u].add(x)
                    else:
                        out[u] = replace(x)
                with self._mu:
                    r.far = own
        return out

    def underlyings(self):
        # What a core holds stays polled when its name leaves the core's list: its exits need the quotes
        out = set()
        for p in self._positions():
            if p.qty == 0:
                continue
            if p.instrument.startswith('S:'):
                out.add(p.instrument[2:])
            elif p.instrument.startswith('O:'):
                occ, _ = parse_occ(p.instrument[2:])
                if occ is not None:
                    out.add(default_contract(occ).underlying)
        with self._mu:
            for r in self.running_.values():
                out.update(r.trader.underlyings())
        return sorted(out)

    def running(self):
        with self._mu:
            return sorted(self.running_)

    def _positions(self):
        """Every running core's positions without blocking on a core busy in a model run (its last read is used)."""
        with self._scan_mu:
            with self._mu:
                rs = list(self.running_.values())
            out = []
            for r in rs:
                got = _lock_soon(r.session.mutex)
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

    def held_strikes(self, max_days=100000):
        """The strikes the running cores hold, by underlying: (lowest, highest), of the contracts the common poll asks for
        only: a far one (beyond max_days) would widen everybody's window."""
        today = days_from_civil(utc_to_eastern_date(self.clock())[0])
        out = {}
        for p in self._positions():
            if p.qty == 0 or not p.instrument.startswith('O:'):
                continue
            occ, _ = parse_occ(p.instrument[2:])
            if occ is None or days_from_civil(occ.expiry) - today > max_days:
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
            self.log(Change(r.name, 'stopped', 'host stopping'))
        if stopping:
            self.write_status('stopped')

    def write_status(self, state='running'):
        s = {'pid': os.getpid(), 'time': eastern_iso(_wall())[:19], 'state': state, 'production': production_core(self.root),
             'cores': []}
        with self._mu:
            for k in sorted(self.running_, key=lambda s: s.encode()):
                s['cores'].append({'name': k, 'started': eastern_iso(self.running_[k].started)[:19],
                                   'draining': self.running_[k].draining})
        if self.refused:
            s['refused'] = dict(self.refused)
        write_atomic(os.path.join(self.root, 'host.json'), njson.dump(s, 2) + '\n')
