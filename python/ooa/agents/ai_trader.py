# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""AI options traders (port of cpp/src/agents/ai_trader): a model reads a context file (the account, positions,
each underlying's options read and near-the-money chain, its own playbook, lessons and results) and writes an
options_plan/1 decision; the risk gate checks every entry before it reaches the engine; open entries are managed
(take profit, stop loss, expiry-day close at 15:30 ET) and their outcomes recorded.

The trader's folder: context/run_N.json and run_N_decision.json, decisions.jsonl, runs.log, costs.jsonl,
outcomes.jsonl, lessons.jsonl, playbook.md, policy.json / policy.jsonl (ai_policy), KILL (stops new runs).
"""
import math
import os
import re
import time
from dataclasses import dataclass, field
from typing import List, Tuple

from ..core.calendar import date_text, days_from_civil, eastern_iso, utc_to_eastern_date
from ..core.contract import default_contract
from ..core.cxxsort import cxx_sort
from ..core.event_queue import EventType, OrderLegSpec, OrderSubmit, Side
from ..core.money import money_text, parse_money
from ..core.occ import OptionRight, parse_occ
from ..core.types import K_NS_PER_SECOND, K_PRICE_SCALE
from ..pricing.bsm import BsmInputs, bsm_greeks
from ..pricing.inputs import years_to_expiry
from ..pricing.iv import IvStatus, bsm_implied_vol
from ..trading.orders import OrderState, side_of, working
from ..trading.strategy import Strategy, attach_strategy, options_read
from . import njson
from .ai_model import ModelConfig, make_model, model_config_from_json
from .osa_signals import feed_history, feed_intraday, flow_side, osa_inputs, read_osa_feed, short_interest

K_MAX_WATCHED_UNDERLYINGS = 40   # what one live poller can follow every few seconds, not a trading rule


@dataclass
class RiskLimits:
    max_contracts_per_order: int = 10
    max_open_contracts: int = 40
    max_daily_loss: int = 2000 * K_PRICE_SCALE
    max_margin_pct: float = 50.0
    min_open_interest: int = 100
    min_volume: int = 10
    allow_unknown_liquidity: bool = False
    allow_naked_shorts: bool = False
    # Shares (12/06/2026; the AI's policy may set them)
    max_shares_per_order: int = 1000
    max_stock_pct: float = 50.0        # a stock position's value after the trade, percent of equity
    allow_short_stock: bool = False


@dataclass
class AiTraderConfig:
    name: str = ''
    enabled: bool = True
    model: ModelConfig = field(default_factory=ModelConfig)
    underlyings: List[str] = field(default_factory=list)
    windows: List[Tuple[int, int]] = field(default_factory=lambda: [(9 * 60 + 45, 15 * 60 + 30)])   # minutes after midnight ET
    every_min: int = 30
    max_cost_usd_per_day: float = 2.0
    starting_cash: int = 100000 * K_PRICE_SCALE
    account_type: str = 'margin'
    chain_strikes: int = 6
    chain_expiries: int = 3
    max_days: int = 45
    limits: RiskLimits = field(default_factory=RiskLimits)
    ai_policy: bool = False   # the trader writes its own risk policy (policy.json) and watch list


_WINDOW = re.compile(r'\s*([+-]?\d+):\s*([+-]?\d+)-\s*([+-]?\d+):\s*([+-]?\d+)')


def parse_window(s):
    m = _WINDOW.match(s)
    if not m:
        return None
    h1, m1, h2, m2 = (int(x) for x in m.groups())
    return h1 * 60 + m1, h2 * 60 + m2


def money_of(j, k, d):
    if k not in j or j[k] is None:
        return d
    v = j[k]
    p = parse_money(v if isinstance(v, str) else njson.dump(v))
    return d if p is None else p


def method_of(reason):
    if len(reason) > 2 and reason[0] == '[':
        e = reason.find(']')
        if e >= 0:
            return reason[1:e]
    return 'unnamed'


def reverse_intent(i):
    return {'BTO': 'STC', 'STO': 'BTC', 'BTC': 'STO'}.get(i, 'BTO')


def trader_config_from_json(j):
    c = AiTraderConfig()
    c.name = njson.value(j, 'name', 'ai_trader')
    c.enabled = njson.value(j, 'enabled', True)
    if 'model' in j:
        c.model = model_config_from_json(j['model'])
    if 'underlyings' in j:
        for u in j['underlyings']:
            if not isinstance(u, str):
                raise TypeError('type must be string')
            c.underlyings.append(u)
    if isinstance(j.get('windows'), list):
        c.windows = [w for w in (parse_window(x) for x in j['windows'] if isinstance(x, str)) if w]
    c.every_min = njson.value(j, 'every_min', c.every_min)
    c.max_cost_usd_per_day = njson.value(j, 'max_cost_usd_per_day', c.max_cost_usd_per_day)
    c.starting_cash = money_of(j, 'starting_cash', c.starting_cash)
    c.account_type = njson.value(j, 'account_type', c.account_type)
    c.chain_strikes = njson.value(j, 'chain_strikes', c.chain_strikes)
    c.chain_expiries = njson.value(j, 'chain_expiries', c.chain_expiries)
    c.max_days = njson.value(j, 'max_days', c.max_days)
    c.ai_policy = njson.value(j, 'ai_policy', c.ai_policy)
    if 'limits' in j:
        l, cl = j['limits'], c.limits
        cl.max_contracts_per_order = njson.value(l, 'max_contracts_per_order', cl.max_contracts_per_order)
        cl.max_open_contracts = njson.value(l, 'max_open_contracts', cl.max_open_contracts)
        cl.max_daily_loss = money_of(l, 'max_daily_loss', cl.max_daily_loss)
        cl.max_margin_pct = njson.value(l, 'max_margin_pct', cl.max_margin_pct)
        cl.min_open_interest = njson.value(l, 'min_open_interest', cl.min_open_interest)
        cl.min_volume = njson.value(l, 'min_volume', cl.min_volume)
        cl.allow_unknown_liquidity = njson.value(l, 'allow_unknown_liquidity', cl.allow_unknown_liquidity)
        cl.allow_naked_shorts = njson.value(l, 'allow_naked_shorts', cl.allow_naked_shorts)
        cl.max_shares_per_order = njson.value(l, 'max_shares_per_order', cl.max_shares_per_order)
        cl.max_stock_pct = njson.value(l, 'max_stock_pct', cl.max_stock_pct)
        cl.allow_short_stock = njson.value(l, 'allow_short_stock', cl.allow_short_stock)
    return c


def load_trader_configs(path):
    """([AiTraderConfig], '') or (None, error)."""
    j = njson.parse(njson.read_text(path))
    if not isinstance(j, dict) or not isinstance(j.get('traders'), list):
        return None, path + ': expected {"traders": [...]}'
    out, names = [], set()
    for t in j['traders']:
        c = trader_config_from_json(t)
        if c.name in names:
            return None, path + ': two traders named ' + c.name
        names.add(c.name)
        out.append(c)
    return out, ''


def valid_ticker(t):
    if not t or len(t) > 6 or not ('A' <= t[0] <= 'Z'):
        return False
    return all('A' <= ch <= 'Z' or '0' <= ch <= '9' or ch == '.' for ch in t)


def _getline_fields(line, sep=','):
    """std::getline over a line split on sep: a trailing empty field is not returned."""
    f = line.split(sep)
    if f and f[-1] == '':
        f.pop()
    return f


MOST_TRADED = ['SPY', 'QQQ', 'IWM', 'DIA', 'AAPL', 'NVDA', 'TSLA', 'MSFT', 'AMZN', 'META', 'GOOGL', 'AMD', 'NFLX', 'AVGO', 'PLTR',
               'COIN', 'MSTR', 'SMCI', 'BAC', 'XLF', 'SLV', 'GLD', 'TLT', 'UBER']
IDEAS_NOTE = 'Ideas only. Many small caps have no listed options or thin ones; your volume floor and the quotes decide.'


def standalone_mode():
    """OOA on a node of its own (OOA_STANDALONE=1, automate/ooa_standalone_feeds.py): its own Alpaca news and ideas."""
    return os.environ.get('OOA_STANDALONE') == '1'


def market_candidates(data_dir):
    """Ideas for the watch list: OSA's screener files ($OSA_DATA or ~/osa_data), or standalone, Alpaca's most actives and
    movers (<data>/ideas/alpaca_ideas.json)."""
    if standalone_mode():
        a = njson.parse(njson.read_text(os.path.join(data_dir, 'ideas', 'alpaca_ideas.json')))
        a = a if isinstance(a, dict) else {}
        return {'most_traded_options': list(MOST_TRADED), 'most_actives': a.get('most_actives', []) if 'most_actives' in a else [],
                'gainers': a['gainers'] if 'gainers' in a else [], 'losers': a['losers'] if 'losers' in a else [], 'note': IDEAS_NOTE}
    c = {'most_traded_options': list(MOST_TRADED)}
    osa = os.environ.get('OSA_DATA') or (os.environ.get('HOME', '') + '/osa_data')
    top = []
    rows = njson.lines(osa + '/screeners/sip/reports/sip_daytrade_top10_regular.csv')
    col = -1
    if rows:
        for i, f in enumerate(_getline_fields(rows[0])):
            if f == 'Ticker':
                col = i
        for line in rows[1:]:
            if col < 0 or len(top) >= 10:
                break
            f = _getline_fields(line)
            if col < len(f) and valid_ticker(f[col]):
                top.append(f[col])
    c['osa_daytrade_top10'] = top
    g = njson.parse(njson.read_text(osa + '/screeners/sip/gainers/alpaca_gainers.json'))
    gl = []
    if isinstance(g, dict) and isinstance(g.get('rows'), list):
        for r in g['rows']:
            t = njson.value(r, 'Ticker', '')
            if valid_ticker(t) and len(gl) < 15:
                gl.append({'ticker': t, 'change_pct': njson.value(r, 'Change', 0.0) * 100})
    c['osa_gainers'] = gl
    c['note'] = IDEAS_NOTE
    return c


def news_context(data_dir, watched, now):
    """OSA's news ($OOA_DATA/news/osa/items/<UTC day>.jsonl): the most mentioned tickers of the last 6 hours and
    the latest headlines of the names watched."""
    out = {'hot': [], 'yours': {}}
    t = now // K_NS_PER_SECOND
    hot, mine = {}, {}
    want = set(watched)
    since = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t - 6 * 3600))
    for back in (1, 0):
        day = time.strftime('%Y-%m-%d', time.gmtime(t - back * 86400))
        for line in njson.lines(os.path.join(data_dir, 'news', 'alpaca' if standalone_mode() else 'osa', 'items', day + '.jsonl')):
            j = njson.parse(line)
            if not isinstance(j, dict):
                continue
            when = njson.value(j, 'time', '')
            if when.encode() < since.encode():
                continue
            title = njson.cut(njson.value(j, 'title', ''), 160)
            rating = njson.value(j, 'rating', '')
            if not isinstance(j.get('symbols'), list):
                continue
            for sy in j['symbols']:
                if not isinstance(sy, str):
                    continue
                h = hot.setdefault(sy, {'n': 0, 'up': 0, 'down': 0, 'latest_time': '', 'latest_title': ''})
                h['n'] += 1
                if rating.startswith('up'):
                    h['up'] += 1
                if rating.startswith('down'):
                    h['down'] += 1
                if when.encode() >= h['latest_time'].encode():
                    h['latest_time'], h['latest_title'] = when, title
                if sy in want:
                    mine.setdefault(sy, []).append((when, title))
    v = cxx_sort([(k, hot[k]) for k in sorted(hot, key=lambda s: s.encode())], lambda a, b: a[1]['n'] > b[1]['n'])
    for k, h in v[:20]:
        out['hot'].append({'ticker': k, 'items_6h': h['n'], 'rated_up': h['up'], 'rated_down': h['down'], 'latest': h['latest_title']})
    for k in sorted(mine, key=lambda s: s.encode()):
        items = cxx_sort(list(mine[k]), lambda a, b: a[0].encode() > b[0].encode())
        out['yours'][k] = [w + ' ' + ti for w, ti in items[:4]]
    out['source'] = 'Alpaca news, last 6 hours' if standalone_mode() else "OSA news database, last 6 hours; ratings are OSA's rules, not advice"
    return out


# ---- the risk gate ----

_ATOF = re.compile(r'\s*([+-]?(?:(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?|inf(?:inity)?|nan))', re.I)


def _atof(t):
    """C atof(): the longest number at the front ('' or no number: 0)."""
    m = _ATOF.match(t)
    try:
        return float(m.group(1)) if m else 0.0
    except ValueError:
        return 0.0


def price_history(sym):
    """The ticker's daily price history (12/06/2026, owner: an options trader watching a stock run up for days or weeks
    may start buying puts, or calls after a long slide; PLTR fell from the 160s to the low 100s, then went over 200),
    from OSA's daily bars (<osa_data>/all_stocks/<SYM>/<SYM>_bars_<stamp>.csv, the newest file): the moves over 5, 10,
    20 and 60 trading days, the up / down streak, where it is in its 20-day range, RSI, the 50 / 200 day averages and
    OSA's trend. None when OSA has no bars for it (standalone: none)."""
    if standalone_mode():
        return None
    od = os.environ.get('OSA_DATA') or ''
    d = os.path.join(od if od else os.environ.get('HOME', '') + '/osa_data', 'all_stocks', sym)
    newest = ''
    try:
        names = os.listdir(d)
    except OSError:
        names = []
    for n in names:
        if n.startswith(sym + '_bars_') and len(n) > 4 and n.endswith('.csv') and n > newest:
            newest = n
    if not newest:
        return None
    try:
        text = open(os.path.join(d, newest), 'rb').read().decode('utf-8', 'replace')
    except OSError:
        return None
    lines = text.split('\n')
    if lines and lines[-1] == '':
        lines.pop()
    if not lines:
        return None
    col = {}
    for i, f in enumerate(_getline_fields(lines[0])):
        col[f] = i
    if 'Date' not in col or 'Close' not in col:
        return None
    rows = []   # the last 61 days
    for line in lines[1:]:
        f = _getline_fields(line)
        if len(f) <= col['Close']:
            continue
        rows.append(f)
        if len(rows) > 61:
            rows.pop(0)
    if len(rows) < 2:
        return None

    def get(r, k):
        i = col.get(k)
        if i is None or i >= len(r) or not r[i]:
            return math.nan
        return _atof(r[i])

    def r2(v):
        return njson.c_round(v * 100) / 100
    last = rows[-1]
    close = get(last, 'Close')
    out = {'date': last[col['Date']] if col['Date'] < len(last) else '', 'close': r2(close), 'source': 'OSA daily bars'}
    for n in (5, 10, 20, 60):
        k = 'change_%dd_pct' % n
        if len(rows) > n:
            then = get(rows[len(rows) - 1 - n], 'Close')
            out[k] = r2((close / then - 1) * 100) if then > 0 else None
        else:
            out[k] = None
    streak = 0   # + up days in a row, - down days in a row
    for i in range(len(rows) - 1, 0, -1):
        c, p = get(rows[i], 'Close'), get(rows[i - 1], 'Close')
        dd = 1 if c > p else -1 if c < p else 0
        if dd == 0 or (streak != 0 and (dd > 0) != (streak > 0)):
            break
        streak += dd
    out['streak_days'] = streak
    hi, lo = -1e300, 1e300
    for i in range(len(rows) - 20 if len(rows) > 20 else 0, len(rows)):
        hh, ll = get(rows[i], 'High'), get(rows[i], 'Low')
        if hh == hh:
            hi = max(hi, hh)
        if ll == ll:
            lo = min(lo, ll)
    if hi > 0 and lo < 1e300:
        out['high_20d'] = r2(hi)
        out['low_20d'] = r2(lo)
        out['from_high_20d_pct'] = r2((close / hi - 1) * 100)
        out['from_low_20d_pct'] = r2((close / lo - 1) * 100)
    for k in ('RSI_14', 'SMA_50', 'SMA_200'):
        v = get(last, k)
        out[k.lower()] = None if v != v else r2(v)
    if 'Trend' in col and col['Trend'] < len(last):
        out['trend'] = last[col['Trend']]
    age = get(last, 'Trend_Age')
    if age == age:
        out['trend_age_days'] = int(age)
    return out


