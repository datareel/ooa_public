# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The website export of the production core and the private admin export (port of cpp/src/agents/site_export):

    ooa_site.json    the host state, the production core (what it trades, its limits, its scoreboard), the account
                     at its last snapshot, equity by day, fills and lifecycle events (newest first), the latest model
                     runs, and "validation": every closed round trip and the AI cost by day
    ooa_admin.json   every core with its settings, policy, playbook, lessons, outcomes, score, runs log and
                     decisions; the host and process manager status and log tails (never public)

Only the production core is public; no local paths, keys, model identifiers or prompts are written to the site.
"""
import os
import re
import time
from collections import deque

from . import njson
from .cores import list_cores, production_core, read_core
from .scoreboard import score_trader

K_SCHEMA = 1


def _dollars(p):
    return float(p) / 10000


def _read_json(p):
    if not os.path.isfile(p):
        return None
    return njson.parse(njson.read_text(p))


def utc_now():
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())


def pick(src, keys):
    out = {}
    if not isinstance(src, dict):
        return out
    for k in keys:
        v = src.get(k)
        if k in src and (njson.is_num(v) or isinstance(v, (str, bool))):
            out[k] = v
    return out


def _public_decision(j, reasons):
    """The method and, for an AI core, the reason; never the context file."""
    if not isinstance(j, dict) or not isinstance(j.get('decision'), dict):
        return None
    d = pick(j['decision'], ('run', 'method', 'reason', 'spot', 'read_tag', 'call_put_ratio', 'near_tag'))
    if not reasons:
        d.pop('reason', None)
    return d or None


# No AI model or vendor is ever named on the public site (owner 12/08/2026): at most one AI trader is published, as
# "AI Trader", and every string of the export is scrubbed of model and vendor names (an AI's own plan text may name
# itself). The core's real name stays in the private admin export.
PUBLIC_AI_NAME = 'AI Trader'
PUBLIC_AI_DESCRIPTION = 'Fully AI options trader: no fixed rules, it writes its own plan and risk policy, one goal: make money'
_VENDOR = re.compile(r'(claude[-_ ]?code[-_ ]?ai|gemini[-_ ]?ai[-_ ]?trader|claude[-_ ]?code|claude[-_ ]?options|claude|anthropic|'
                     r'gemini|google ai|openai|chat ?gpt|gpt-?[0-9][a-z0-9.\-]*|sonnet|opus|haiku|fable|llama|mistral|grok|deepseek)'
                     r'([-_ .]?[0-9][a-z0-9.\-]*)?', re.I)


# A rules core is published under its code name (core.json "public_name"), never its
# core name, style or owner (owner 12/08/2026: the owner's name and contact stay private in core.json "owner", so a
# contributor's core can run and publish under a code name). Without a code name it shows as "Rules Trader".
# Its rules are private too (12/24/2026): the export holds this general description, never core.json's own texts, and
# none of the reasons of its trades and runs, which spell the rules out.
PUBLIC_RULES_NAME = 'Rules Trader'
PUBLIC_RULES_DESCRIPTION = 'Fixed rules options trader: no AI, the same rules every run'
_GENERIC = {'rules', 'core', 'trader', 'options', 'option', 'ai', 'the', 'and', 'code', 'stub', 'directional', 'premium',
            'bot', 'test'}


def replace_terms(s, terms, with_):
    for t in terms:
        if len(t) < 3:
            continue
        s = re.sub(re.escape(t), lambda _m: with_, s, flags=re.I)
    return s


def replace_terms_json(j, terms, with_):
    if isinstance(j, str):
        return replace_terms(j, terms, with_)
    if isinstance(j, list):
        return [replace_terms_json(v, terms, with_) for v in j]
    if isinstance(j, dict):
        return {k: replace_terms_json(v, terms, with_) for k, v in j.items()}
    return j


def private_terms(info, manifest, public_name):
    """The private words of a core: its name and the name's parts, its model style, every string of core.json
    "owner" and each word of them (longest first)."""
    raw = [info.name, info.cfg.model.style]
    st = [manifest.get('owner')] if isinstance(manifest, dict) and 'owner' in manifest else []
    while st:
        v = st.pop()
        if isinstance(v, str):
            raw.append(v)
        elif isinstance(v, list):
            st.extend(v)
        elif isinstance(v, dict):
            st.extend(v[k] for k in sorted(v))
    lp = public_name.lower()
    terms = []
    for r in raw:
        if not r:
            continue
        terms.append(r)
        for w in re.findall(r'[A-Za-z0-9]+', r):
            if len(w) >= 3 and w.lower() not in _GENERIC and w.lower() not in lp:
                terms.append(w)
    terms = [t for t in terms if t.lower() != lp]
    terms.sort(key=len, reverse=True)
    return terms


def is_rules_backend(backend):
    return backend in ('stub', 'rules')


def scrub_text(s):
    return _VENDOR.sub('AI', s)


def scrub_json(j):
    """Every string (values and keys) of a JSON value, scrubbed of model and vendor names."""
    if isinstance(j, str):
        return scrub_text(j)
    if isinstance(j, list):
        return [scrub_json(v) for v in j]
    if isinstance(j, dict):
        return {scrub_text(k): scrub_json(v) for k, v in j.items()}
    return j


def _leg_row(l):
    return pick(l, ('symbol', 'intent', 'qty', 'price', 'fee', 'bid', 'ask', 'position'))


def _num(j, k):
    v = j.get(k)
    return float(v) if njson.is_num(v) else 0.0


def _items(v):
    if isinstance(v, list):
        return v
    if isinstance(v, dict):
        return [v[k] for k in sorted(v)]
    return [] if v is None else [v]


def round_trips(journal, reasons=True):
    """(closed round trips oldest first, open count): each entry with what closed it, net P&L after fees, why.
    reasons False (a rules core): no entry reason, and "plan exit" without the plan's own words."""
    trips, holder, order = {}, {}, []

    def leg_syms(j):
        if isinstance(j.get('legs'), list):
            return [njson.value(l, 'symbol', '') for l in j['legs']]
        return [njson.value(j, 'symbol', '')]

    def finish(t, when, why):
        if not reasons and why.startswith('plan exit'):
            why = 'plan exit'
        if 'closed_reasons' in t['row']:
            if t['row']['closed_reasons'][-1] != why:
                t['row']['closed_reasons'].append(why)
        else:
            t['row']['closed_reasons'] = [why]
        t['row']['closed'] = when
        if not t['legs'] and not t['closed']:
            t['closed'] = True
    for line in njson.lines(journal):
        j = njson.parse(line)
        if not isinstance(j, dict):
            continue
        ev = njson.value(j, 'event', '')
        if ev == 'fill':
            d = j['decision'] if isinstance(j.get('decision'), dict) else {}
            id = str(njson.value(j, 'order_id', 0))
            if 'entry_order' in d:   # an exit
                eid = d['entry_order'] if isinstance(d['entry_order'], str) else njson.dump(d['entry_order'])
                t = trips.get(eid)
                if t is None:
                    continue
                t['realized'] += _num(j, 'realized')
                t['fees'] += _num(j, 'fee')
                for sy in leg_syms(j):
                    t['legs'].discard(sy)
                finish(t, njson.value(j, 'time', ''), njson.value(d, 'exit', 'exit'))
            else:
                in_ = njson.value(j, 'intent', '')
                if in_ in ('BTC', 'STC'):   # a closing fill with no entry named: credit the holder of its contract
                    sy = njson.value(j, 'symbol', '')
                    h = holder.get(sy)
                    if h is None or h not in trips:
                        continue
                    t = trips[h]
                    t['realized'] += _num(j, 'realized')
                    t['fees'] += _num(j, 'fee')
                    t['legs'].discard(sy)
                    finish(t, njson.value(j, 'time', ''), 'manual close')
                    continue
                syms = leg_syms(j)
                und = syms[0] if syms else ''
                k = 0
                while k < len(und) and (('A' <= und[k] <= 'Z') or ('a' <= und[k] <= 'z') or und[k] == '.'):
                    k += 1
                row = {'entry_order': njson.value(j, 'order_id', 0), 'opened': njson.value(j, 'time', ''), 'underlying': und[:k],
                       'method': njson.value(d, 'method', ''), 'qty': njson.value(j, 'qty', 0), 'legs': len(syms)}
                if 'net' in j:
                    row['entry_net'] = j['net']
                elif 'price' in j:
                    row['entry_net'] = (-1 if in_ == 'STO' else 1) * _num(j, 'price')
                if reasons and 'reason' in d:
                    row['reason'] = d['reason']
                t = {'row': row, 'legs': set(), 'realized': 0.0, 'fees': _num(j, 'fee'), 'closed': False}
                for sy in syms:
                    t['legs'].add(sy)
                    holder[sy] = id
                trips[id] = t
                order.append(id)
        elif ev in ('exercise', 'assignment', 'early_assignment', 'cash_settlement', 'expired_worthless'):
            sy = njson.value(j, 'symbol', '')
            h = holder.get(sy)
            if h is None or h not in trips:
                continue
            t = trips[h]
            t['realized'] += _num(j, 'realized')
            t['legs'].discard(sy)
            finish(t, njson.value(j, 'time', ''), ev)
    out, n_open = [], 0
    for id in order:
        t = trips[id]
        if not t['closed']:
            n_open += 1
            continue
        r = dict(t['row'])
        r['realized'] = njson.c_round(t['realized'] * 100) / 100
        r['fees'] = njson.c_round(t['fees'] * 100) / 100
        r['net'] = njson.c_round((t['realized'] - t['fees']) * 100) / 100
        r['result'] = 'win' if r['net'] > 0 else 'loss' if r['net'] < 0 else 'flat'
        out.append(r)
    return out, n_open


