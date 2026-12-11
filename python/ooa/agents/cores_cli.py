# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""`ooa cores` of the Python development version (ooa_prod cpp/src/api/ooa_cli.cpp cmd_cores):

  python3 -m ooa.agents.cores_cli list|status | presets | show NAME | add NAME [--preset P | --file core.json]
         [--underlyings T1,T2] [--description TEXT] [--cash N] [--disabled] | enable|disable|remove|promote NAME
         | scoreboard | site [--out DIR] [--max-trades N] [--max-runs N] | admin [--out DIR] [--data DIR]
         | host --data csv:FILE|db:DIR|synthetic[:SEED] [--pace-ms N] [--rescan-sec 5] [--minutes M] [--fees FILE]
         [--root DIR] [--presets FILE]

The host replays a stream (--data) or polls Alpaca live (no --data: [--feed opra] [--poll-seconds 15]
[--strike-pct 15] [--polls N] [--osa-data DIR] [--osa-bars DIR|off] [--shared-feed DIR|off] [--db DIR|off]
[--db-keep-days 90] [--db-min-free-gb 50] [--request-poll-seconds 240] [--request-strike-pct 0] [--request-ttl-min 45]
[--snapshot-sec 300] [--standalone]),
as ooa_prod's host does.
"""
import fcntl
import os
import signal
import sys
import threading
import time

from ..core.clock import system_wall
from ..store.chain_store import ChainStore
from ..trading.run import make_source
from ..trading.session import SessionConfig
from . import njson
from .osa_signals import publish_osa_watch
from .cores import (CoreHost, core_add, core_move_removed, core_promote, core_remove, core_set_enabled, list_cores, load_preset,
                    preset_names, production_core, read_core)
from .scoreboard import format_scoreboard, scoreboard
from .site_export import public_ai_core, write_admin_export, write_site_export
from .traders import load_prompt, parse_args


def fail(why):
    print('ooa: ' + why, file=sys.stderr)
    return 1


def cores_root(a):
    if 'root' in a:
        return a['root']
    return (os.environ.get('OOA_DATA') or (os.environ.get('HOME', '') + '/ooa_data')) + '/cores'


def presets_file(a):
    if 'presets' in a:
        return a['presets']
    return (os.environ.get('OOA_REPO') or (os.environ.get('HOME', '') + '/git/ooa_prod')) + '/automate/ooa_traders.example.json'


def live_host(root):
    h = njson.parse(njson.read_text(os.path.join(root, 'host.json')))
    if not isinstance(h, dict) or njson.value(h, 'state', '') != 'running':
        return None
    pid = njson.value(h, 'pid', 0)
    if pid <= 0 or not os.path.exists('/proc/%d' % pid):
        return None
    return h


def _split_list(s):
    return [x for x in s.split(',') if x]


def _parent(root):
    """std::filesystem::path(root).parent_path() ('a/b/' -> 'a/b', 'a/b' -> 'a')."""
    if root.endswith('/') and root != '/':
        return root[:-1]
    return os.path.dirname(root)


def polled_names(host, shared_dir, request_ttl_min, max_polled=80):
    """(names to poll, requested names): the running cores' underlyings first, then the names other programs ask
    the shared feed for (<shared_dir>/requests/*.txt, one ticker a line, # comments; a file not rewritten for
    request_ttl_min minutes is dropped), at most max_polled in all."""
    u = host.underlyings()
    requested = set()
    if not shared_dir:
        return u, requested
    rdir = os.path.join(shared_dir, 'requests')
    files = []
    try:
        for n in os.listdir(rdir):
            p = os.path.join(rdir, n)
            if not n.endswith('.txt') or n == '.txt':
                continue
            try:
                if time.time() - os.path.getmtime(p) > request_ttl_min * 60:
                    continue   # stale: the caller stopped asking
            except OSError:
                continue
            files.append(p)
    except OSError:
        pass
    for f in sorted(files):
        for line in njson.lines(f):
            if len(u) >= max_polled:
                break
            t = ''
            for ch in line:
                if ch == '#':
                    break
                if not ch.isspace():
                    t += ch.upper() if 'a' <= ch <= 'z' else ch
            ok = bool(t) and len(t) <= 6 and t[0].isascii() and t[0].isalpha()
            ok = ok and all(ch.isascii() and (ch.isalnum() or ch == '.') for ch in t)
            if ok and t not in u:
                u.append(t)
                requested.add(t)
    return u, requested


def cores_host(a, root, http_get=None):
    """The cores host: a replay (--data) or live Alpaca polling (keys in APCA_API_KEY_ID / APCA_API_SECRET_KEY;
    http_get replaces the HTTP client in tests)."""
    from ..marketdata.alpaca_live import AlpacaConfig, AlpacaLiveSource, alpaca_keys_present, https_get
    from ..marketdata.oi_import import load_osa_chain_open_interest
    from ..marketdata.options_activity import ActivityTracker
    from ..store.quote_recorder import QuoteRecorder, RecorderConfig
    os.makedirs(root, exist_ok=True)
    lock = open(os.path.join(root, 'host.lock'), 'a')
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return fail('another cores host runs on ' + root)
    base = SessionConfig()
    if 'fees' in a:
        err = base.fees.load(a['fees'])
        if err:
            return fail(err)
    prompt = load_prompt(a)
    rescan_sec = max(1, int(a.get('rescan-sec', '5') or 0))
    minutes = int(a.get('minutes', '0') or 0)
    pace_ms = max(0, int(a.get('pace-ms', '0') or 0))
    replay = 'data' in a
    first, src, live, ac = None, None, None, AlpacaConfig()
    if replay:
        data = a['data']
        store = ChainStore()
        if data.startswith('db:'):
            err = store.open(data[3:], False)
            if err:
                return fail(err)
        elif not (data.startswith('csv:') or data.startswith('synthetic')):
            return fail('cores host --data csv:FILE|db:DIR|synthetic[:SEED]')
        src = make_source(a, store)
        first = src.next()
    else:
        base.live = True
        ac.feed = a.get('feed', 'opra')
        ac.poll_seconds = max(1, int(a.get('poll-seconds', '15') or 0))
        ac.strike_pct = max(0.0, float(a.get('strike-pct', '15') or 0))
        ac.max_polls = int(a.get('polls', '0') or 0)
        if http_get is None and not alpaca_keys_present(ac):
            return fail('Alpaca keys are not set (APCA_API_KEY_ID / APCA_API_SECRET_KEY)')
    last_ts = [first.ts if first is not None else 0]
    host = CoreHost(root, base, prompt, (lambda: last_ts[0] if last_ts[0] else system_wall()) if replay else system_wall)

    def report(cs):
        for core, action, detail in cs:
            print('%s %s%s' % (core, action, ': ' + detail if detail else ''), flush=True)
    report(host.rescan())
    stop, rescan_now, feed_done = threading.Event(), threading.Event(), threading.Event()
    if threading.current_thread() is threading.main_thread():
        signal.signal(signal.SIGINT, lambda *_: stop.set())
        signal.signal(signal.SIGTERM, lambda *_: stop.set())
        signal.signal(signal.SIGHUP, lambda *_: rescan_now.set())
    osa_data = a.get('osa-data', os.environ.get('OSA_DATA') or (os.environ.get('HOME', '') + '/osa_data'))
    # OOA on a node of its own (OOA_STANDALONE=1 or --standalone): open interest from its own option contract files
    # (automate/ooa_standalone_feeds.py oi, <data>/standalone/all_stocks/...), no OSA bar feed
    standalone = 'standalone' in a or os.environ.get('OOA_STANDALONE') == '1'
    if standalone:
        osa_data = os.path.join(_parent(root), 'standalone')
    activity = ActivityTracker()
    parent = _parent(root)
    rc = RecorderConfig(dir=a.get('db', os.path.join(parent, 'db')), keep_days=max(1, int(a.get('db-keep-days', '90') or 0)),
                        min_free_gb=max(0.0, float(a.get('db-min-free-gb', '50') or 0)))
    recorder = QuoteRecorder(rc) if not replay and rc.dir != 'off' else None
    recorder_note = ''
    shared_dir = a.get('shared-feed', os.path.join(parent, 'feed', 'options'))
    if shared_dir == 'off':
        shared_dir = ''
    request_ttl = max(1, int(a.get('request-ttl-min', '45') or 0))
    next_oi = [time.monotonic()]

    def load_oi(u):
        next_oi[0] = time.monotonic() + 30 * 60
        if live is None:
            return
        oi = {}
        n = load_osa_chain_open_interest(osa_data, u, oi)
        live.set_open_interest(oi)
        print('%s%d of %d underlyings, %d contracts' % ('open interest from its own option contract files: ' if standalone else
                                                          'open interest from OSA chains: ', n, len(u), len(oi)), flush=True)

    if replay:
        def feeder():
            r = first
            while r is not None and not stop.is_set():
                last_ts[0] = r.ts
                host.feed(r)
                if pace_ms:
                    time.sleep(pace_ms / 1000.0)
                r = src.next()
            feed_done.set()
    else:
        ac.underlyings, requested = polled_names(host, shared_dir, request_ttl)
        ac.osa_bars_dir = a.get('osa-bars', osa_data + '/market/feed')
        if ac.osa_bars_dir == 'off' or standalone:
            ac.osa_bars_dir = ''
        ac.shared_dir = shared_dir
        ac.request_poll_seconds = max(1, int(a.get('request-poll-seconds', '240') or 0))
        ac.request_strike_pct = max(0.0, float(a.get('request-strike-pct', '0') or 0))
        live = AlpacaLiveSource(ac, http_get or https_get(10), system_wall)
        live.set_requested(requested)
        load_oi(ac.underlyings)
        live.start()

        def feeder():
            while True:
                r = live.next()
                if r is None:
                    break
                if shared_dir:
                    activity.observe(r)
                if recorder is not None:
                    recorder.observe(r)
                host.feed(r)
            feed_done.set()
    ft = threading.Thread(target=feeder, daemon=True)
    ft.start()
    print('cores host on %s (pid %d): rescans every %ds, SIGHUP rescans now, SIGINT / SIGTERM stops' % (root, os.getpid(), rescan_sec),
          flush=True)
    end = time.monotonic() + (minutes * 60 if minutes > 0 else 1e12)
    next_scan = time.monotonic() + rescan_sec
    # Live: a snapshot of every core's books every --snapshot-sec (default 300, the website's publish interval; 0 off),
    # so the site's account, positions and equity follow the day; a core busy in a model run is written when it ends
    snapshot_sec = max(0, int(a.get('snapshot-sec', '300') or 0))
    next_snapshot = time.monotonic() + snapshot_sec
    snapshots_due = 0
    osa_watch_last = [[]]   # the names last written to OSA's extra_symbols.txt
    while not stop.is_set() and not feed_done.is_set() and time.monotonic() < end:
        time.sleep(0.1)
        if live is not None and snapshot_sec > 0 and time.monotonic() >= next_snapshot:
            next_snapshot = time.monotonic() + snapshot_sec
            snapshots_due = host.snapshot_all()
        elif snapshots_due:
            snapshots_due = host.snapshot_due()
        if rescan_now.is_set() or time.monotonic() >= next_scan:
            rescan_now.clear()
            next_scan = time.monotonic() + rescan_sec
            report(host.rescan())
            if live is not None and shared_dir:
                activity.write(shared_dir, system_wall())
            if live is not None:
                live.set_keep_strikes(host.held_strikes())   # open legs keep their quotes outside the strike window
            if recorder is not None:
                recorder.flush(system_wall(), host.held_contracts())
                if recorder.last_note != recorder_note:
                    recorder_note = recorder.last_note
                    if recorder_note:
                        print('quote recorder: ' + recorder_note, flush=True)
            if live is not None:
                own = host.underlyings()   # OSA's feed follows the cores' names (12/06/2026)
                if own != osa_watch_last[0]:
                    if publish_osa_watch(own):
                        print('OSA watch list: ' + njson.dump(own), flush=True)
                    osa_watch_last[0] = own
                u, requested = polled_names(host, shared_dir, request_ttl)
                live.set_requested(requested)
                if u != live.underlyings() or time.monotonic() >= next_oi[0]:
                    if u != live.underlyings():
                        live.set_underlyings(u)
                        print('polling ' + (njson.dump(u) if u else 'nothing'), flush=True)
                    load_oi(u)
    stop.set()
    if live is not None:
        live.stop()
    ft.join()
    host.stop_all()
    host.write_status('stopped')
    if live is not None:
        print('polls %d, poll errors %d, underlying prices from OSA\'s feed %d, calls: stock %d, option pages %d, requested names '
              'skipped (slow cycle) %d' % (live.polls, live.errors, live.prices_from_osa, live.stock_calls, live.option_calls,
                                           live.skipped_requested))
    if recorder is not None:
        print('quote recorder: %d rows in %s' % (recorder.rows_written, rc.dir))
    sys.stdout.write(format_scoreboard(scoreboard(root)))
    lock.close()
    return 0


def main(argv):
    a, pos = parse_args(argv)
    sub = pos[0] if pos else 'list'
    root = cores_root(a)
    name = pos[1] if len(pos) > 1 else ''
    if sub in ('list', 'status'):
        h = live_host(root)
        run = {njson.value(c, 'name', '') for c in h['cores']} if h is not None and isinstance(h.get('cores'), list) else set()
        cs = list_cores(root)
        print('%-22s %-10s %-8s %-8s %-12s %-24s %s' % ('core', 'role', 'enabled', 'running', 'backend', 'model', 'underlyings'))
        for c in cs:
            mc = c.cfg.model
            print('%-22s %-10s %-8s %-8s %-12s %-24s %s%s' % (c.name, c.role, 'removing' if c.removed else 'yes' if c.enabled else 'no',
                                                             'yes' if c.name in run else 'no', mc.backend, mc.model or mc.style,
                                                             ','.join(c.cfg.underlyings), '  ERROR: ' + c.error if c.error else ''))
        if not cs:
            print('(no cores in %s: ooa cores add NAME --preset P)' % root)
        print('host: ' + ('running, pid %d' % njson.value(h, 'pid', 0) if h is not None else 'not running'))
        return 0
    if sub == 'presets':
        for p in preset_names(presets_file(a)):
            print(p)
        return 0
    if sub == 'show':
        c, err = read_core(root, name)
        if c is None:
            return fail(err)
        sys.stdout.write('# %s/core.json (%s)\n%s' % (c.folder, c.role, c.manifest_text))
        return 0
    if sub == 'add':
        if 'file' in a:
            m = njson.parse(njson.read_text(a['file'])) if os.path.isfile(a['file']) else njson.DISCARDED
            if not isinstance(m, dict):
                return fail(a['file'] + ': not a JSON object')
            if 'traders' in m:
                return fail(a['file'] + ': one trader entry, not a traders file (use --preset)')
        else:
            m, err = load_preset(presets_file(a), a.get('preset', name))
            if m is None:
                return fail(err + ' (ooa cores presets lists them; or --file core.json)')
        if 'underlyings' in a:
            m['underlyings'] = _split_list(a['underlyings'])
        if 'description' in a:
            m['description'] = a['description']
        if 'cash' in a:
            m['starting_cash'] = a['cash']
        m['enabled'] = 'disabled' not in a
        err = core_add(root, name, m)
        if err:
            return fail(err)
        print('%s: added (%s%s); a running host starts it at its next rescan' % (
            name, 'production' if production_core(root) == name else 'candidate', ', disabled' if 'disabled' in a else ''))
        return 0
    if sub in ('enable', 'disable'):
        err = core_set_enabled(root, name, sub == 'enable')
        if err:
            return fail(err)
        print('%s: %sd; a running host %s it at its next rescan' % (name, sub, 'starts' if sub == 'enable' else 'stops'))
        return 0
    if sub == 'remove':
        err = core_remove(root, name)
        if err:
            return fail(err)
        if live_host(root) is not None:
            print('%s: removed; the running host stops it and moves it to %s/_removed at its next rescan' % (name, root))
            return 0
        to, err = core_move_removed(root, name)
        if not to:
            return fail(err)
        print('%s: removed (moved to %s)' % (name, to))
        return 0
    if sub == 'promote':
        err = core_promote(root, name)
        if err:
            return fail(err)
        print(name + ': production')
        return 0
    if sub == 'scoreboard':
        sys.stdout.write('production: %s\n' % (production_core(root) or 'none') + format_scoreboard(scoreboard(root)))
        return 0
    if sub == 'site':
        out = a.get('out', os.path.join(_parent(root), 'website'))
        opt = {}
        if 'max-trades' in a:
            opt['max_trades'] = max(1, int(a['max-trades'] or 0))
        if 'max-runs' in a:
            opt['max_runs'] = max(1, int(a['max-runs'] or 0))
        err = write_site_export(root, out, **opt)
        if err:
            return fail(err)
        print('wrote %s/ooa_site.json (production: %s) and %s/ooa_site_ai.json (AI trader: %s)'
              % (out, production_core(root) or 'none', out, public_ai_core(root) or 'none'))
        return 0
    if sub == 'admin':
        data = a.get('data', _parent(root))
        out = a.get('out', os.path.join(_parent(root), 'website', 'admin'))
        err = write_admin_export(root, data, out)
        if err:
            return fail(err)
        print('wrote %s/ooa_admin.json' % out)
        return 0
    if sub == 'host':
        return cores_host(a, root)
    return fail('cores list|show|presets|add|enable|disable|remove|promote|scoreboard|site|admin|host [--root DIR]')


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