@dataclass
class TraderDay:
    date: str = ''
    start_equity: int = 0


def _risk_check_stock(lim, o, s, day):
    """A stock order (12/06/2026): size, the daily loss stop, short stock as the policy allows, the position's share
    of equity after the trade, then the engine's own checks and the margin use."""
    if o.quantity <= 0:
        return 'quantity must be positive'
    if o.quantity > lim.max_shares_per_order:
        return 'max_shares_per_order: %d > %d' % (o.quantity, lim.max_shares_per_order)
    opening = o.intent in ('BTO', 'STO')
    a = s.account()
    if opening and day.start_equity > 0 and a.equity < day.start_equity - lim.max_daily_loss:
        return 'max_daily_loss: equity %s is down more than %s today' % (money_text(a.equity), money_text(lim.max_daily_loss))
    if o.intent == 'STO' and not lim.allow_short_stock:
        return 'short stock %s (allow_short_stock is off)' % o.stock
    if opening:
        spot = s.spot(o.stock) or 0
        after = s.ledger.position('S:' + o.stock) + (o.quantity if o.intent == 'BTO' else -o.quantity)
        if a.equity > 0 and spot > 0:
            pct = 100.0 * float(abs(after) * spot) / float(a.equity)
            if pct > lim.max_stock_pct:
                return ('max_stock_pct: %s at %.1f%% of equity after the trade > %.1f%%' % (o.stock, pct, lim.max_stock_pct))[:111]
    pv = s.preview(o)
    if not pv.ok:
        return 'engine: ' + pv.reason
    if opening and a.equity > 0 and pv.requirement_after > 0:
        pct = 100.0 * float(pv.requirement_after) / float(a.equity)
        if pct > lim.max_margin_pct:
            return ('max_margin_pct: %.1f%% of equity after the trade > %.1f%%' % (pct, lim.max_margin_pct))[:95]
    return ''


