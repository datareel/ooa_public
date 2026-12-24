# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The cores host's own settings, changed while it runs (port of cpp/src/agents/host_settings, 12/23/2026):
<root>/host_settings.json is read again at every rescan. The host's command line gives the starting values; a setting in
the file replaces it, a setting taken out goes back to it. The file is checked whole: a wrong one is refused with the
reason and the host runs on as it was.

  {"poll_seconds": 15, "strike_pct": 15, "feed": "opra", "max_quote_age_sec": 60, "fees": "/path/fees.cfg",
   "prompt": "/path/options_plan.md", "rescan_sec": 5, "snapshot_sec": 300, "request_poll_seconds": 240,
   "request_strike_pct": 0, "request_ttl_min": 45, "db_keep_days": 90, "db_min_free_gb": 50}
"""
import os
from dataclasses import dataclass, replace

from ..trading.orders import FeeSchedule
from . import njson
from .core_manifest import manifest_diff, number_error, set_setting


@dataclass
class HostSettings:
    feed: str = 'opra'
    poll_seconds: int = 15
    strike_pct: float = 15.0        # 0: every strike
    max_quote_age_sec: int = 60     # 0: off
    fees: str = ''                  # files ('': the built-in ones)
    prompt: str = ''
    rescan_sec: int = 5
    snapshot_sec: int = 300
    request_poll_seconds: int = 240
    request_strike_pct: float = 0.0
    request_ttl_min: int = 45
    db_keep_days: int = 90
    db_min_free_gb: float = 50.0


# name: lowest, highest (the whole numbers are the dataclass's ints)
_RANGES = {'poll_seconds': (5, 300), 'strike_pct': (0, 100), 'max_quote_age_sec': (0, 900), 'rescan_sec': (1, 300),
           'snapshot_sec': (0, 86400), 'request_poll_seconds': (5, 86400), 'request_strike_pct': (0, 100),
           'request_ttl_min': (1, 1440), 'db_keep_days': (1, 3650), 'db_min_free_gb': (0, 1e6)}


def host_settings_json(s):
    return dict(vars(s))


def _file_error(v, k):
    if not isinstance(v, str):
        return k + ' must be a file, not ' + njson.dump(v)
    if v:
        try:
            open(v).close()
        except OSError:
            return k + ': cannot read ' + v
    return ''


def read_host_settings(j, start):
    """(`start` with the file's settings over it, '') or (None, what is wrong). Unknown names are wrong."""
    if not isinstance(j, dict):
        return None, 'host_settings.json is not a JSON object'
    s = replace(start)
    for k in sorted(j, key=lambda x: x.encode('utf-8', 'surrogateescape')):
        v, bad = j[k], ''
        if k == 'feed':
            if v not in ('opra', 'indicative'):
                bad = 'feed must be opra or indicative, not ' + njson.dump(v)
        elif k in ('fees', 'prompt'):
            bad = _file_error(v, k)
            if not bad and k == 'fees' and v:
                bad = FeeSchedule().load(v)
        elif k in _RANGES:
            kind = type(getattr(s, k))
            bad = number_error(v, k, _RANGES[k][0], _RANGES[k][1], kind is int)
            if not bad:
                v = kind(v)
        elif k == 'comment':
            continue
        else:
            bad = k + ' is not a setting of the host'
        if bad:
            return None, bad
        setattr(s, k, v)
    if 0 < s.strike_pct < 3:
        return None, 'strike_pct must be 0 (every strike) or at least 3'
    # A quote is up to a poll old when the next poll comes: a limit under two polls would call every quote stale
    if 0 < s.max_quote_age_sec < 2 * s.poll_seconds:
        return None, 'max_quote_age_sec %d must be at least 2 polls (poll_seconds %d), or 0 for off' % (s.max_quote_age_sec, s.poll_seconds)
    return s, ''


def looser_quote_age(now, nxt):
    return now.max_quote_age_sec > 0 and (nxt.max_quote_age_sec == 0 or nxt.max_quote_age_sec > now.max_quote_age_sec)


def host_settings_refusal(now, nxt, j):
    """The stale quote guard may be loosened only by writing the value: '' or why the change is refused."""
    if looser_quote_age(now, nxt) and 'max_quote_age_sec' not in j:
        return ('max_quote_age_sec would go from %d to %d (older quotes trade) because the file no longer sets it: write the value'
                % (now.max_quote_age_sec, nxt.max_quote_age_sec))
    return ''


def host_settings_path(root):
    return os.path.join(root, 'host_settings.json')


def host_settings_set(root, settings, allow_looser):
    """Set settings by name ([(name, value)]; "null" takes one out); the whole file is checked first. allow_looser: a
    person said yes to an older quote limit. (what changed, '') or (None, why)."""
    path = host_settings_path(root)
    before = njson.parse(njson.read_text(path)) if os.path.exists(path) else {}
    if not isinstance(before, dict):
        return None, path + ' is not a JSON object'
    j = dict(before)
    for k, v in settings:
        if '.' in k:
            return None, k + ' is not a setting of the host'
        bad = set_setting(j, k, v)
        if bad:
            return None, bad
    b, bad = read_host_settings(j, HostSettings())
    if b is None:
        return None, bad
    a = read_host_settings(before, HostSettings())[0] or HostSettings()
    if looser_quote_age(a, b) and not allow_looser:
        return None, ('this lets older quotes trade: max_quote_age_sec %d -> %d (0: off); add --allow-looser to do it'
                      % (a.max_quote_age_sec, b.max_quote_age_sec))
    tmp = path + '.tmp.%d' % os.getpid()
    try:
        with open(tmp, 'w') as f:
            f.write(njson.dump(j, 2) + '\n')
    except OSError:
        return None, 'cannot write ' + tmp
    try:
        os.replace(tmp, path)
    except OSError as e:
        return None, 'cannot write %s: %s' % (path, e.strerror)
    return manifest_diff(before, j), ''