def public_ai_core(root):
    """The one AI core published beside the production core (owner 12/08/2026): a non-production AI core with
    core.json "public_ai": true (the first by name). "" when the production core is itself an AI core."""
    prod = production_core(root)
    cores = list_cores(root)
    if any(c.name == prod and not is_rules_backend(c.cfg.model.backend) for c in cores):
        return ''
    for c in cores:
        if c.name == prod or c.removed or is_rules_backend(c.cfg.model.backend):
            continue
        m = njson.parse(c.manifest_text)
        if isinstance(m, dict) and m.get('public_ai') is True:
            return c.name
    return ''


def site_export(root, max_trades=500, max_runs=40, max_days=400, max_round_trips=2000):
    return _export_core(root, production_core(root), 'production', max_trades, max_runs, max_days, max_round_trips)


def site_export_ai(root, max_trades=500, max_runs=40, max_days=400, max_round_trips=2000):
    """The one public AI trader in the same shape (its core under "production", "core_role": "ai")."""
    return _export_core(root, public_ai_core(root), 'ai', max_trades, max_runs, max_days, max_round_trips)


def _export_core(root, prod, role, max_trades, max_runs, max_days, max_round_trips):
    out = {'schema': K_SCHEMA, 'generated_utc': utc_now(), 'generated_epoch': int(time.time()), 'mode': 'virtual', 'production': None}
    host = _read_json(os.path.join(root, 'host.json'))
    h = pick(host, ('state', 'time')) if isinstance(host, dict) else {}
    out['core_role'] = role
    production = production_core(root)
    out['candidate_cores'] = sum(1 for c in list_cores(root) if c.name != production and not c.removed)
    prod_running = bool(prod) and isinstance(host, dict) and isinstance(host.get('cores'), list) and \
        any(isinstance(c, dict) and c.get('name') == prod for c in host['cores'])
    if not prod:
        if isinstance(host, dict):
            h['running'] = []
        out['host'] = h
        return out
    info, err = read_core(root, prod)
    if info is None:
        out['error'] = 'the production core cannot be read'
        return out
    manifest = njson.parse(info.manifest_text)
    ai = not is_rules_backend(info.cfg.model.backend)
    mf = manifest if isinstance(manifest, dict) else {}
    code_name = scrub_text(mf['public_name']) if isinstance(mf.get('public_name'), str) else ''
    # the code name (core.json "public_name") when set, for the AI trader too (owner 12/08/2026: "mako")
    public_name = code_name or (PUBLIC_AI_NAME if ai else PUBLIC_RULES_NAME)
    hide = private_terms(info, manifest, public_name)
    if isinstance(host, dict):
        h['running'] = [public_name] if prod_running else []
    out['host'] = h
    out['public_names'] = 1     # the site's guard: this export already holds only public names
    core = {'name': public_name,
            'description': PUBLIC_AI_DESCRIPTION if ai else PUBLIC_RULES_DESCRIPTION,
            'enabled': info.enabled, 'model_kind': 'ai' if ai else 'rules'}
    core['underlyings'] = list(info.cfg.underlyings)
    core['windows'] = manifest['windows'] if isinstance(manifest, dict) and 'windows' in manifest else []
    core['every_min'] = info.cfg.every_min
    core['account_type'] = info.cfg.account_type
    core['starting_cash'] = _dollars(info.cfg.starting_cash)
    lim_keys = ('max_contracts_per_order', 'max_open_contracts', 'max_daily_loss', 'max_margin_pct', 'min_open_interest', 'min_volume')
    core['limits'] = pick(manifest['limits'], lim_keys + ('allow_naked_shorts',)) \
        if isinstance(manifest, dict) and isinstance(manifest.get('limits'), dict) else {}
    core['ai_policy'] = info.cfg.ai_policy
    if info.cfg.ai_policy:
        pol = _read_json(os.path.join(info.folder, 'policy.json'))
        if isinstance(pol, dict) and isinstance(pol.get('limits'), dict):
            core['limits'] = pick(pol['limits'], lim_keys)
            if 'time' in pol:
                core['policy_time'] = pol['time']
    core['running'] = prod_running
    s, _ = score_trader(info.folder)
    if s is not None:
        core['status'] = s.status
        core['score'] = {'starting_cash': _dollars(s.starting_cash), 'equity': _dollars(s.equity), 'pnl': _dollars(s.pnl),
                         'realized': _dollars(s.realized), 'unrealized': _dollars(s.unrealized), 'fees': _dollars(s.fees),
                         'entries': s.entries, 'closes': s.closes, 'wins': s.wins, 'losses': s.losses, 'win_rate': s.win_rate,
                         'max_drawdown': _dollars(s.max_drawdown), 'fill_cost': _dollars(s.spread_cost + s.fees), 'ai_cost': s.ai_cost,
                         'net_after_ai': s.net_after_ai, 'runs': s.runs, 'refused': s.refused}
    else:
        core['status'] = 'no trades yet'
    account, tq, dq, started = None, deque(), deque(), ''
    for line in njson.lines(os.path.join(info.folder, 'journal.jsonl')):
        j = njson.parse(line)
        if not isinstance(j, dict):
            continue
        ev = njson.value(j, 'event', '')
        if ev == 'start':
            if not started:
                started = njson.value(j, 'time', '')
        elif ev == 'fill':
            t = pick(j, ('time', 'order_id', 'symbol', 'intent', 'qty', 'price', 'net', 'fee', 'realized', 'bid', 'ask', 'position'))
            t['event'] = 'fill'
            if isinstance(j.get('legs'), list):
                t['legs'] = [_leg_row(l) for l in j['legs']]
            d = _public_decision(j, ai)
            if d is not None:
                t['decision'] = d
            tq.append(t)
        elif ev in ('exercise', 'assignment', 'early_assignment', 'cash_settlement', 'expired_worthless'):
            t = pick(j, ('time', 'symbol', 'qty', 'strike', 'settlement_price', 'intrinsic', 'realized'))
            t['event'] = ev
            tq.append(t)
        elif ev in ('end_of_day', 'snapshot'):
            account = pick(j, ('time', 'account', 'cash', 'buying_power', 'market_value', 'equity', 'realized', 'unrealized',
                               'fees', 'initial_requirement', 'maintenance_requirement', 'margin_call'))
            account['event'] = ev
            account['positions'] = [pick(p, ('instrument', 'qty', 'multiplier', 'basis', 'mark', 'mark_source', 'market_value',
                                             'unrealized')) for p in j['positions']] if isinstance(j.get('positions'), list) else []
            if ev == 'end_of_day':
                d = pick(j, ('time', 'cash', 'equity', 'realized', 'unrealized', 'fees', 'margin_call'))
                d['date'] = njson.cut(njson.value(j, 'time', ''), 10)
                dq.append(d)
        else:
            continue
        while len(tq) > max_trades:
            tq.popleft()
        while len(dq) > max_days:
            dq.popleft()
    core['started'] = started
    out['account'] = account if account is not None else {}
    out['days'] = list(dq)
    out['trades'] = list(reversed(tq))
    rq = deque()
    for line in njson.lines(os.path.join(info.folder, 'decisions.jsonl')):
        j = njson.parse(line)
        if not isinstance(j, dict) or 'run' not in j:
            continue
        r = pick(j, ('run', 'time', 'ok', 'plan_reason', 'cost_usd'))
        if not ai:
            r.pop('plan_reason', None)
        placed = refused = 0
        for e in j['entries'] if isinstance(j.get('entries'), list) else []:
            if njson.value(e, 'status', '') == 'refused':
                refused += 1
            else:
                placed += 1
        r['entries'], r['refused'] = placed, refused
        rq.append(r)
        while len(rq) > max_runs:
            rq.popleft()
    out['runs'] = list(reversed(rq))
    trips, open_trips = round_trips(os.path.join(info.folder, 'journal.jsonl'), ai)
    if len(trips) > max_round_trips:
        trips = trips[len(trips) - max_round_trips:]
    cost_by_day = {}
    for line in njson.lines(os.path.join(info.folder, 'costs.jsonl')):
        j = njson.parse(line)
        if not isinstance(j, dict):
            continue
        day = njson.cut(njson.value(j, 'time', ''), 10)
        if not day:
            continue
        cost_by_day[day] = njson.c_round((njson.value(cost_by_day, day, 0.0) + njson.value(j, 'cost_usd', 0.0)) * 10000) / 10000
    out['validation'] = {'round_trips': trips, 'open_trades': open_trips, 'ai_cost_by_day': cost_by_day}
    out['production'] = core
    return scrub_json(replace_terms_json(out, hide, public_name))


