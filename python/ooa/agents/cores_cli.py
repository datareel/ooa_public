# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""`ooa cores` of the Python development version (ooa_prod cpp/src/api/ooa_cli.cpp cmd_cores):

  python3 -m ooa.agents.cores_cli list|status | presets | show NAME | add NAME [--preset P | --file core.json]
         [--underlyings T1,T2] [--description TEXT] [--cash N] [--disabled] | enable|disable|remove|promote NAME
         | set NAME key=value ... [--allow-looser] | check [NAME] [--file core.json]
         | host-show | host-set key=value ... [--allow-looser] | reload-keys
         | scoreboard | site [--out DIR] [--max-trades N] [--max-runs N] | admin [--out DIR] [--data DIR]
         | host --data csv:FILE|db:DIR|synthetic[:SEED] [--pace-ms N] [--rescan-sec 5] [--minutes M] [--fees FILE]
         [--root DIR] [--presets FILE]

The host replays a stream (--data) or polls Alpaca live (no --data: [--feed opra] [--poll-seconds 15]
[--strike-pct 15] [--polls N] [--osa-data DIR] [--osa-bars DIR|off] [--shared-feed DIR|off] [--db DIR|off]
[--db-keep-days 90] [--db-min-free-gb 50] [--request-poll-seconds 240] [--request-strike-pct 0] [--request-ttl-min 45]
[--snapshot-sec 300] [--max-quote-age-sec 60] [--standalone]),
as ooa_prod's host does. <root>/host_settings.json changes most of these while it runs (host_settings.py, host-set).
--max-quote-age-sec: no fill, take profit or stop on an older option quote (0: off; stock prices get 3 times as long).
"""
import fcntl
import os
import signal
import sys
import threading
import time
from dataclasses import replace

from ..core.clock import system_wall
from ..keys import key_source
from ..store.chain_store import ChainStore
from ..trading.run import make_source
from ..trading.orders import FeeSchedule
from ..trading.session import SessionConfig
from . import njson
from .osa_signals import publish_osa_watch
from .core_manifest import check_core_manifest, manifest_diff, unknown_core_settings
from .cores import (Change, CoreHost, core_add, core_move_removed, core_promote, core_remove, core_set, core_set_enabled, list_cores,
                    load_preset, preset_names, production_core, read_core)
from .host_settings import (HostSettings, host_settings_json, host_settings_path, host_settings_refusal, host_settings_set,
                            looser_quote_age, read_host_settings)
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


def _read(path):
    return njson.read_text(path) if os.path.isfile(path) else ''


def _poll_settings(h, ac):
    """The poller's part of the host's settings."""
    ac.feed, ac.poll_seconds, ac.strike_pct, ac.stale_after_sec = h.feed, h.poll_seconds, h.strike_pct, h.max_quote_age_sec
    ac.request_poll_seconds, ac.request_strike_pct = h.request_poll_seconds, h.request_strike_pct


def _reload_keys(root, host_change, live, ac, get):
    """ooa cores reload-keys: every key the host uses is read again and tested; the one in use stays when the test fails."""
    from ..marketdata.alpaca_live import alpaca_key_error
    if live is not None:
        k, w1 = key_source.read_again(ac.key_env)
        v, w2 = key_source.read_again(ac.secret_env)
        bad = w1 if not k else w2 if not v else alpaca_key_error(k, v, get)
        if bad:
            host_change('refused', 'the new Alpaca key is not used, the old one stays: ' + bad)
        else:
            same = k == key_source.secret(ac.key_env)[0] and v == key_source.secret(ac.secret_env)[0]
            key_source.set_key(ac.key_env, k)
            key_source.set_key(ac.secret_env, v)
            live.set_keys(k, v)
            host_change('keys', 'the Alpaca key was read again: the same one, it works' if same
                        else 'a new Alpaca key works and is used from the next poll')
    names = set()
    for c in list_cores(root):
        if not c.enabled or c.removed or c.error:
            continue
        m = c.cfg.model
        if m.backend == 'api' or (m.backend == 'claude_code' and m.auth == 'api_key'):
            names.add('ANTHROPIC_API_KEY' if not m.key_env or m.backend == 'claude_code' else m.key_env)
        elif m.backend == 'command' and m.key_env:
            names.add(m.key_env)
    for n in sorted(names):
        k, bad = key_source.read_again(n)
        tested = bool(k) and n == 'ANTHROPIC_API_KEY'
        if tested:   # the model list: read only and free
            code, _, _ = get('https://api.anthropic.com/v1/models?limit=1', [('x-api-key', k), ('anthropic-version', '2023-06-01')])
            if code != 200:
                bad = 'the AI service answered HTTP %d' % code if code else 'no answer from the AI service'
        if k and not bad:
            key_source.set_key(n, k)
            host_change('keys', n + ' was read again' + (', works' if tested else ' (it has no test)') + ' and is used from the next run')
        else:
            host_change('refused', 'the new ' + n + ' is not used, the old one stays: ' + bad)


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
    # The settings a person may change while it runs: the command line's, then <root>/host_settings.json over them

    def num(k, dflt, low, kind=int):
        return max(kind(low), kind(a.get(k, dflt) or 0))
    start = HostSettings(
        feed=a.get('feed', 'opra'), poll_seconds=num('poll-seconds', '15', 1), strike_pct=num('strike-pct', '15', 0, float),
        max_quote_age_sec=num('max-quote-age-sec', '60', 0), fees=a.get('fees', ''), prompt=a.get('prompt', ''),
        rescan_sec=num('rescan-sec', '5', 1), snapshot_sec=num('snapshot-sec', '300', 0),
        request_poll_seconds=num('request-poll-seconds', '240', 1), request_strike_pct=num('request-strike-pct', '0', 0, float),
        request_ttl_min=num('request-ttl-min', '45', 1), db_keep_days=num('db-keep-days', '90', 1),
        db_min_free_gb=num('db-min-free-gb', '50', 0, float))
    hs, hs_path, hs_note = start, host_settings_path(root), ''
    hs_text = _read(hs_path)   # the file as read last
    if hs_text:
        got, bad = read_host_settings(njson.parse(hs_text), start)
        if got is None:
            hs_note = 'host_settings.json refused, the start values are used: ' + bad
        else:
            hs = got
    if hs.fees:
        err = base.fees.load(hs.fees)
        if err:
            return fail(err)

    def prompt_of(h):
        return _read(h.prompt) if h.prompt else load_prompt(a)
    prompt = prompt_of(hs)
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
        base.max_quote_age_sec, base.max_stock_age_sec = hs.max_quote_age_sec, 3 * hs.max_quote_age_sec
        _poll_settings(hs, ac)
        ac.max_polls = int(a.get('polls', '0') or 0)
        if http_get is None and not alpaca_keys_present(ac):
            return fail("Alpaca keys are not set (APCA_API_KEY_ID / APCA_API_SECRET_KEY, or the alpaca record of OOA's keys "
                        "database: ooa keys source)")
    last_ts = [first.ts if first is not None else 0]
    host = CoreHost(root, base, prompt, (lambda: last_ts[0] if last_ts[0] else system_wall()) if replay else system_wall)

    def report(cs):
        for c in cs:
            print('%s %s%s' % (c.core, c.action, ': ' + c.detail if c.detail else ''), flush=True)

    def host_change(action, detail, settings=None):   # a change of the host itself, said as a core's is
        c = Change('(host)', action, detail, settings)
        host.log(c)
        report([c])
    if hs_note:
        host_change('refused', hs_note)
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
    rc = RecorderConfig(dir=a.get('db', os.path.join(parent, 'db')), keep_days=hs.db_keep_days, min_free_gb=hs.db_min_free_gb)
    recorder = QuoteRecorder(rc) if not replay and rc.dir != 'off' else None
    recorder_note = ''
    shared_dir = a.get('shared-feed', os.path.join(parent, 'feed', 'options'))
    if shared_dir == 'off':
        shared_dir = ''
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
        ac.underlyings, requested = polled_names(host, shared_dir, hs.request_ttl_min)
        ac.osa_bars_dir = a.get('osa-bars', osa_data + '/market/feed')
        if ac.osa_bars_dir == 'off' or standalone:
            ac.osa_bars_dir = ''
        ac.shared_dir = shared_dir
        live = AlpacaLiveSource(ac, http_get or https_get(10), system_wall)
        live.set_requested(requested)
        load_oi(ac.underlyings)
        live.start()

        def feeder():
            while True:
                r = live.next()
                if r is None:
                    break
                if shared_dir and not r.far:
                    activity.observe(r)
                if recorder is not None:
                    recorder.observe(r)
                host.feed(r)
            feed_done.set()
    ft = threading.Thread(target=feeder, daemon=True)
    ft.start()
    print('cores host on %s (pid %d): rescans every %ds, SIGHUP rescans now, SIGINT / SIGTERM stops' % (root, os.getpid(), hs.rescan_sec),
          flush=True)
    end = time.monotonic() + (minutes * 60 if minutes > 0 else 1e12)
    next_scan = time.monotonic() + hs.rescan_sec
    # Live: a snapshot of every core's books every --snapshot-sec (default 300, the website's publish interval; 0 off),
    # so the site's account, positions and equity follow the day; a core busy in a model run is written when it ends
    next_snapshot = time.monotonic() + hs.snapshot_sec
    snapshots_due = 0
    osa_watch_last = [[]]   # the names last written to OSA's extra_symbols.txt

    def change_settings():
        """host_settings.json when it changed: checked whole, then applied between two polls and between the cores'
        decisions."""
        nonlocal hs, hs_text, base, prompt
        now_text = _read(hs_path)
        if now_text == hs_text:
            now_prompt = prompt_of(hs)   # the instructions' own file may have been edited
            if now_prompt and now_prompt != prompt:
                prompt = now_prompt
                host.set_shared(base, prompt)
                host_change('updated', "the AI instructions file changed: used from each core's next run")
            return
        hs_text = now_text
        j = njson.parse(now_text) if now_text else {}
        nxt, bad = read_host_settings(j, start)
        bad = bad or host_settings_refusal(hs, nxt, j)
        fees, now_prompt = FeeSchedule(), ''
        if not bad:
            if nxt.fees:
                bad = fees.load(nxt.fees)
            now_prompt = prompt_of(nxt)
            if not bad and not now_prompt:
                bad = 'the AI instructions file is empty'
        if bad:
            host_change('refused', 'host_settings.json: ' + bad + '; the host runs on with its settings')
            return
        diff = manifest_diff(host_settings_json(hs), host_settings_json(nxt))
        if not diff:
            return
        looser = looser_quote_age(hs, nxt)
        base = replace(base, fees=fees)
        if live is not None:
            base.max_quote_age_sec, base.max_stock_age_sec = nxt.max_quote_age_sec, 3 * nxt.max_quote_age_sec
            pc = AlpacaConfig()
            _poll_settings(nxt, pc)
            live.set_poll_settings(pc)
        if recorder is not None:
            recorder.set_keep(nxt.db_keep_days, nxt.db_min_free_gb)
        hs, prompt = nxt, now_prompt
        host.set_shared(base, prompt)
        host_change('updated', ('LOOSER quote age limit; ' if looser else '') + '; '.join(
            '%s %s -> %s' % (c['key'], njson.dump(c['before']), njson.dump(c['after'])) for c in diff), diff)

    reload_file = os.path.join(root, 'RELOAD_KEYS')

    def take_reload():
        try:
            os.remove(reload_file)
            return True
        except OSError:
            return False
    take_reload()   # asked of an earlier host: this one just read them
    while not stop.is_set() and not feed_done.is_set() and time.monotonic() < end:
        time.sleep(0.1)
        if live is not None:
            for t in live.take_notices():
                print(t, flush=True)
        if live is not None and hs.snapshot_sec > 0 and time.monotonic() >= next_snapshot:
            next_snapshot = time.monotonic() + hs.snapshot_sec
            snapshots_due = host.snapshot_all()
        elif snapshots_due:
            snapshots_due = host.snapshot_due()
        if rescan_now.is_set() or time.monotonic() >= next_scan:
            rescan_now.clear()
            change_settings()
            if take_reload():
                _reload_keys(root, host_change, live, ac, http_get or https_get(10))
            next_scan = time.monotonic() + hs.rescan_sec
            report(host.rescan())
            if live is not None and shared_dir:
                activity.write(shared_dir, system_wall())
            if live is not None:
                live.set_keep_strikes(host.held_strikes(ac.max_days))   # open legs keep their quotes outside the strike window
            if recorder is not None:
                recorder.flush(system_wall(), host.held_contracts())
                if recorder.last_note != recorder_note:
                    recorder_note = recorder.last_note
                    if recorder_note:
                        print('quote recorder: ' + recorder_note, flush=True)
            if live is not None:
                live.set_far(host.far_ranges(ac.max_days))
                own = host.underlyings()   # OSA's feed follows the cores' names (12/06/2026)
                if own != osa_watch_last[0]:
                    if publish_osa_watch(own):
                        print('OSA watch list: ' + njson.dump(own), flush=True)
                    osa_watch_last[0] = own
                u, requested = polled_names(host, shared_dir, hs.request_ttl_min)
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
        print('polls %d, poll errors %d, underlying prices from OSA\'s feed %d, calls: stock %d, option pages %d%s, requested names '
              'skipped (slow cycle) %d' % (live.polls, live.errors, live.prices_from_osa, live.stock_calls, live.option_calls,
                                           ', far chain pages %d' % live.far_calls if live.far_calls else '', live.skipped_requested))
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
        hcs = h['cores'] if h is not None and isinstance(h.get('cores'), list) else []
        run = {njson.value(c, 'name', '') for c in hcs}
        draining = {njson.value(c, 'name', '') for c in hcs if njson.value(c, 'draining', False)}
        cs = list_cores(root)
        print('%-22s %-10s %-8s %-8s %-12s %-24s %s' % ('core', 'role', 'enabled', 'running', 'backend', 'model', 'underlyings'))
        for c in cs:
            mc = c.cfg.model
            print('%-22s %-10s %-8s %-8s %-12s %-24s %s%s' % (c.name, c.role, 'removing' if c.removed else 'yes' if c.enabled else 'no',
                                                             'draining' if c.name in draining else 'yes' if c.name in run else 'no', mc.backend, mc.model or mc.style,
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
        print('%s: %sd; a running host %s it at its next rescan%s' % (
            name, sub, 'starts' if sub == 'enable' else 'stops',
            ' (one that holds a position first manages it to its exit, with no new entries)' if sub == 'disable' else ''))
        return 0
    if sub in ('set', 'host-set'):   # checked, then written; a running host applies it
        kv, args = [], pos[2:] if sub == 'set' else pos[1:]
        for s in args:
            k, eq, v = s.partition('=')
            if not eq or not k:
                return fail('cores set NAME key=value ... (limits.max_open_contracts=20, flat_by=15:45, underlyings=\'["SPY"]\', key=null deletes)'
                            if sub == 'set' else 'cores host-set key=value ... (ooa cores host-show lists them; key=null takes one out)')
            kv.append((k, v))
        if not kv:
            return fail('cores set NAME key=value ...' if sub == 'set' else 'cores host-set key=value ...')
    if sub == 'set':
        done, err = core_set(root, name, kv, 'allow-looser' in a)
        if done is None:
            return fail(err)
        for c in done:
            print('%s %s: %s -> %s' % (name, c['key'], njson.dump(c['before']), njson.dump(c['after'])))
        print('written; a running host applies it between two decisions (root/changes.jsonl)' if done else 'nothing to change')
        return 0
    if sub in ('host-set', 'host-show'):   # the host's own settings (host_settings.py)
        if sub == 'host-set':
            done, err = host_settings_set(root, kv, 'allow-looser' in a)
            if done is None:
                return fail(err)
            print('written; a running host applies it at its next rescan (host.log, changes.jsonl)')
        t = _read(host_settings_path(root))
        h, bad = read_host_settings(njson.parse(t), HostSettings()) if t else (HostSettings(), '')
        if h is None:
            return fail(host_settings_path(root) + ': ' + bad)
        print(njson.dump(host_settings_json(h), 2))
        if not t:
            print('(no host_settings.json: the defaults)')
        return 0
    if sub == 'reload-keys':
        if live_host(root) is None:
            return fail('no cores host runs on ' + root + ' (it reads its keys when it starts)')
        with open(os.path.join(root, 'RELOAD_KEYS'), 'w') as f:
            f.write('1\n')
        print('asked: the host reads its keys again and tests them at its next rescan; the result is in ' + root + '/host.log')
        return 0
    if sub == 'check':   # read only
        if 'file' in a:
            todo = [(a['file'], _read(a['file']))]
        else:
            todo = [(c.name, c.manifest_text) for c in list_cores(root) if not name or c.name == name]
        bad = 0
        for n, t in todo:
            m = njson.parse(t)
            e = check_core_manifest(m)
            print(n + ': ' + (e or 'ok' + ''.join('; not a setting: ' + u for u in unknown_core_settings(m))))
            bad += bool(e)
        return 1 if bad else 0
    if sub == 'remove':
        err = core_remove(root, name)
        if err:
            return fail(err)
        if live_host(root) is not None:
            print('%s: removed; the running host manages what it still holds to its exit (no new entries), then stops it and moves it to '
                  '%s/_removed' % (name, root))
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
    return fail('cores list|show|presets|add|set|check|enable|disable|remove|promote|host-show|host-set|reload-keys|scoreboard|site|admin|host '
                '[--root DIR]')


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
