# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""A core's core.json, checked before it is used (port of cpp/src/agents/core_manifest, 12/23/2026). A running host
applies an edit only when the whole file is right.

    check_core_manifest(j)         '' when the manifest can be used, else what is wrong with it. Never raises.
    unknown_core_settings(j)       the top level settings nobody reads (a typing mistake?), for a warning
    limit_changes(before, after)   (loosened, silent): each risk limit that gets looser, "name: before -> after"; silent:
                                   those the new manifest does not state (such an edit is refused)
    manifest_diff(before, after)   [{"key": "limits.max_open_contracts", "before": 40, "after": 20}] (None: not there)
    set_setting(j, key, value)     one setting by its dotted name, in place; value: JSON, else a string; "null" deletes
                                   it. '' or why not
"""
import math

from ..core.money import parse_money
from ..core.types import K_PRICE_SCALE
from . import njson
from .ai_trader import parse_hhmm, trader_config_from_json

# Each limit: its range, which way is looser (+1: a higher number or true, -1: a lower number) and its kind
_LIMITS = {
    'max_contracts_per_order': (1, 1000, 1, 'whole'), 'max_open_contracts': (1, 5000, 1, 'whole'),
    'max_daily_loss': (0.01, 1e9, 1, 'money'), 'max_margin_pct': (0.01, 100, 1, 'number'),
    'min_open_interest': (0, 1e9, -1, 'whole'), 'min_volume': (0, 1e9, -1, 'whole'),
    'allow_unknown_liquidity': (0, 1, 1, 'bool'), 'allow_naked_shorts': (0, 1, 1, 'bool'),
    'max_shares_per_order': (0, 1e6, 1, 'whole'), 'max_stock_pct': (0, 100, 1, 'number'),
    'allow_short_stock': (0, 1, 1, 'bool'), 'max_period_premium': (0, 1e9, 1, 'money'),
    'premium_period_months': (1, 12, -1, 'whole'), 'max_open_premium': (0, 1e9, 1, 'money'),
    'long_options_only': (0, 1, -1, 'bool')}
_TOP = {
    'name', 'enabled', 'removed', 'description', 'model', 'underlyings', 'windows', 'every_min', 'max_cost_usd_per_day', 'starting_cash',
    'account_type', 'chain_strikes', 'chain_expiries', 'max_days', 'far_chain', 'ai_policy', 'technicals', 'last_entry', 'flat_by',
    'tp_sl_basis', 'combo_width_cap', 'exit_style', 'exit_walk_steps', 'exit_walk_sec', 'credit_stop_max_ratio', 'prompt_notes', 'limits',
    'broker', 'owner', 'public_name', 'public_ai', 'public_description', 'comment', 'preset'}
_MODEL = {'backend', 'model', 'style', 'params', 'command', 'auth', 'key_env', 'key_file', 'claude', 'timeout_sec', 'max_tokens',
          'price_in', 'price_out', 'comment'}


def text(v):
    return '%.10g' % v


def number_error(v, name, lo, hi, whole):
    """'' or what is wrong with a number setting."""
    if njson.is_num(v) and math.isfinite(v) and lo <= v <= hi and (not whole or v == math.floor(v)):
        return ''
    return '%s must be a %snumber from %s to %s, not %s' % (name, 'whole ' if whole else '', text(lo), text(hi), njson.dump(v))


class _Checker:
    """Keeps the first thing that is wrong."""

    def __init__(self):
        self.bad = ''

    def number(self, j, k, lo, hi, whole, where=''):
        if not self.bad and k in j:
            self.bad = number_error(j[k], where + k, lo, hi, whole)

    def boolean(self, j, k, where=''):
        if not self.bad and k in j and not isinstance(j[k], bool):
            self.bad = where + k + ' must be true or false, not ' + njson.dump(j[k])

    def string(self, j, k, where=''):
        if not self.bad and k in j and not isinstance(j[k], str):
            self.bad = where + k + ' must be text, not ' + njson.dump(j[k])

    def one_of(self, j, k, ok, where=''):
        self.string(j, k, where)
        if not self.bad and k in j and j[k] not in ok:
            self.bad = '%s must be one of %s, not %s' % (where + k, ', '.join(sorted(ok)), njson.dump(j[k]))

    def cash(self, j, k, lo, hi, where=''):
        if self.bad or k not in j:
            return
        v = j[k]
        if isinstance(v, str):
            p = parse_money(v)
            v = None if p is None else p / K_PRICE_SCALE
        if not njson.is_num(v) or not lo <= v <= hi:
            self.bad = '%s must be an amount from %s to %s, not %s' % (where + k, text(lo), text(hi), njson.dump(j[k]))

    def time(self, j, k):
        self.string(j, k)
        if not self.bad and k in j and j[k] and parse_hhmm(j[k]) < 0:
            self.bad = k + ' must be a time HH:MM (or empty), not ' + njson.dump(j[k])


def _ticker(v):
    if not isinstance(v, str) or not v or len(v) > 6 or not 'A' <= v[0] <= 'Z':
        return False
    return all('A' <= c <= 'Z' or '0' <= c <= '9' or c == '.' for c in v)


def _keys(j):
    return sorted(j, key=lambda k: k.encode('utf-8', 'surrogateescape'))


def _check_model(m):
    if not isinstance(m, dict):
        return 'model must be an object'
    for k in _keys(m):
        if k not in _MODEL:
            return 'model.' + k + ' is not a setting'
    c = _Checker()
    c.one_of(m, 'backend', ('stub', 'rules', 'claude_code', 'command', 'api'), 'model.')
    for k in ('model', 'style', 'auth', 'key_env', 'claude'):
        c.string(m, k, 'model.')
    c.number(m, 'timeout_sec', 1, 3600, True, 'model.')
    c.number(m, 'max_tokens', 1, 1e6, True, 'model.')
    c.number(m, 'price_in', 0, 1e4, False, 'model.')
    c.number(m, 'price_out', 0, 1e4, False, 'model.')
    if c.bad:
        return c.bad
    if 'command' in m and not (isinstance(m['command'], list) and all(isinstance(a, str) for a in m['command'])):
        return 'model.command must be a list of texts'
    if 'params' in m and not isinstance(m['params'], dict):
        return 'model.params must be an object'
    return ''   # the fixed rules' own parameters are not checked: the rules are not in the public source


def _check(j):
    if not isinstance(j, dict):
        return 'core.json is not a JSON object'
    c = _Checker()
    for k in ('enabled', 'removed', 'ai_policy', 'technicals', 'combo_width_cap', 'public_ai'):
        c.boolean(j, k)
    for k in ('name', 'description', 'public_name', 'public_description'):
        c.string(j, k)
    c.number(j, 'every_min', 1, 1440, True)
    c.number(j, 'max_cost_usd_per_day', 0, 1e4, False)
    c.number(j, 'chain_strikes', 1, 500, True)
    c.number(j, 'chain_expiries', 1, 100, True)
    c.number(j, 'max_days', 0, 1500, True)
    c.number(j, 'exit_walk_steps', 1, 100, True)
    c.number(j, 'exit_walk_sec', 1, 3600, True)
    c.number(j, 'credit_stop_max_ratio', 0, 1000, False)
    c.cash(j, 'starting_cash', 1, 1e9)
    c.one_of(j, 'account_type', ('cash', 'margin'))
    c.one_of(j, 'tp_sl_basis', ('paid', 'mid'))
    c.one_of(j, 'exit_style', ('market', 'mid_walk'))
    c.time(j, 'last_entry')
    c.time(j, 'flat_by')
    if c.bad:
        return c.bad
    us = j.get('underlyings', [])
    if us == []:
        return 'core.json has no underlyings'
    if not isinstance(us, list):
        return 'underlyings must be a list of tickers'
    if len(us) > 40:
        return 'at most 40 underlyings (what the live quote poller can follow)'
    for u in us:
        if not _ticker(u):
            return 'underlyings: not a ticker: ' + njson.dump(u)
    if 'windows' in j:
        if not isinstance(j['windows'], list):
            return 'windows must be a list of "HH:MM-HH:MM"'
        for w in j['windows']:
            a, dash, b = w.partition('-') if isinstance(w, str) else ('', '', '')
            a, b = (parse_hhmm(a), parse_hhmm(b)) if dash else (-1, -1)
            if a < 0 or b < 0 or a > b:
                return 'windows: not "HH:MM-HH:MM": ' + njson.dump(w)
    if 'prompt_notes' in j:
        n = j['prompt_notes']
        if not (isinstance(n, str) or (isinstance(n, list) and all(isinstance(x, str) for x in n))):
            return 'prompt_notes must be a text or a list of texts'
    if 'far_chain' in j:
        f = j['far_chain']
        if not isinstance(f, dict):
            return 'far_chain must be an object'
        for k in _keys(f):
            if k not in ('right', 'min_days', 'max_days', 'min_otm_pct', 'max_otm_pct', 'comment'):
                return 'far_chain.' + k + ' is not a setting'
        c.one_of(f, 'right', ('put', 'call', 'both'), 'far_chain.')
        c.number(f, 'min_days', 1, 1100, True, 'far_chain.')
        c.number(f, 'max_days', 1, 1100, True, 'far_chain.')
        c.number(f, 'min_otm_pct', 0, 90, False, 'far_chain.')
        c.number(f, 'max_otm_pct', 1, 95, False, 'far_chain.')
        if c.bad:
            return c.bad
        x = trader_config_from_json(j).far
        if x.min_days >= x.max_days or x.min_otm_pct >= x.max_otm_pct:
            return 'far_chain: a minimum is not under its maximum'
        if len(us) > 5:
            return 'far_chain: at most 5 underlyings (each is one more request)'
    if j.get('broker') is not None and not isinstance(j['broker'], dict):
        return 'core.json "broker" must be an object'
    if 'limits' in j:
        l = j['limits']
        if not isinstance(l, dict):
            return 'limits must be an object'
        for k in _keys(l):
            if k not in _LIMITS:
                if k == 'comment':
                    continue
                return 'limits.' + k + ' is not a limit'
            lo, hi, _, kind = _LIMITS[k]
            if kind == 'bool':
                c.boolean(l, k, 'limits.')
            elif kind == 'money':
                c.cash(l, k, lo, hi, 'limits.')
            else:
                c.number(l, k, lo, hi, kind == 'whole', 'limits.')
            if c.bad:
                return c.bad
    if 'model' in j:
        bad = _check_model(j['model'])
        if bad:
            return bad
    trader_config_from_json(j)   # what is left would raise here, not in the running host
    return ''


def check_core_manifest(j):
    try:
        return _check(j)
    except (TypeError, ValueError, KeyError, AttributeError, OverflowError) as e:
        return 'core.json: ' + str(e)


def unknown_core_settings(j):
    if not isinstance(j, dict):
        return []
    out = [k for k in _keys(j) if k not in _TOP and not k.startswith('_')]
    m = j.get('model')
    if isinstance(m, dict) and m.get('backend') == 'rules' and isinstance(m.get('style'), str):
        out.append('model.style ' + m['style'] + ' (this program has no such rules: it trades nothing)')
    return out


def _limit_value(l, k):
    v = getattr(l, k)
    if k in ('max_period_premium', 'max_open_premium') and v <= 0:
        return 1e18   # 0 is no cap: looser than any amount
    return v / K_PRICE_SCALE if _LIMITS[k][3] == 'money' else float(v)


def limit_changes(before, after):
    a, b = trader_config_from_json(before), trader_config_from_json(after)
    stated = after['limits'] if isinstance(after.get('limits'), dict) else {}
    loosened, silent = [], []

    def note(name, x, y, is_stated, boolean):
        def t(v):
            return ('true' if v else 'false') if boolean else text(v)
        s = '%s: %s -> %s' % (name, t(x), t(y))
        loosened.append(s)
        if not is_stated:
            silent.append(s)
    for k in sorted(_LIMITS):
        x, y = _limit_value(a.limits, k), _limit_value(b.limits, k)
        if (y - x) * _LIMITS[k][2] > 0:
            note('limits.' + k, x, y, k in stated, _LIMITS[k][3] == 'bool')
    x, y = a.max_cost_usd_per_day, b.max_cost_usd_per_day   # the AI cost cap: 0 is none
    if x != y and x > 0 and (y == 0 or y > x):
        note('max_cost_usd_per_day', x, y, 'max_cost_usd_per_day' in after, False)
    return loosened, silent


def same_json(a, b):
    """nlohmann's ==: 1 == 1.0, but true is no number."""
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(same_json(a[k], b[k]) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(same_json(x, y) for x, y in zip(a, b))
    return isinstance(a, bool) == isinstance(b, bool) and a == b


def manifest_diff(before, after):
    out = []

    def walk(at, a, b):
        if isinstance(a, dict) and isinstance(b, dict):
            for k in _keys(set(a) | set(b)):
                walk(at + '.' + k if at else k, a.get(k), b.get(k))
        elif not same_json(a, b):
            out.append({'key': at, 'before': a, 'after': b})
    walk('', before, after)
    return out


def set_setting(j, key, value):
    parts, at = key.split('.'), j
    for i, part in enumerate(parts):
        if not part:
            return "bad setting name '" + key + "'"
        if i + 1 == len(parts):
            v = njson.parse(value)
            if njson.is_discarded(v):
                v = value
            if v is None:
                at.pop(part, None)
            else:
                at[part] = v
            return ''
        at = at.setdefault(part, {})
        if not isinstance(at, dict):
            return '.'.join(parts[:i + 1]) + ' holds no settings'