def _write(out_dir, name, obj):
    try:
        os.makedirs(out_dir, exist_ok=True)
    except OSError as e:
        return 'cannot create %s: %s' % (out_dir, e.strerror)
    tmp = os.path.join(out_dir, '.%s.%d.tmp' % (name, os.getpid()))
    try:
        with open(tmp, 'w') as f:
            f.write(njson.dump(obj, 1) + '\n')
    except OSError:
        return 'cannot write ' + tmp
    try:
        os.replace(tmp, os.path.join(out_dir, name))
    except OSError:
        try:
            os.remove(tmp)
        except OSError:
            pass
        return 'cannot rename to ' + os.path.join(out_dir, name)
    return ''


def write_site_export(root, out_dir, **opt):
    """ooa_site.json (the production core) and ooa_site_ai.json (the one public AI trader, "production" null if none)."""
    r = _write(out_dir, 'ooa_site.json', site_export(root, **opt))
    if r:
        return r
    return _write(out_dir, 'ooa_site_ai.json', site_export_ai(root, **opt))


def _slurp_text(p, mx=1 << 20):
    if not os.path.isfile(p):
        return ''
    with open(p, 'rb') as f:
        b = f.read()
    if len(b) > mx:
        b = b[len(b) - mx:]
    return b.decode('utf-8', 'ignore')