def risk_check(lim, o, s, day):
    if o.stock:
        return _risk_check_stock(lim, o, s, day)
    legs = o.legs if o.legs else [OrderLegSpec(o.contract, o.intent, 1)]
    if o.quantity <= 0:
        return 'quantity must be positive'
    contracts = opening = 0
    for l in legs:
        contracts += o.quantity * l.ratio
        if l.intent in ('BTO', 'STO'):
            opening += o.quantity * l.ratio
    if contracts > lim.max_contracts_per_order:
        return 'max_contracts_per_order: %d > %d' % (contracts, lim.max_contracts_per_order)
    open_now = sum(abs(s.ledger.position(i)) for i in s.ledger.open_instruments() if i.startswith('O:'))
    if open_now + opening > lim.max_open_contracts:
        return 'max_open_contracts: %d > %d' % (open_now + opening, lim.max_open_contracts)
    a = s.account()
    if opening > 0 and day.start_equity > 0 and a.equity < day.start_equity - lim.max_daily_loss:
        return 'max_daily_loss: equity %s is down more than %s today' % (money_text(a.equity), money_text(lim.max_daily_loss))
    if not lim.allow_naked_shorts:
        for sl in legs:
            if sl.intent != 'STO':
                continue
            # Counted in contracts: the legs' ratios times the order quantity
            shorts = longs = 0
            for l in legs:
                if l.contract.right != sl.contract.right:
                    continue
                if l.intent == 'STO' and l.contract.expiry == sl.contract.expiry:
                    shorts += l.ratio * o.quantity
                if l.intent == 'BTO' and not (l.contract.expiry < sl.contract.expiry):
                    longs += l.ratio * o.quantity
            # Shares held cover short calls, 100 a contract (a covered call, 12/06/2026), each share once: short calls
            # already held and not matched by long calls held use up shares first (12/09/2026 release review)
            if sl.contract.right == OptionRight.CALL:
                und = default_contract(sl.contract).underlying
                held_short = held_long = 0
                for i in s.ledger.open_instruments():
                    if not i.startswith('O:'):
                        continue
                    h, _ = parse_occ(i[2:])
                    if h is None or h.right != OptionRight.CALL or default_contract(h).underlying != und:
                        continue
                    q = s.ledger.position(i)
                    if q > 0:
                        held_long += q
                    else:
                        held_short -= q
                cover = max(0, s.ledger.position('S:' + und)) // 100 - max(0, held_short - held_long)
                longs += max(0, cover)
            if longs < shorts:
                return 'naked short %s (no covering long leg; allow_naked_shorts is off)' % sl.contract.to_compact()
    for l in legs:
        if l.intent not in ('BTO', 'STO'):
            continue
        q = s.quote(l.contract)
        if q is None:
            return 'no quote for ' + l.contract.to_compact()
        unknown = q.open_interest < 0 or q.volume < 0
        if unknown and not lim.allow_unknown_liquidity and (lim.min_open_interest > 0 or lim.min_volume > 0):
            return 'liquidity unknown for ' + l.contract.to_compact()
        if 0 <= q.open_interest < lim.min_open_interest:
            return 'liquidity: open interest %d < %d on %s' % (q.open_interest, lim.min_open_interest, l.contract.to_compact())
        if 0 <= q.volume < lim.min_volume:
            return 'liquidity: volume %d < %d on %s' % (q.volume, lim.min_volume, l.contract.to_compact())
    pv = s.preview(o)
    if not pv.ok:
        return 'engine: ' + pv.reason
    if a.equity > 0 and pv.requirement_after > 0:
        pct = 100.0 * float(pv.requirement_after) / float(a.equity)
        if pct > lim.max_margin_pct:
            return 'max_margin_pct: %.1f%% of equity after the trade > %.1f%%' % (pct, lim.max_margin_pct)
    return ''


