# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The AI traders' model backends (port of cpp/src/agents/ai_model).

    stub          rules, no AI (stub_plan): directional (a debit spread on a heavy call / put read), premium (an iron
                  condor on a balanced read), naked (a short put; the risk gate refuses it unless allowed)
    claude_code   the Claude Code CLI, its own login (auth cli) or an API key (auth api_key), reads the context file
                  and writes the decision file; the cost from its JSON output
    command       any program: argv with {prompt_file} {context_file} {decision_file} {folder} {model} {repo}
    api           the Messages API over HTTPS (urllib), the key from ANTHROPIC_API_KEY (or key_env)

Keys come ONLY from the environment or OOA's encrypted key store (load_key, ooa.keys.key_source); no plain
text key file is ever read (a config with "key_file" is refused) and no live trading key is ever accepted
(is_live_key_name). Keys are never logged (redact).
"""
import json
import os
import signal
import subprocess
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from typing import List

from . import njson
from ..keys import key_source


@dataclass
class ModelConfig:
    backend: str = 'stub'          # stub | claude_code | command | api
    model: str = ''                # the model name (config only; never in the code)
    style: str = 'directional'     # stub only
    command: List[str] = field(default_factory=list)
    auth: str = 'cli'              # claude_code: cli | api_key
    key_env: str = ''              # the key's environment variable (the only key source)
    key_file_given: bool = False   # the config named a "key_file": refused (no plain text keys)
    claude: str = 'claude'
    timeout_sec: int = 300
    max_tokens: int = 8000
    price_in: float = 0.0          # api: dollars per million tokens
    price_out: float = 0.0


def model_config_from_json(j):
    c = ModelConfig()
    if not isinstance(j, dict):
        return c
    c.backend = njson.value(j, 'backend', c.backend)
    c.model = njson.value(j, 'model', c.model)
    c.style = njson.value(j, 'style', c.style)
    if isinstance(j.get('command'), list):
        c.command = [a for a in j['command'] if isinstance(a, str)]
    c.auth = njson.value(j, 'auth', c.auth)
    c.key_env = njson.value(j, 'key_env', c.key_env)
    c.key_file_given = 'key_file' in j
    c.claude = njson.value(j, 'claude', c.claude)
    c.timeout_sec = njson.value(j, 'timeout_sec', c.timeout_sec)
    c.max_tokens = njson.value(j, 'max_tokens', c.max_tokens)
    c.price_in = njson.value(j, 'price_in', c.price_in)
    c.price_out = njson.value(j, 'price_out', c.price_out)
    return c


@dataclass
class ModelReply:
    ok: bool = False
    decision: str = ''    # the decision JSON text
    cost_usd: float = 0.0
    why: str = ''         # when not ok
    log: str = ''         # what to keep in runs.log (never a key)


def json_in(text):
    """The first {...} of a reply (a ``` fence or prose around it is dropped)."""
    a, b = text.find('{'), text.rfind('}')
    if a < 0 or b < 0 or b < a:
        return ''
    return text[a:b + 1]


def redact(s, key):
    return s.replace(key, '<redacted>') if key else s


def is_live_key_name(env_name):
    """True when an environment variable name marks a live or trading account's key: OOA never accepts one."""
    return key_source.is_live_key_name(env_name)


def load_key(env_name):
    """(key, why): the environment, else OOA's encrypted key store (ooa.keys); never a plain text file, never a live
    trading key."""
    return key_source.secret(env_name)


def run_child(argv, cwd, env, timeout_sec):
    """(rc, out, err, timed_out): argv (no shell) in cwd, the process group killed at the time limit."""
    full = dict(os.environ)
    full.update(env)
    try:
        p = subprocess.Popen(argv, cwd=cwd or None, env=full, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, start_new_session=True)
    except OSError:
        return 127, '', '', False
    try:
        out, err = p.communicate(timeout=timeout_sec)
        return p.returncode, out.decode('utf-8', 'replace'), err.decode('utf-8', 'replace'), False
    except subprocess.TimeoutExpired:
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except OSError:
            pass
        out, err = p.communicate()
        return p.returncode, out.decode('utf-8', 'replace'), err.decode('utf-8', 'replace'), True


class AiModel:
    def decide(self, prompt, context_file, decision_file, folder):
        raise NotImplementedError


class StubModel(AiModel):
    def __init__(self, style):
        self.style = style

    def decide(self, prompt, context_file, decision_file, folder):
        r = ModelReply()
        ctx = njson.parse(njson.read_text(context_file))
        if njson.is_discarded(ctx):
            r.why = 'stub: the context is not JSON'
            return r
        r.decision = njson.dump(stub_plan(ctx, self.style))
        with open(decision_file, 'w') as f:
            f.write(r.decision)
        r.ok = True
        r.log = 'stub (' + self.style + ')'
        return r


class CliModel(AiModel):
    def __init__(self, cfg):
        self.cfg = cfg

    def decide(self, prompt, context_file, decision_file, folder):
        r, cfg = ModelReply(), self.cfg
        env, key = {}, ''
        if cfg.backend == 'claude_code':
            msg = prompt + '\n\nThe context file is ' + context_file + '. Write your decision as JSON to ' + decision_file + ' and nothing else.'
            argv = [cfg.claude, '-p', msg, '--output-format', 'json', '--strict-mcp-config', '--allowedTools', 'Read(/' + folder + '/**)',
                    'Edit(/' + decision_file + ')', 'Write(/' + decision_file + ')', '--disallowedTools', 'Bash', 'WebFetch', 'WebSearch',
                    'NotebookEdit']
            if cfg.model:
                argv += ['--model', cfg.model]
            if cfg.auth == 'api_key':
                key, why = load_key('ANTHROPIC_API_KEY')
                if not key:
                    r.why = 'claude_code with auth api_key: ' + why
                    return r
                env['ANTHROPIC_API_KEY'] = key
        else:
            prompt_file = folder + '/prompt.md'
            with open(prompt_file, 'w') as f:
                f.write(prompt)
            subs = {'{prompt_file}': prompt_file, '{context_file}': context_file, '{decision_file}': decision_file,
                    '{folder}': folder, '{model}': cfg.model, '{repo}': os.environ.get('OOA_REPO') or '.'}
            argv = []
            for a in cfg.command:
                for k, v in subs.items():
                    a = a.replace(k, v)
                argv.append(a)
            if not argv:
                r.why = "command backend: no command in the trader's model config"
                return r
            if cfg.key_env:
                key, why = load_key(cfg.key_env)
                if not key:
                    r.why = 'command backend: ' + why
                    return r
                env[cfg.key_env] = key
        try:
            os.remove(decision_file)
        except OSError:
            pass
        rc, out, err, timed_out = run_child(argv, folder, env, cfg.timeout_sec)
        r.log = redact('rc %d%s\nstdout: %s\nstderr: %s' % (rc, ' (timed out)' if timed_out else '', out[:4000], err[:2000]), key)
        o = njson.parse(json_in(out))
        if isinstance(o, dict) and njson.is_num(o.get('total_cost_usd')):
            r.cost_usd = float(o['total_cost_usd'])
        if timed_out:
            r.why = 'timed out after %d s' % cfg.timeout_sec
            return r
        text = njson.read_text(decision_file)
        if not text:
            r.why = 'no decision file written (rc %d)' % rc
            return r
        r.decision = json_in(text)
        r.ok = bool(r.decision)
        if not r.ok:
            r.why = 'the decision file holds no JSON object'
        return r


class ApiModel(AiModel):
    def __init__(self, cfg):
        self.cfg = cfg

    def decide(self, prompt, context_file, decision_file, folder):
        r, cfg = ModelReply(), self.cfg
        key, why = load_key(cfg.key_env or 'ANTHROPIC_API_KEY')
        if not key:
            r.why = 'api backend: ' + why
            return r
        if not cfg.model:
            r.why = "api backend: no model in the trader's config"
            return r
        req = {'model': cfg.model, 'max_tokens': cfg.max_tokens, 'system': prompt,
               'messages': [{'role': 'user', 'content': njson.read_text(context_file)}]}
        url = (os.environ.get('ANTHROPIC_BASE_URL') or 'https://api.anthropic.com') + '/v1/messages'
        http = urllib.request.Request(url, data=njson.dump(req).encode(), method='POST',
                                      headers={'content-type': 'application/json', 'x-api-key': key, 'anthropic-version': '2023-06-01'})
        try:
            with urllib.request.urlopen(http, timeout=cfg.timeout_sec) as resp:
                status, body = resp.status, resp.read().decode('utf-8', 'replace')
        except urllib.error.HTTPError as e:
            status, body = e.code, e.read().decode('utf-8', 'replace')
        except (urllib.error.URLError, OSError) as e:
            r.why = redact('api backend: ' + str(e), key)
            return r
        doc = njson.parse(body)
        r.log = 'HTTP %d' % status
        if status != 200 or not isinstance(doc, dict):
            r.why = redact('api backend: HTTP %d %s' % (status, body[:300]), key)
            return r
        text = ''.join(njson.value(c, 'text', '') for c in doc.get('content') or [] if isinstance(c, dict) and c.get('type') == 'text')
        if isinstance(doc.get('usage'), dict):
            u = doc['usage']
            r.cost_usd = (njson.value(u, 'input_tokens', 0.0) * cfg.price_in + njson.value(u, 'output_tokens', 0.0) * cfg.price_out) / 1e6
        r.decision = json_in(text)
        with open(decision_file, 'w') as f:
            f.write(r.decision)
        r.ok = bool(r.decision)
        if not r.ok:
            r.why = 'api backend: the reply holds no JSON object'
        return r


class RefusedModel(AiModel):
    """A config that names a plain text key file or a live trading key: every run is refused."""

    def __init__(self, cfg):
        if cfg.key_file_given:
            self.why = ('refused: "key_file" is not allowed (no plain text keys): give the key in key_env, loaded from '
                        'the encrypted secrets store')
        else:
            self.why = ('refused: key_env ' + cfg.key_env + ' names a live trading key: OOA never accepts one '
                        '(virtual trading only)')

    def decide(self, prompt, context_file, decision_file, folder):
        return ModelReply(why=self.why)


def make_model(cfg):
    if cfg.key_file_given or is_live_key_name(cfg.key_env):
        return RefusedModel(cfg)
    if cfg.backend in ('claude_code', 'command'):
        return CliModel(cfg)
    if cfg.backend == 'api':
        return ApiModel(cfg)
    return StubModel(cfg.style)


def stub_plan(ctx, style):
    plan = {'schema': 'options_plan/1', 'entries': [], 'exits': [], 'lessons': []}
    held = set()
    for p in ctx.get('positions') or []:
        held.add(njson.value(p, 'underlying', ''))
    why = 'no setup'
    for u in ctx.get('underlyings') or []:
        sym = njson.value(u, 'symbol', '')
        if sym in held:
            why = sym + ': already holding'
            continue
        spot = njson.value(u, 'spot', 0.0)
        read = u['read'] if 'read' in u else {}
        tag, near = njson.value(read, 'tag', 'thin'), njson.value(read, 'near_tag', 'thin')
        chain = {}   # expiry -> strike -> C/P -> symbol
        for q in u.get('chain') or []:
            if njson.value(q, 'days', 0) <= 2:
                continue
            chain.setdefault(njson.value(q, 'expiry', ''), {}).setdefault(njson.value(q, 'strike', 0.0), {})[njson.value(q, 'right', '')] = \
                njson.value(q, 'symbol', '')
        if not chain or spot <= 0:
            continue
        strikes = chain[min(chain, key=lambda e: e.encode())]
        ks = sorted(strikes)
        atm = 0
        for i in range(len(ks)):
            if abs(ks[i] - spot) < abs(ks[atm] - spot):
                atm = i

        def s_of(i, r):
            if i < 0 or i >= len(ks):
                return ''
            return strikes[ks[i]].get(r, '')
        entry = None
        if style == 'directional' and tag in ('heavy_calls', 'heavy_puts'):
            bull = tag == 'heavy_calls'
            far = atm + 1 if bull else (atm - 1 if atm > 0 else len(ks))
            a, b = s_of(atm, 'C' if bull else 'P'), s_of(far, 'C' if bull else 'P')
            if not a or not b:
                continue
            entry = {'legs': [{'symbol': a, 'intent': 'BTO', 'ratio': 1}, {'symbol': b, 'intent': 'STO', 'ratio': 1}],
                     'qty': 1, 'take_profit_pct': 50, 'stop_loss_pct': 50,
                     'reason': ('[bull call spread]' if bull else '[bear put spread]') + ' ' + sym + ' flow ' + tag + ', near expiry ' + near}
        elif style == 'premium' and tag == 'balanced':
            if atm < 2 or atm + 2 >= len(ks):
                continue
            entry = {'legs': [{'symbol': s_of(atm - 2, 'P'), 'intent': 'BTO', 'ratio': 1},
                              {'symbol': s_of(atm - 1, 'P'), 'intent': 'STO', 'ratio': 1},
                              {'symbol': s_of(atm + 1, 'C'), 'intent': 'STO', 'ratio': 1},
                              {'symbol': s_of(atm + 2, 'C'), 'intent': 'BTO', 'ratio': 1}],
                     'qty': 1, 'take_profit_pct': 50, 'stop_loss_pct': 100, 'reason': '[iron condor] ' + sym + ' flow balanced'}
        elif style == 'naked' and atm > 0:
            entry = {'legs': [{'symbol': s_of(atm - 1, 'P'), 'intent': 'STO', 'ratio': 1}], 'qty': 1,
                     'take_profit_pct': 50, 'stop_loss_pct': 200, 'reason': '[naked put] ' + sym}
        if entry is not None:
            plan['entries'].append(entry)
            why = 'entry on ' + sym
        else:
            why = sym + ': flow ' + tag + ', no ' + style + ' setup'
    plan['reason'] = 'stub ' + style + ': ' + why
    return plan