def tail_lines(p, n):
    s = _slurp_text(p, 256 * 1024)
    lines = s.split('\n')
    if lines and lines[-1] == '':
        lines.pop()
    return lines[-n:] if len(lines) > n else lines


def tail_jsonl(p, n):
    out = []
    for l in tail_lines(p, n):
        j = njson.parse(l)
        if isinstance(j, dict):
            j.pop('context_file', None)
            out.append(j)
    return out


def admin_export(root, data_dir):
    out = {'schema': 1, 'generated_utc': utc_now(), 'generated_epoch': int(time.time()), 'production': production_core(root)}
    host = _read_json(os.path.join(root, 'host.json'))
    out['host'] = host if isinstance(host, dict) else {}
    running = {njson.value(c, 'name', '') for c in _items(host.get('cores'))} if isinstance(host, dict) and 'cores' in host else set()
    out['cores'] = []
    for c in list_cores(root):
        m = njson.parse(c.manifest_text)
        mc = c.cfg.model
        k = {'name': c.name, 'role': c.role, 'enabled': c.enabled, 'removed': c.removed, 'running': c.name in running,
             'description': c.description, 'backend': mc.backend, 'model': mc.model or mc.style, 'underlyings': list(c.cfg.underlyings),
             'every_min': c.cfg.every_min, 'max_cost_usd_per_day': c.cfg.max_cost_usd_per_day, 'ai_policy': c.cfg.ai_policy,
             'account_type': c.cfg.account_type, 'starting_cash': _dollars(c.cfg.starting_cash)}
        if c.error:
            k['error'] = c.error
        if isinstance(m, dict):
            if 'windows' in m:
                k['windows'] = m['windows']
            if 'limits' in m:
                k['manifest_limits'] = m['limits']
        f = c.folder
        pol = _read_json(os.path.join(f, 'policy.json'))
        if isinstance(pol, dict):
            k['policy'] = pol
        k['policy_history'] = tail_jsonl(os.path.join(f, 'policy.jsonl'), 20)
        k['playbook'] = _slurp_text(os.path.join(f, 'playbook.md'), 8000)
        k['lessons'] = tail_jsonl(os.path.join(f, 'lessons.jsonl'), 30)
        k['outcomes'] = tail_jsonl(os.path.join(f, 'outcomes.jsonl'), 30)
        if os.path.isfile(os.path.join(f, 'KILL')):
            why = njson.read_text(os.path.join(f, 'KILL')).split('\n')[0]
            k['kill'] = why or 'KILL file'
        s, _ = score_trader(f)
        if s is not None:
            k['score'] = {'equity': _dollars(s.equity), 'pnl': _dollars(s.pnl), 'win_rate': s.win_rate, 'wins': s.wins, 'losses': s.losses,
                          'entries': s.entries, 'closes': s.closes, 'max_drawdown': _dollars(s.max_drawdown),
                          'fill_cost': _dollars(s.spread_cost + s.fees), 'ai_cost': s.ai_cost, 'net_after_ai': s.net_after_ai,
                          'runs': s.runs, 'refused': s.refused, 'status': s.status}
        k['runs_log'] = tail_lines(os.path.join(f, 'runs.log'), 40)
        k['decisions'] = tail_jsonl(os.path.join(f, 'decisions.jsonl'), 15)
        out['cores'].append(k)
    out['host_log'] = tail_lines(os.path.join(root, 'host.log'), 40)
    mgr = os.path.join(data_dir, 'var', 'ooa_manager')
    ms = _read_json(os.path.join(mgr, 'status.json'))
    out['manager'] = ms if isinstance(ms, dict) else {}
    out['manager']['paused'] = os.path.exists(os.path.join(mgr, 'PAUSE'))
    out['manager_log'] = tail_lines(os.path.join(data_dir, 'logs', 'ooa_manager.log'), 40)
    cfg = _read_json(os.path.join(data_dir, 'etc', 'ooa_manager.json'))
    if isinstance(cfg, dict):
        cfg.pop('holidays', None)
        out['manager_config'] = cfg
    newest = ''
    try:
        for n in os.listdir(os.path.join(data_dir, 'logs')):
            if n.startswith('ooa_cores_host_') and n.encode() > newest.encode():
                newest = n
    except OSError:
        pass
    if newest:
        out['host_run_log_name'] = newest
        out['host_run_log'] = tail_lines(os.path.join(data_dir, 'logs', newest), 60)
    out['website_log'] = tail_lines(os.path.join(data_dir, 'website', 'updates.log'), 20)
    return out


def write_admin_export(root, data_dir, out_dir):
    return _write(out_dir, 'ooa_admin.json', admin_export(root, data_dir))