# ---- the trader ----

@dataclass
class Entry:
    legs: list = field(default_factory=list)
    qty: int = 0
    take_profit_pct: float = 50.0
    stop_loss_pct: float = 50.0
    order_id: int = 0
    exit_order: int = 0
    entry_net: int = 0         # per share, debit > 0
    method: str = ''
    closing: bool = False
    last_value: int = 0        # per share at the last mark (what closing would get)
    valued: bool = False
    closed_why: str = ''
    opened: int = 0
    restored: bool = False     # rebuilt from the journal after a restart
    stock: str = ''            # a stock entry (12/06/2026): its ticker (legs empty), bought (BTO) or sold short (STO)
    stock_intent: str = ''

    def multiplier(self):
        return 100 if not self.stock else 1


def _limits_json(l, unknown=False):
    d = {'max_contracts_per_order': l.max_contracts_per_order, 'max_open_contracts': l.max_open_contracts,
         'max_daily_loss': l.max_daily_loss / 1e4, 'max_margin_pct': l.max_margin_pct,
         'min_open_interest': l.min_open_interest, 'min_volume': l.min_volume,
         'max_shares_per_order': l.max_shares_per_order, 'max_stock_pct': l.max_stock_pct, 'allow_short_stock': l.allow_short_stock}
    if unknown:
        d['allow_unknown_liquidity'] = l.allow_unknown_liquidity
    return d


class AiTrader(Strategy):
    def __init__(self, cfg, folder, prompt):
        self.cfg, self.folder, self.prompt = cfg, folder, prompt
        self.model = make_model(cfg.model)
        os.makedirs(os.path.join(folder, 'context'), exist_ok=True)
        self.playbook = njson.read_text(os.path.join(folder, 'playbook.md'))
        self.lessons = [njson.value(l, 'text', '') for l in (njson.parse(x) for x in njson.lines(os.path.join(folder, 'lessons.jsonl')))
                        if isinstance(l, dict)]
        self.outcomes = [o for o in (njson.parse(x) for x in njson.lines(os.path.join(folder, 'outcomes.jsonl'))) if isinstance(o, dict)]
        self.session = None
        self.last_run = None
        self.runs = 0
        self.day = TraderDay()
        self.entries = []
        self.recent = []
        self.restore_done = False
        self.load_policy()

    def name(self):
        return self.cfg.name

    def underlyings(self):
        """The underlyings it follows now (the cores host reads them for the poller from another thread)."""
        return list(self.cfg.underlyings)

    def _path(self, f):
        return os.path.join(self.folder, f)

    def _write(self, f, text):
        with open(self._path(f), 'w') as out:
            out.write(text)

    def append(self, f, line):
        with open(self._path(f), 'a') as out:
            out.write(line + '\n')

    # ---- AI policy ----
    def apply_policy(self, p):
        """(True, '') or (False, why): a policy object over the limits."""
        if not isinstance(p, dict):
            return False, 'policy is not an object'
        l = RiskLimits(**vars(self.cfg.limits))

        def num(k, lo, hi, cur):
            if k not in p:
                return True, cur
            v = p[k]
            if not njson.is_num(v) or float(v) < lo or float(v) > hi:
                return False, 'policy %s must be a number from %d to %d' % (k, int(lo), int(hi))
            return True, float(v)
        for k, lo, hi, attr in (('max_contracts_per_order', 1, 1000, 'max_contracts_per_order'),
                                ('max_open_contracts', 1, 5000, 'max_open_contracts')):
            ok, v = num(k, lo, hi, float(getattr(l, attr)))
            if not ok:
                return False, v
            setattr(l, attr, int(v))
        ok, v = num('max_daily_loss', 1, 1e9, l.max_daily_loss / 1e4)
        if not ok:
            return False, v
        l.max_daily_loss = int(njson.c_round(v * K_PRICE_SCALE))
        ok, v = num('max_margin_pct', 1, 100, l.max_margin_pct)
        if not ok:
            return False, v
        l.max_margin_pct = v
        for k in ('min_open_interest', 'min_volume'):
            ok, v = num(k, 0, 1e9, float(getattr(l, k)))
            if not ok:
                return False, v
            setattr(l, k, int(v))
        if isinstance(p.get('allow_unknown_liquidity'), bool):
            l.allow_unknown_liquidity = p['allow_unknown_liquidity']
        ok, v = num('max_shares_per_order', 1, 1e6, float(l.max_shares_per_order))
        if not ok:
            return False, v
        l.max_shares_per_order = int(v)
        ok, v = num('max_stock_pct', 1, 100, l.max_stock_pct)
        if not ok:
            return False, v
        l.max_stock_pct = v
        if isinstance(p.get('allow_short_stock'), bool):
            l.allow_short_stock = p['allow_short_stock']
        l.allow_naked_shorts = self.cfg.limits.allow_naked_shorts   # a person's switch, never the policy's
        self.cfg.limits = l
        return True, ''

    def load_policy(self):
        if not self.cfg.ai_policy:
            return
        p = njson.parse(njson.read_text(self._path('policy.json')))
        if isinstance(p, dict):
            self.apply_policy(p['limits'] if 'limits' in p else p)
            if 'underlyings' in p:
                self.apply_watchlist(p['underlyings'])

    def apply_watchlist(self, lst):
        if not isinstance(lst, list) or not lst:
            return False, 'underlyings must be a list of tickers'
        out = []
        for t in lst:
            s = ''.join(ch.upper() if 'a' <= ch <= 'z' else ch for ch in t) if isinstance(t, str) else ''
            if not valid_ticker(s):
                return False, 'not a ticker: ' + (t if isinstance(t, str) else njson.dump(t))
            if s not in out:
                out.append(s)
        if len(out) > K_MAX_WATCHED_UNDERLYINGS:
            return False, 'at most %d underlyings (what the live quote poller can follow)' % K_MAX_WATCHED_UNDERLYINGS
        self.cfg.underlyings = out
        return True, ''

    def record_outcome(self, ctx, en):
        if not en.valued or en.entry_net == 0:
            return
        pnl = (en.last_value - en.entry_net) / 1e4 * en.multiplier() * en.qty
        o = {'time': eastern_iso(ctx.now()), 'method': en.method, 'entry_order': en.order_id, 'qty': en.qty,
             'entry_net': en.entry_net / 1e4, 'exit_value': en.last_value / 1e4, 'pnl_est': njson.c_round(pnl * 100) / 100,
             'result': 'win' if pnl > 0 else 'loss' if pnl < 0 else 'flat',
             'closed': en.closed_why or 'expired or assigned',
             'held_hours': njson.c_round((ctx.now() - en.opened) / 3.6e12 * 10) / 10 if en.opened else 0.0}
        self.outcomes.append(o)
        if len(self.outcomes) > 200:
            self.outcomes.pop(0)
        self.append('outcomes.jsonl', njson.dump(o))

    def attach(self, s):
        self.session = s
        attach_strategy(s, self)

    def update_config(self, cfg):
        keep = self.cfg
        self.cfg = cfg
        self.cfg.name, self.cfg.starting_cash, self.cfg.account_type = keep.name, keep.starting_cash, keep.account_type
        self.model = make_model(self.cfg.model)
        self.load_policy()

    def killed(self):
        """None, or why (the KILL file's first line)."""
        p = self._path('KILL')
        if not os.path.exists(p):
            return None
        first = (njson.read_text(p).split('\n') or [''])[0]
        return first or 'KILL file'

    def cost_today(self, date):
        total = 0.0
        for line in njson.lines(self._path('costs.jsonl')):
            c = njson.parse(line)
            if isinstance(c, dict) and njson.cut(njson.value(c, 'time', ''), 10) == date:
                total += njson.value(c, 'cost_usd', 0.0)
        return total

    def on_close(self, ctx, d):
        pass

    def on_event(self, ctx, e):
        if e.type() != EventType.UNDERLYING:
            return
        u = e.payload.symbol
        if self.cfg.underlyings and u not in self.cfg.underlyings:
            return
        d, sod = utc_to_eastern_date(ctx.now())
        if self.day.date != date_text(d):
            self.day.date = date_text(d)
            self.day.start_equity = ctx.account().equity
        if not self.restore_done:
            self.restore_done = True
            self.restore_entries(ctx)
        self.manage(ctx)
        minute = sod // 60
        in_window = any(w[0] <= minute <= w[1] for w in self.cfg.windows)
        if not in_window or not self.cfg.enabled:
            return
        if self.last_run is not None and ctx.now() - self.last_run < self.cfg.every_min * 60 * K_NS_PER_SECOND:
            return
        self.last_run = ctx.now()
        self.run_once(ctx)

    def build_context(self, ctx):
        a = ctx.account()
        c = {'schema': 'options_context/1', 'trader': self.cfg.name, 'time': eastern_iso(ctx.now()), 'virtual': True}
        c['account'] = {'type': a.type, 'cash': a.cash / 1e4, 'equity': a.equity / 1e4, 'buying_power': a.buying_power / 1e4,
                        'initial_requirement': a.initial_requirement / 1e4, 'realized': a.realized / 1e4,
                        'unrealized': a.unrealized / 1e4, 'fees': a.fees / 1e4, 'day_start_equity': self.day.start_equity / 1e4}
        l = self.cfg.limits
        c['limits'] = _limits_json(l)
        c['limits']['allow_naked_shorts'] = l.allow_naked_shorts
        if self.cfg.ai_policy:
            c['limits_are_your_policy'] = True
            c['your_underlyings'] = list(self.cfg.underlyings)
            c['max_underlyings'] = K_MAX_WATCHED_UNDERLYINGS
            data_dir = os.environ.get('OOA_DATA') or os.path.dirname(os.path.dirname(os.path.normpath(self.folder)))
            c['market_candidates'] = market_candidates(data_dir)
            c['news'] = news_context(data_dir, self.cfg.underlyings, ctx.now())
            pol = njson.parse(njson.read_text(self._path('policy.json')))
            if isinstance(pol, dict) and 'notes' in pol:
                c['your_policy_notes'] = pol['notes']
        c['positions'] = []
        if self.session is not None:
            for p in self.session.positions():
                und = p.instrument[2:]
                if p.instrument.startswith('O:'):
                    occ, _ = parse_occ(und)
                    if occ is not None:
                        und = default_contract(occ).underlying
                c['positions'].append({'instrument': p.instrument, 'underlying': und, 'qty': p.qty, 'basis': p.basis / 1e4,
                                       'mark': p.mark.price / 1e4, 'mark_source': p.mark.source, 'unrealized': p.unrealized / 1e4})
        c['underlyings'] = []
        today = utc_to_eastern_date(ctx.now())[0]
        tdays = days_from_civil(today)
        osa_feed = read_osa_feed(set(self.cfg.underlyings), ctx.now())   # OSA's stock data (12/06/2026)
        osa_in = osa_inputs()
        for u in self.cfg.underlyings:
            sp = ctx.spot(u)
            if sp is None:
                continue
            spot = sp / 1e4
            qs = ctx.quotes_of(u)
            r = options_read(qs, sp, ctx.now())
            uj = {'symbol': u, 'spot': spot}
            hist = price_history(u)
            of = osa_feed.get(u)
            if hist is None and of is not None:
                hist = feed_history(of)   # SPY, QQQ: no all_stocks bars
            if hist is not None:
                uj['history'] = hist
            if of is not None:   # today's session (OSA's 5 minute bars)
                intra = feed_intraday(of, ctx.now())
                if intra is not None:
                    uj['intraday'] = intra
            si = short_interest(osa_in, u)
            if si is not None:
                uj['short_interest'] = si
            uj['flow_side'] = flow_side(qs)
            sq = ctx.stock_quote(u)   # the stock itself (12/06/2026: the trader may trade the shares)
            if sq is not None:
                uj['stock'] = {'bid': sq[0] / 1e4, 'ask': sq[1] / 1e4, 'last': sq[2] / 1e4, 'position': ctx.stock_position(u)}
            uj['read'] = {'call_volume': r.call_volume, 'put_volume': r.put_volume, 'call_put_ratio': r.call_put_ratio,
                          'put_share': r.put_share, 'ntm_calls': r.ntm_calls, 'ntm_puts': r.ntm_puts, 'tag': r.tag,
                          'near_call_volume': r.near_call_volume, 'near_put_volume': r.near_put_volume,
                          'near_ratio': r.near_ratio, 'near_tag': r.near_tag,
                          'top_call': r.top_call.to_compact() if r.has_top_call else '',
                          'top_put': r.top_put.to_compact() if r.has_top_put else ''}
            exps = set()
            for q in qs:
                days = days_from_civil(q.contract.expiry) - tdays
                if 0 <= days <= self.cfg.max_days:
                    exps.add(date_text(q.contract.expiry))
            keep = sorted(exps)
            if len(keep) > self.cfg.chain_expiries:
                keep = keep[:self.cfg.chain_expiries]
            ks = sorted({q.contract.strike_milli / 1000.0 for q in qs})
            atm = 0
            for i in range(len(ks)):
                if abs(ks[i] - spot) < abs(ks[atm] - spot):
                    atm = i
            cs = self.cfg.chain_strikes
            lo = ks[atm - cs if atm >= cs else 0] if ks else 0
            hi = ks[min(len(ks) - 1, atm + cs)] if ks else 0
            uj['chain'] = []
            for q in qs:
                k = q.contract.strike_milli / 1000.0
                e = date_text(q.contract.expiry)
                if e not in keep or k < lo or k > hi:
                    continue
                right = q.contract.right.value
                qj = {'symbol': q.contract.to_compact(), 'expiry': e, 'days': days_from_civil(q.contract.expiry) - tdays,
                      'right': right, 'strike': k, 'bid': q.bid / 1e4, 'ask': q.ask / 1e4,
                      'open_interest': q.open_interest, 'volume': q.volume}
                if q.bid > 0 and q.ask > 0:
                    t = years_to_expiry(ctx.now(), default_contract(q.contract))
                    iv = bsm_implied_vol((q.bid + q.ask) / 2e4, BsmInputs(spot, k, t, 0.04, 0, 0, right))
                    if iv.status == IvStatus.OK:
                        qj['iv'] = iv.sigma
                        qj['delta'] = bsm_greeks(BsmInputs(spot, k, t, 0.04, 0, iv.sigma, right)).delta
                uj['chain'].append(qj)
            c['underlyings'].append(uj)
        c['recent_decisions'] = list(self.recent)
        c['your_playbook'] = self.playbook
        c['your_lessons'] = self.lessons[-20:]
        res = {'latest': self.outcomes[-20:], 'by_method': {}}
        for o in self.outcomes:
            mk = njson.value(o, 'method', '?') or '?'
            m = res['by_method'].setdefault(mk, {'trades': 0, 'wins': 0, 'losses': 0, 'pnl_est': 0.0})
            m['trades'] += 1
            if njson.value(o, 'result', '') == 'win':
                m['wins'] += 1
            if njson.value(o, 'result', '') == 'loss':
                m['losses'] += 1
            m['pnl_est'] = njson.c_round((float(m['pnl_est']) + njson.value(o, 'pnl_est', 0.0)) * 100) / 100
        c['your_results'] = res
        c['report_card'] = {'realized': a.realized / 1e4, 'unrealized': a.unrealized / 1e4, 'fees': a.fees / 1e4,
                            'ai_cost_today': self.cost_today(date_text(today)), 'runs': self.runs}
        return c

    def close_entry(self, ctx, en, why):
        if not en.closed_why:
            en.closed_why = why
        o = OrderSubmit()
        left = ''
        if en.stock:   # a stock entry: sell the shares (or buy them back), all that is still held
            held = abs(ctx.stock_position(en.stock))
            if held == 0:
                en.closing, en.exit_order = True, 0
                return
            o.stock = en.stock
            o.intent = reverse_intent(en.stock_intent)
            o.quantity = min(held, en.qty)
            o.type = 'market'
            o.tag = 'ai:' + self.cfg.name
            o.decision = [('trader', self.cfg.name), ('exit', why), ('method', en.method), ('entry_order', str(en.order_id)),
                          ('entry_net', money_text(en.entry_net))]
            en.exit_order = ctx.submit(o)
            x = ctx.order(en.exit_order)
            en.closing = x is not None and x.state != OrderState.REJECTED
            self.append('decisions.jsonl', njson.dump({'time': eastern_iso(ctx.now()), 'trader': self.cfg.name, 'exit': why,
                                                       'entry_order': en.order_id, 'exit_order': en.exit_order,
                                                       'state': x.state if x is not None else 'none',
                                                       'reason': x.reason if x is not None else ''}))
            return
        for l in en.legs:
            if ctx.position(l.contract) == 0:
                continue   # already gone (expired, assigned)
            q = ctx.quote(l.contract)
            if l.intent == 'BTO' and (q is None or q.bid <= 0):
                left += ('' if not left else ' ') + l.contract.to_compact()
                continue
            o.legs.append(OrderLegSpec(l.contract, reverse_intent(l.intent), l.ratio))
        if not o.legs:
            en.closing, en.exit_order = True, 0
            return
        if len(o.legs) == 1 and o.legs[0].ratio == 1:
            o.contract, o.intent = o.legs[0].contract, o.legs[0].intent
            o.legs = []
        else:
            o.intent, o.contract = 'COMBO', o.legs[0].contract
        o.quantity = en.qty
        o.tag = 'ai:' + self.cfg.name
        o.decision = [('trader', self.cfg.name), ('exit', why), ('method', en.method), ('entry_order', str(en.order_id)),
                      ('entry_net', money_text(en.entry_net)), ('left_to_expire', left)]
        en.exit_order = ctx.submit(o)
        x = ctx.order(en.exit_order)
        en.closing = x is not None and x.state != OrderState.REJECTED
        self.append('decisions.jsonl', njson.dump({'time': eastern_iso(ctx.now()), 'trader': self.cfg.name, 'exit': why,
                                                   'entry_order': en.order_id, 'exit_order': en.exit_order,
                                                   'state': x.state if x is not None else 'none',
                                                   'reason': x.reason if x is not None else ''}))

    def manage(self, ctx):
        today = days_from_civil(utc_to_eastern_date(ctx.now())[0])
        for en in self.entries:
            o = ctx.order(en.order_id)
            if en.closing:
                x = ctx.order(en.exit_order) if en.exit_order else None
                if x is not None and not working(x.state) and x.state != OrderState.FILLED:
                    en.closing = False
                else:
                    continue
            if not en.restored and (o is None or o.filled == 0):
                continue
            if en.entry_net == 0 and o is not None:
                avg = o.average_price()
                en.entry_net = avg if o.combo() else (avg if side_of(o.intent) == Side.BUY else -avg)
            value, marked, days_left = 0, True, 9999
            if en.stock:   # shares: the stock's price (a short entry's value is the negative)
                sp = ctx.spot(en.stock)
                marked = sp is not None and sp > 0
                sp = sp or 0
                value = -sp if en.stock_intent == 'STO' else sp
            for l in en.legs:
                m = ctx.mark(l.contract)
                if m.source == 'none':
                    marked = False
                value += (1 if l.intent == 'BTO' else -1) * m.price * l.ratio
                days_left = min(days_left, days_from_civil(l.contract.expiry) - today)
            if not marked:
                continue
            en.last_value, en.valued = value, True
            if not en.opened:
                en.opened = ctx.now()
            base = abs(float(en.entry_net))
            pnl = float(value - en.entry_net)
            sod = utc_to_eastern_date(ctx.now())[1]
            if days_left < 0 or (days_left == 0 and sod >= 15 * 3600 + 30 * 60):
                self.close_entry(ctx, en, 'expiry day close')
            elif base > 0 and pnl >= en.take_profit_pct / 100.0 * base:
                self.close_entry(ctx, en, 'take profit')
            elif base > 0 and pnl <= -en.stop_loss_pct / 100.0 * base:
                self.close_entry(ctx, en, 'stop loss')

        def done(en):
            o = ctx.order(en.order_id)
            if en.stock and ctx.stock_position(en.stock) != 0:
                if en.restored:
                    return False
                if o is not None and o.filled > 0:
                    return False
            if en.restored:
                if any(ctx.position(l.contract) != 0 for l in en.legs):
                    return False
                self.record_outcome(ctx, en)
                return True
            if o is None:
                return True
            if not working(o.state) and o.filled == 0:
                return True
            if o.filled == 0:
                return False
            if any(ctx.position(l.contract) != 0 for l in en.legs):
                return False
            self.record_outcome(ctx, en)
            return True
        self.entries = [en for en in self.entries if not done(en)]

    def restore_entries(self, ctx):
        """After a restart: the open entries rebuilt from journal.jsonl and decisions.jsonl."""
        tpsl = {}
        for line in njson.lines(self._path('decisions.jsonl')):
            d = njson.parse(line)
            if not isinstance(d, dict) or not isinstance(d.get('entries'), list):
                continue
            for e in d['entries']:
                if isinstance(e, dict) and njson.is_int(e.get('order_id')) and e['order_id'] >= 0:
                    shares = isinstance(e.get('stock'), str)   # a stock entry's defaults are 20 / 10
                    tpsl[e['order_id']] = (njson.value(e, 'take_profit_pct', 20.0 if shares else 50.0),
                                           njson.value(e, 'stop_loss_pct', 10.0 if shares else 50.0))
        open_ = {}
        for line in njson.lines(self._path('journal.jsonl')):
            j = njson.parse(line)
            if not isinstance(j, dict) or njson.value(j, 'event', '') != 'fill':
                continue
            d = j['decision'] if isinstance(j.get('decision'), dict) else {}
            if 'entry_order' in d:   # an exit of one of our entries
                eo = d['entry_order'] if isinstance(d['entry_order'], str) else njson.dump(d['entry_order'])
                m = re.match(r'\s*\+?(\d+)', eo)
                open_.pop(int(m.group(1)) if m else 0, None)
                continue
            if njson.value(d, 'trader', '') != self.cfg.name:
                continue
            id, qty = njson.value(j, 'order_id', 0), njson.value(j, 'qty', 0)
            if not id or qty <= 0:
                continue
            en = Entry(order_id=id, qty=qty, method=njson.value(d, 'method', ''), restored=True, opened=njson.value(j, 'ts', 0))
            if njson.value(j, 'stock', False):   # a stock entry (12/06/2026)
                intent = njson.value(j, 'intent', '')
                if intent not in ('BTO', 'STO'):
                    continue
                en.stock, en.stock_intent = njson.value(j, 'symbol', ''), intent
                px = float(j['price']) if njson.is_num(j.get('price')) else 0.0
                en.entry_net = int(njson.c_round((px if intent == 'BTO' else -px) * K_PRICE_SCALE))
                if id in tpsl:
                    en.take_profit_pct, en.stop_loss_pct = tpsl[id]
                open_[id] = en
                continue

            def add_leg(sym, intent, leg_qty):
                occ, _ = parse_occ(sym)
                if occ is None:
                    return False
                en.legs.append(OrderLegSpec(occ, intent, max(1, _cdiv(leg_qty, qty))))
                return True
            ok = True
            if isinstance(j.get('legs'), list):
                for l in j['legs']:
                    ok = ok and add_leg(njson.value(l, 'symbol', ''), njson.value(l, 'intent', ''), njson.value(l, 'qty', qty))
                if njson.is_num(j.get('net')):
                    en.entry_net = int(njson.c_round(float(j['net']) * K_PRICE_SCALE))
            else:
                intent = njson.value(j, 'intent', '')
                if intent not in ('BTO', 'STO'):
                    continue
                ok = add_leg(njson.value(j, 'symbol', ''), intent, qty)
                px = float(j['price']) if njson.is_num(j.get('price')) else 0.0
                en.entry_net = int(njson.c_round((px if intent == 'BTO' else -px) * K_PRICE_SCALE))
            if not ok or not en.legs:
                continue
            if id in tpsl:
                en.take_profit_pct, en.stop_loss_pct = tpsl[id]
            open_[id] = en
        n = 0
        for id in sorted(open_):
            en = open_[id]
            held = (bool(en.stock) and ctx.stock_position(en.stock) != 0) or any(ctx.position(l.contract) != 0 for l in en.legs)
            known = any(e.order_id == id for e in self.entries)
            if held and not known:
                self.entries.append(en)
                n += 1
        if n:
            self.append('runs.log', '%s restored %d open entries from the journal (take profit / stop management resumes)' % (
                eastern_iso(ctx.now()), n))

    def run_once(self, ctx):
        now = eastern_iso(ctx.now())
        why = self.killed()
        if why is not None:
            self.append('runs.log', now + ' skipped: killed (' + why + ')')
            return
        spent = self.cost_today(now[:10])
        if self.cfg.max_cost_usd_per_day > 0 and spent >= self.cfg.max_cost_usd_per_day:
            self.append('runs.log', now + ' skipped: AI cost today %f reached the cap' % spent)
            return
        self.runs += 1
        ctx_file = os.path.join(self.folder, 'context', 'run_%d.json' % self.runs)
        dec_file = os.path.join(self.folder, 'context', 'run_%d_decision.json' % self.runs)
        context = self.build_context(ctx)
        context['decision_file'] = dec_file
        self._write(os.path.join('context', 'run_%d.json' % self.runs), njson.dump(context, 1))
        reply = self.model.decide(self.prompt, ctx_file, dec_file, os.path.join(self.folder, 'context'))
        mc = self.cfg.model
        self.append('runs.log', '%s run %d %s: %s\n%s' % (now, self.runs, mc.backend, 'ok' if reply.ok else reply.why, reply.log))
        if reply.cost_usd > 0 or mc.backend != 'stub':
            self.append('costs.jsonl', njson.dump({'time': now, 'run': self.runs, 'backend': mc.backend, 'model': mc.model,
                                                   'cost_usd': float(reply.cost_usd)}))
        rec = {'time': now, 'trader': self.cfg.name, 'run': self.runs, 'backend': mc.backend, 'model': mc.model,
               'context_file': ctx_file, 'cost_usd': float(reply.cost_usd)}
        plan = njson.parse(reply.decision) if reply.ok else None
        if not reply.ok or not isinstance(plan, dict):
            rec['ok'] = False
            rec['why'] = 'the decision is not a JSON object' if reply.ok else reply.why
            self.append('decisions.jsonl', njson.dump(rec))
            return
        rec['ok'] = True
        rec['plan_reason'] = njson.value(plan, 'reason', '')
        rec['entries'] = []
        has_policy_obj = isinstance(plan.get('policy'), dict)
        if self.cfg.ai_policy:
            if 'underlyings' in plan:
                wl = plan['underlyings']
            elif has_policy_obj and 'underlyings' in plan['policy']:
                wl = plan['policy']['underlyings']
            else:
                wl = None
            if wl is not None:
                before = list(self.cfg.underlyings)
                ok, bad = self.apply_watchlist(wl)
                if ok:
                    rec['underlyings'] = list(self.cfg.underlyings)
                    if before != self.cfg.underlyings and not has_policy_obj:
                        pol = njson.parse(njson.read_text(self._path('policy.json')))
                        if not isinstance(pol, dict):
                            pol = {}
                        pol['underlyings'] = list(self.cfg.underlyings)
                        pol['time'] = now
                        self._write('policy.json', njson.dump(pol, 1))
                else:
                    rec['underlyings'] = 'refused: ' + bad
        if self.cfg.ai_policy and 'policy' in plan:
            pol = plan['policy']
            ok, bad = self.apply_policy(pol)
            if ok:
                saved = {'time': now, 'run': self.runs, 'limits': _limits_json(self.cfg.limits, True)}
                if isinstance(pol, dict) and isinstance(pol.get('notes'), str):
                    saved['notes'] = njson.cut(pol['notes'], 2000)
                saved['underlyings'] = list(self.cfg.underlyings)
                self._write('policy.json', njson.dump(saved, 1))
                self.append('policy.jsonl', njson.dump(saved))
                rec['policy'] = 'updated'
            else:
                rec['policy'] = 'refused: ' + bad
        reads = {}
        for u in context['underlyings']:
            reads[njson.value(u, 'symbol', '')] = u
        for e in plan['entries'] if isinstance(plan.get('entries'), list) else []:
            out = dict(e) if isinstance(e, dict) else e
            o = OrderSubmit()
            bad = ''
            if isinstance(e, dict) and isinstance(e.get('stock'), str):   # shares (12/06/2026): {"stock": "NVDA", "intent": "BUY", "qty": 100}
                t = ''.join(ch.upper() if 'a' <= ch <= 'z' else ch for ch in e['stock'])
                inn = njson.value(e, 'intent', 'BUY')
                inn = ''.join(ch.upper() if 'a' <= ch <= 'z' else ch for ch in inn)
                inn = {'BUY': 'BTO', 'SELL': 'STC', 'SHORT': 'STO', 'COVER': 'BTC'}.get(inn, inn)
                if not valid_ticker(t):
                    bad = 'bad stock ticker ' + t
                elif inn not in ('BTO', 'STC', 'STO', 'BTC'):
                    bad = 'stock intent must be BUY, SELL, SHORT or COVER'
                o.stock, o.intent = t, inn
                o.quantity = njson.value(e, 'qty', 1)
                if not bad:
                    if 'limit' in e and e['limit'] is not None:
                        o.type, o.limit = 'limit', money_of(e, 'limit', 0)
                    else:
                        o.type = 'market'
                    o.tag = 'ai:' + self.cfg.name
                    reason = njson.value(e, 'reason', '')
                    u = reads.get(t, {})
                    o.decision = [('trader', self.cfg.name), ('backend', mc.backend), ('model', mc.model), ('run', str(self.runs)),
                                  ('method', method_of(reason)), ('reason', reason),
                                  ('spot', njson.dump(u['spot']) if 'spot' in u else ''), ('context_file', ctx_file)]
                    bad = risk_check(self.cfg.limits, o, self.session, self.day)
                    if bad:
                        bad = 'risk: ' + bad
                if bad:
                    out['status'], out['why'] = 'refused', bad
                else:
                    id = ctx.submit(o)
                    ord_ = ctx.order(id)
                    out['order_id'] = id
                    out['status'] = ord_.state if ord_ is not None else 'none'
                    if ord_ is not None and ord_.state == OrderState.REJECTED:
                        out['why'] = ord_.reason
                    elif inn in ('BTO', 'STO'):   # an opening order is an entry: take profit / stop managed
                        self.entries.append(Entry(stock=t, stock_intent=inn, qty=o.quantity,
                                                  take_profit_pct=njson.value(e, 'take_profit_pct', 20.0),
                                                  stop_loss_pct=njson.value(e, 'stop_loss_pct', 10.0), order_id=id,
                                                  method=method_of(njson.value(e, 'reason', ''))))
                rec['entries'].append(out)
                continue
            if isinstance(e, dict) and isinstance(e.get('legs'), list):
                for l in e['legs']:
                    occ, _ = parse_occ(njson.value(l, 'symbol', ''))
                    if occ is None:
                        bad = 'bad leg symbol ' + njson.value(l, 'symbol', '')
                        break
                    o.legs.append(OrderLegSpec(occ, njson.value(l, 'intent', ''), njson.value(l, 'ratio', 1)))
            if not bad and not o.legs:
                bad = 'an entry needs legs'
            o.quantity = njson.value(e, 'qty', 1)
            if not bad:
                if len(o.legs) == 1 and o.legs[0].ratio == 1:
                    o.contract, o.intent = o.legs[0].contract, o.legs[0].intent
                    o.legs = []
                else:
                    o.intent, o.contract = 'COMBO', o.legs[0].contract
                if 'limit' in e and e['limit'] is not None:
                    o.type, o.limit = 'limit', money_of(e, 'limit', 0)
                else:
                    o.type = 'market'
                o.tag = 'ai:' + self.cfg.name
                reason = njson.value(e, 'reason', '')
                u = reads.get(default_contract(o.contract).underlying, {})
                rd = u.get('read')
                o.decision = [('trader', self.cfg.name), ('backend', mc.backend), ('model', mc.model), ('run', str(self.runs)),
                              ('method', method_of(reason)), ('reason', reason),
                              ('spot', njson.dump(u['spot']) if 'spot' in u else ''),
                              ('read_tag', njson.value(rd, 'tag', '') if 'read' in u else ''),
                              ('call_put_ratio', njson.dump(rd.get('call_put_ratio')) if 'read' in u else ''),
                              ('near_tag', njson.value(rd, 'near_tag', '') if 'read' in u else ''),
                              ('context_file', ctx_file)]
                bad = risk_check(self.cfg.limits, o, self.session, self.day)
                if bad:
                    bad = 'risk: ' + bad
            if bad:
                out['status'], out['why'] = 'refused', bad
            else:
                id = ctx.submit(o)
                ord_ = ctx.order(id)
                out['order_id'] = id
                out['status'] = ord_.state if ord_ is not None else 'none'
                if ord_ is not None and ord_.state == OrderState.REJECTED:
                    out['why'] = ord_.reason
                else:
                    self.entries.append(Entry(legs=list(o.legs) if o.legs else [OrderLegSpec(o.contract, o.intent, 1)], qty=o.quantity,
                                              take_profit_pct=njson.value(e, 'take_profit_pct', 50.0),
                                              stop_loss_pct=njson.value(e, 'stop_loss_pct', 50.0), order_id=id,
                                              method=method_of(njson.value(e, 'reason', ''))))
            rec['entries'].append(out)
        for x in plan['exits'] if isinstance(plan.get('exits'), list) else []:
            inst = njson.value(x, 'instrument', njson.value(x, 'symbol', ''))
            if inst.startswith('O:'):
                inst = inst[2:]
            tk = inst[2:] if inst.startswith('S:') else inst
            for en in self.entries:
                if not en.closing and en.stock and en.stock == tk:
                    self.close_entry(ctx, en, 'plan exit: ' + njson.value(x, 'reason', ''))
            for en in self.entries:
                for l in en.legs:
                    if not en.closing and l.contract.to_compact() == inst:
                        self.close_entry(ctx, en, 'plan exit: ' + njson.value(x, 'reason', ''))
        if isinstance(plan.get('playbook'), str):
            self.playbook = njson.cut(plan['playbook'], 4000)
            self._write('playbook.md', self.playbook)
        for l in plan['lessons'] if isinstance(plan.get('lessons'), list) else []:
            t = l if isinstance(l, str) else njson.value(l, 'text', '')
            if not t:
                continue
            self.lessons.append(t)
            self.append('lessons.jsonl', njson.dump({'time': now, 'text': t}))
        self.append('decisions.jsonl', njson.dump(rec))
        brief = {'time': now, 'reason': rec['plan_reason'], 'entries': [
            {'reason': njson.value(e, 'reason', ''), 'status': njson.value(e, 'status', ''), 'why': njson.value(e, 'why', '')}
            for e in rec['entries']]}
        self.recent.append(brief)
        if len(self.recent) > 5:
            self.recent.pop(0)


def _cdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def default_options_prompt():
    return ('You are an AI options trader with a virtual account. Read the context file (JSON) and write one options_plan/1 '
            'JSON decision: {"schema": "options_plan/1", "entries": [{"legs": [{"symbol": "OCC", "intent": "BTO|STO|BTC|STC", '
            '"ratio": 1}], "qty": 1, "limit": null, "take_profit_pct": 50, "stop_loss_pct": 50, "reason": "[method] ..."}], '
            '"exits": [], "playbook": "...", "lessons": [], "reason": "..."}. Short legs must be covered (defined risk).')
