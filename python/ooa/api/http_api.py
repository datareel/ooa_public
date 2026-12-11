# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The local HTTP JSON API (port of cpp/src/api/http_api), byte for byte the same answers as ooa_prod's:

  GET  /api/account | /api/pnl | /api/clock | /api/positions | /api/orders | /api/quote?symbol=OCC
       /api/chain?underlying=T | /api/surface?underlying=T | /api/whatif?spot=..&vol=..&days=N | /api/greeks
       /api/history | /api/attribution | /api/activity | /api/payoff
  POST /api/order | /api/cancel | /api/preview | /api/replace   (JSON bodies)
  GET  anything else: a file of the web folder (/ = index.html)

ApiServer listens on 127.0.0.1 (one request at a time, Connection: close), as the C++ server does.
"""
import json
import os
import re
import socket
import threading

from ..agents import njson
from ..core.calendar import date_text, days_from_civil, eastern_iso
from ..core.contract import default_contract
from ..core.json_writer import JsonArr, JsonObj, json_double
from ..core.money import parse_money
from ..core.occ import Date, OptionRight, parse_occ
from ..portfolio.analytics import Attribution, MarketState, ModelPosition, attribute, what_if
from ..pricing.bsm import BsmInputs, bsm_greeks
from ..pricing.inputs import years_to_expiry
from ..pricing.iv import IvStatus, bsm_implied_vol
from ..pricing.vol_surface import build_surface
from ..trading.orders import OrderState
from ..trading.ticket import PayoffLeg, summarize
from ..core.event_queue import OrderLegSpec, OrderSubmit


class HttpRequest:
    def __init__(self, method='', target='', path='', query='', body=''):
        self.method, self.target, self.path, self.query, self.body = method, target, path, query, body

    def param(self, name):
        parts = self.query.split('&')
        if parts and parts[-1] == '':
            parts.pop()
        for kv in parts:
            eq = kv.find('=')
            if url_decode(kv if eq < 0 else kv[:eq]) == name:
                return '' if eq < 0 else url_decode(kv[eq + 1:])
        return ''


class HttpResponse:
    def __init__(self, status=200, content_type='application/json', body=b''):
        self.status, self.content_type = status, content_type
        self.body = body.encode('utf-8', 'surrogateescape') if isinstance(body, str) else body


_HEX = '0123456789abcdefABCDEF'


def url_decode(s):
    b = s.encode('utf-8', 'surrogateescape')
    out = bytearray()
    i = 0
    while i < len(b):
        c = chr(b[i])
        if c == '+':
            out.append(32)
        elif c == '%' and i + 2 < len(b) and chr(b[i + 1]) in _HEX and chr(b[i + 2]) in _HEX:
            out.append(int(b[i + 1:i + 3], 16))
            i += 2
        else:
            out.append(b[i])
        i += 1
    return out.decode('utf-8', 'surrogateescape')


_NUM = re.compile(r'\s*[+-]?(?:inf(?:inity)?|nan|(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)', re.I)


def atof(s):
    """C atof: the longest number prefix, 0 when none."""
    m = _NUM.match(s)
    if not m:
        return 0.0
    t = m.group(0).strip()
    try:
        return float(t)
    except ValueError:
        return 0.0


def _json(status, body):
    return HttpResponse(status, 'application/json', body)


def _error(status, why):
    return _json(status, JsonObj().add('error', why).dump())


def account_json(a):
    o = (JsonObj().add('account', a.type).money('cash', a.cash).money('collateral', a.collateral).money('reserved', a.reserved)
         .money('buying_power', a.buying_power).money('market_value', a.market_value).money('equity', a.equity)
         .money('realized', a.realized).money('unrealized', a.unrealized).money('fees', a.fees).add('model_marks', a.model_marks))
    if a.type == 'margin':
        (o.money('initial_requirement', a.initial_requirement).money('maintenance_requirement', a.maintenance_requirement)
         .money('excess', a.excess).add('margin_call', a.margin_call))
    return o


def quote_json(q):
    c = q.contract
    return (JsonObj().add('symbol', c.to_compact()).add('root', c.root).add('expiry', date_text(c.expiry))
            .add('right', 'C' if c.right == OptionRight.CALL else 'P').money('strike', c.strike_milli * 10).money('bid', q.bid)
            .money('ask', q.ask).add('bid_size', q.bid_size).add('ask_size', q.ask_size).money('last', q.last)
            .add('volume', q.volume).add('open_interest', q.open_interest))


def _money_field(j, k, cur):
    """(ok, value)."""
    if k not in j or j[k] is None:
        return True, cur
    v = j[k] if isinstance(j[k], str) else njson.dump(j[k])
    p = parse_money(v)
    return (False, cur) if p is None else (True, p)


def _content_type(path):
    for e, t in (('.html', 'text/html; charset=utf-8'), ('.js', 'text/javascript; charset=utf-8'), ('.css', 'text/css; charset=utf-8'),
                 ('.json', 'application/json'), ('.svg', 'image/svg+xml')):
        if path.endswith(e):
            return t
    return 'application/octet-stream'


def order_from_json(j):
    """(OrderSubmit, '') or (None, why)."""
    o = OrderSubmit()
    o.intent = njson.value(j, 'intent', '')
    o.quantity = int(j['qty']) if njson.is_num(j.get('qty')) else 0
    o.type = njson.value(j, 'type', '')
    o.tif = njson.value(j, 'tif', 'DAY')
    o.tag = njson.value(j, 'tag', '')
    ok1, o.limit = _money_field(j, 'limit', o.limit)
    ok2, o.stop = _money_field(j, 'stop', o.stop) if ok1 else (True, o.stop)
    if not ok1 or not ok2:
        return None, 'bad limit or stop'
    if isinstance(j.get('legs'), list) and j['legs']:
        for l in j['legs']:
            occ, _ = parse_occ(njson.value(l, 'symbol', ''))
            if occ is None:
                return None, 'bad leg symbol'
            o.legs.append(OrderLegSpec(occ, njson.value(l, 'intent', ''), njson.value(l, 'ratio', 1)))
        o.intent, o.contract = 'COMBO', o.legs[0].contract
    else:
        occ, _ = parse_occ(njson.value(j, 'symbol', ''))
        if occ is None:
            return None, 'symbol must be an OCC option symbol'
        o.contract = occ
    if isinstance(j.get('decision'), dict):
        d = j['decision']
        o.decision = [(k, d[k] if isinstance(d[k], str) else njson.dump(d[k])) for k in sorted(d, key=lambda s: s.encode())]
    return o, ''


def payoff_json(ps):
    be, curve = JsonArr(), JsonArr()
    for b in ps.breakevens:
        be.raw(json_double(b))
    step = max(1, len(ps.curve) // 120)
    for x, y in ps.curve[::step]:
        curve.raw('[' + json_double(x) + ', ' + json_double(y) + ']')
    return (JsonObj().add('max_profit', float(ps.max_profit)).add('max_loss', float(ps.max_loss)).add('unbounded_profit', ps.unbounded_profit)
            .add('unbounded_loss', ps.unbounded_loss).add('breakevens', be).add('curve', curve))


def _greeks_obj(g):
    return JsonObj().add('delta', float(g.delta)).add('gamma', float(g.gamma)).add('theta', float(g.theta)).add('vega', float(g.vega))


def _get(s, req):
    p = req.path
    rate = s.cfg.rate
    if p in ('/api/account', '/api/pnl'):
        return _json(200, account_json(s.account()).dump())
    if p == '/api/clock':
        return _json(200, JsonObj().add('now', eastern_iso(s.now)).add('ts', s.now).add('live', bool(getattr(s.cfg, 'live', False))).dump())
    if p == '/api/positions':
        arr = JsonArr()
        for v in s.positions():
            arr.push(JsonObj().add('instrument', v.instrument).add('qty', v.qty).add('multiplier', v.multiplier).money('basis', v.basis)
                     .money('mark', v.mark.price).add('mark_source', v.mark.source).money('market_value', v.market_value)
                     .money('unrealized', v.unrealized))
        return _json(200, arr.dump())
    if p == '/api/orders':
        arr = JsonArr()
        for id in sorted(s.orders):
            o = s.orders[id]
            arr.push(JsonObj().add('order_id', o.id).add('symbol', 'COMBO' if o.combo() else o.contract.to_compact())
                     .add('intent', 'COMBO' if o.combo() else o.intent).add('type', o.type).add('qty', o.quantity)
                     .add('filled', o.filled).money('average_price', o.average_price()).add('tif', o.tif).add('state', o.state)
                     .add('reason', o.reason).add('tag', o.tag))
        return _json(200, arr.dump())
    if p == '/api/quote':
        occ, _ = parse_occ(req.param('symbol'))
        if occ is None:
            return _error(400, 'symbol must be an OCC option symbol')
        q = s.quote(occ)
        if q is None:
            return _error(404, 'no quote for ' + occ.to_compact())
        m = s.mark(occ)
        return _json(200, quote_json(q).money('mark', m.price).add('mark_source', m.source).dump())
    if p == '/api/chain':
        u = req.param('underlying')
        if not u:
            return _error(400, 'underlying is required')
        spot = s.spot(u)
        out = JsonObj().add('underlying', u)
        if spot is not None:
            out.money('spot', spot)
        else:
            out.null('spot')
        arr = JsonArr()
        for q in s.quotes_of(u):
            qj = quote_json(q)
            done = False
            if spot is not None and q.bid > 0 and q.ask > 0:
                c = default_contract(q.contract)
                t, k, sp = years_to_expiry(s.now, c), q.contract.strike_milli / 1000.0, spot / 10000.0
                iv = bsm_implied_vol((q.bid + q.ask) / 20000.0, BsmInputs(sp, k, t, rate, 0, 0, q.contract.right.value))
                if iv.status == IvStatus.OK:
                    g = bsm_greeks(BsmInputs(sp, k, t, rate, 0, iv.sigma, q.contract.right.value))
                    qj.add('iv', float(iv.sigma)).add('delta', float(g.delta))
                    done = True
            if not done:
                qj.null('iv').null('delta')
            arr.push(qj)
        return _json(200, out.add('contracts', arr).dump())
    if p == '/api/surface':
        u = req.param('underlying')
        spot = s.spot(u) if u else None
        if spot is None:
            return _error(404, 'no spot for ' + u)
        vs = build_surface(u, s.quotes_of(u), spot / 10000.0, s.now, rate)
        smiles = JsonArr()
        for sm in vs.smiles:
            pts = JsonArr()
            for pt in sm.points:
                pts.push(JsonObj().add('strike', float(pt.strike)).add('k', float(pt.k)).add('iv', float(pt.iv)).add('side', pt.right))
            smiles.push(JsonObj().add('expiry', date_text(sm.expiry)).add('t', float(sm.t)).add('forward', float(sm.forward)).add('points', pts))
        check = vs.calendar_check()
        return _json(200, JsonObj().add('underlying', u).add('spot', spot / 10000.0).add('smiles', smiles)
                     .add('calendar_check', check or 'ok').dump())
    if p == '/api/whatif':
        def lst(k, d):
            t = req.param(k)
            parts = (t or d).split(',')
            if parts and parts[-1] == '':
                parts.pop()
            return [atof(x) for x in parts[:64]]   # the grid stays small
        book, now = [], []
        for v in s.positions():
            mp, ms = ModelPosition(name=v.instrument, qty=float(v.qty)), MarketState(r=rate)
            if v.instrument.startswith('S:'):
                mp.stock = True
                ms.spot = v.mark.price / 10000.0
            else:
                occ, _ = parse_occ(v.instrument[2:])
                if occ is None:
                    continue
                c = default_contract(occ)
                sp = s.spot(c.underlying)
                if sp is None:
                    continue
                mp.right, mp.strike, mp.multiplier = occ.right.value, occ.strike_milli / 1000.0, float(c.multiplier)
                ms.spot, ms.t = sp / 10000.0, years_to_expiry(s.now, c)
                iv = bsm_implied_vol(v.mark.price / 10000.0, BsmInputs(ms.spot, mp.strike, ms.t, ms.r, 0, 0, occ.right.value))
                ms.vol = iv.sigma if iv.status == IvStatus.OK else s.cfg.model_vol
            book.append(mp)
            now.append(ms)
        grid = JsonArr()
        for r in what_if(book, now, lst('spot', '-10,-5,0,5,10'), lst('vol', '-5,0,5'), atof(req.param('days'))):
            grid.push(JsonObj().add('spot_pct', float(r.s.spot_pct)).add('vol_points', float(r.s.vol_points)).add('days', float(r.s.days))
                      .add('pnl', float(r.pnl)))
        return _json(200, JsonObj().add('positions', len(book)).add('grid', grid).dump())
    if p == '/api/greeks':
        arr = JsonArr()
        for mp, ms in s.model_book():
            o = JsonObj().add('instrument', mp.name).add('qty', float(mp.qty)).add('spot', float(ms.spot))
            if mp.stock:
                o.add('iv', 0.0).add('delta', float(mp.qty)).add('gamma', 0.0).add('theta', 0.0).add('vega', 0.0)
            else:
                g = bsm_greeks(BsmInputs(ms.spot, mp.strike, ms.t, ms.r, ms.q, ms.vol, mp.right))
                n = mp.qty * mp.multiplier
                o.add('iv', float(ms.vol)).add('delta', n * g.delta).add('gamma', n * g.gamma).add('theta', n * g.theta_per_day) \
                    .add('vega', n * g.vega_per_point)
            arr.push(o)
        return _json(200, JsonObj().add('positions', arr).add('total', _greeks_obj(s.greeks())).dump())
    if p == '/api/history':
        arr = JsonArr()
        for d in s.history:
            arr.push(JsonObj().add('date', d.date).money('equity', d.equity).money('cash', d.cash).money('realized', d.realized)
                     .money('unrealized', d.unrealized).money('fees', d.fees))
        return _json(200, arr.dump())
    if p == '/api/attribution':
        arr, total = JsonArr(), Attribution()
        for mp, ms in s.model_book():
            cs = s.close_states.get(mp.name)
            if cs is None:
                continue
            a = attribute(mp, cs[1], ms)
            total += a
            arr.push(JsonObj().add('instrument', mp.name).add('total', a.total).add('delta', a.delta).add('gamma', a.gamma)
                     .add('vega', a.vega).add('theta', a.theta).add('other', a.rho + a.vanna + a.volga).add('residual', a.residual))
        tj = (JsonObj().add('total', float(total.total)).add('delta', float(total.delta)).add('gamma', float(total.gamma))
              .add('vega', float(total.vega)).add('theta', float(total.theta)).add('other', float(total.rho + total.vanna + total.volga))
              .add('residual', float(total.residual)))
        return _json(200, JsonObj().add('since', s.history[-1].date if s.history else '').add('positions', arr).add('total', tj).dump())
    if p == '/api/activity':
        return _json(200, '[' + ', '.join(s.journal.recent) + ']')
    if p == '/api/payoff':
        book = s.model_book()
        horizon = Date(9999, 12, 31)
        for mp, _ in book:
            if not mp.stock:
                occ, _ = parse_occ(mp.name[2:])
                if occ is not None and occ.expiry < horizon:
                    horizon = occ.expiry
        legs, lo, hi = [], 1e300, 0.0
        views = s.positions()
        for mp, ms in book:
            l = PayoffLeg(stock=mp.stock, right=OptionRight(mp.right), strike=mp.strike, qty=mp.qty, multiplier=mp.multiplier,
                          iv=ms.vol, r=ms.r)
            for v in views:
                if v.instrument == mp.name and v.qty:
                    l.entry = v.basis / 10000.0 / (v.qty * mp.multiplier)
            if not l.stock:
                occ, _ = parse_occ(mp.name[2:])
                l.t_after = (days_from_civil(occ.expiry) - days_from_civil(horizon)) / 365.0 if occ is not None else 0
                lo, hi = min(lo, l.strike), max(hi, l.strike)
            lo, hi = min(lo, ms.spot), max(hi, ms.spot)
            legs.append(l)
        if not legs:
            return _json(200, JsonObj().add('positions', 0).dump())
        ps = summarize(legs, lo * 0.6, hi * 1.4, 300)
        return _json(200, payoff_json(ps).add('positions', len(legs)).add('horizon', '' if horizon.year == 9999 else date_text(horizon)).dump())
    return _error(404, 'unknown endpoint ' + p)


def api_handle(s, req, web_dir=''):
    """A field of the wrong type (an "intent" that is a number, a leg that is not an object) is the caller's bad
    request, never an end to the API (12/09/2026 release review: the error stopped the accept loop)."""
    try:
        return _route(s, req, web_dir)
    except (TypeError, ValueError, KeyError, AttributeError, IndexError, OverflowError):
        return _error(400, 'bad request')


def _route(s, req, web_dir):
    p = req.path
    if req.method == 'GET' and p.startswith('/api/'):
        with s.mutex:
            return _get(s, req)
    if req.method == 'POST' and p in ('/api/preview', '/api/replace', '/api/order', '/api/cancel'):
        j = njson.parse(req.body)
        if not isinstance(j, dict):
            return _error(400, 'body must be a JSON object')
        if p == '/api/replace':
            if not njson.is_int(j.get('order_id')):
                return _error(400, 'order_id is required')
            ok1, limit = _money_field(j, 'limit', 0)
            ok2, stop = _money_field(j, 'stop', 0) if ok1 else (True, 0)
            if not ok1 or not ok2:
                return _error(400, 'bad limit or stop')
            with s.mutex:
                id, why = s.replace_now(j['order_id'] & ((1 << 64) - 1), njson.value(j, 'qty', 0), limit, stop)
                o = s.order(id)
                r = JsonObj().add('order_id', id).add('state', o.state if o is not None else 'none').add('reason', why)
                return _json(200 if id and o is not None and o.state != OrderState.REJECTED else 422, r.dump())
        if p == '/api/cancel':
            if not njson.is_int(j.get('order_id')):
                return _error(400, 'order_id is required')
            with s.mutex:
                ok = s.cancel_now(j['order_id'] & ((1 << 64) - 1))
            return _json(200 if ok else 409, JsonObj().add('cancelled', ok).dump())
        o, bad = order_from_json(j)
        if o is None:
            return _error(400, bad)
        with s.mutex:
            if p == '/api/order':
                id = s.submit_now(o)
                ord_ = s.order(id)
                r = JsonObj().add('order_id', id).add('state', ord_.state if ord_ is not None else 'unknown') \
                    .add('reason', ord_.reason if ord_ is not None else '')
                if ord_ is not None:
                    r.add('filled', ord_.filled).money('average_price', ord_.average_price())
                return _json(422 if ord_ is not None and ord_.state == OrderState.REJECTED else 200, r.dump())
            pv = s.preview(o)
            legs = JsonArr()
            for l in pv.legs:
                legs.push(JsonObj().add('symbol', l.contract.to_compact()).add('intent', l.intent).add('qty', l.qty).money('price', l.price)
                          .money('bid', l.bid).money('ask', l.ask))
            r = (JsonObj().add('ok', pv.ok).add('reason', pv.reason).add('legs', legs).money('net', pv.net).money('fees', pv.fees)
                 .money('cash_change', pv.cash_change).money('buying_power_before', pv.bp_before).money('buying_power_after', pv.bp_after)
                 .money('requirement_before', pv.requirement_before).money('requirement_after', pv.requirement_after)
                 .add('greeks_before', _greeks_obj(pv.greeks_before)).add('greeks_after', _greeks_obj(pv.greeks_after))
                 .add('payoff', payoff_json(pv.payoff)))
            return _json(200, r.dump())
    if req.method == 'GET' and web_dir:
        rel = '/index.html' if p == '/' else p
        # Only a file inside the web folder: '//etc/passwd' made an absolute path that os.path.join took in place of
        # the folder (12/09/2026 release review), so a second slash, '..', a backslash or a NUL is refused
        if len(rel) < 2 or rel[0] != '/' or rel[1] == '/' or '..' in rel or '\\' in rel or '\0' in rel:
            return _error(400, 'bad path')
        f = os.path.join(web_dir, os.path.normpath(rel[1:]))
        if os.path.isabs(os.path.normpath(rel[1:])):
            return _error(400, 'bad path')
        if not os.path.isfile(f):
            return _error(404, 'not found')
        try:
            with open(f, 'rb') as fh:
                return HttpResponse(200, _content_type(f), fh.read())
        except OSError:
            return _error(404, 'not found')
    return _error(404, 'not found')


def _reason(status):
    return {200: 'OK', 404: 'Not Found', 400: 'Bad Request'}.get(status, 'Error')


def _loopback_name(h, port):
    h = h.lower()
    return any(h == n or h == '%s:%d' % (n, port) for n in ('127.0.0.1', 'localhost', '[::1]'))


def local_request_refusal(method, host, origin, content_type, port):
    """'' or why a request is refused: only this host's own programs drive the API (no cross-site POSTs or DNS
    rebinding): Host must name the loopback, a browser's Origin must be this server, a POST must be JSON."""
    if not _loopback_name(host, port):
        return 'Host must be the loopback'
    if origin:
        o = origin
        for scheme in ('http://', 'https://'):
            if o.startswith(scheme):
                o = o[len(scheme):]
        if o == origin or not _loopback_name(o, port):
            return 'cross-origin request'
    if method not in ('GET', 'HEAD') and not content_type.lower().startswith('application/json'):
        return 'Content-Type must be application/json'
    return ''


def serve_one(s, web_dir, c, port=0):
    c.settimeout(10)
    data = b''
    try:
        while b'\r\n\r\n' not in data and len(data) < 65536:
            chunk = c.recv(4096)
            if not chunk:
                return
            data += chunk
        he = data.find(b'\r\n\r\n')
        if he < 0:
            return
        head = data[:he].decode('latin-1').split('\n')
        rl = head[0].split()
        req = HttpRequest(rl[0] if rl else '', rl[1] if len(rl) > 1 else '')
        length = 0
        host = origin = ctype = ''
        for line in head[1:]:
            line = line.rstrip('\r')
            colon = line.find(':')
            if colon < 0:
                continue
            name, value = line[:colon].lower(), line[colon + 1:].strip(' \t')
            if name == 'content-length':
                m = re.match(r'\s*(\d+)', line[colon + 1:])
                length = int(m.group(1)) if m else 0
            elif name == 'host':
                host = value
            elif name == 'origin':
                origin = value
            elif name == 'content-type':
                ctype = value
        if length > 1024 * 1024:
            return
        refused = local_request_refusal(req.method, host, origin, ctype, port)
        if refused:
            b = ('{"error": "%s"}' % refused).encode()
            c.sendall(('HTTP/1.1 403 Forbidden\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n'
                       % len(b)).encode() + b)
            return
        body = data[he + 4:]
        while len(body) < length:
            chunk = c.recv(4096)
            if not chunk:
                return
            body += chunk
        req.body = body.decode('utf-8', 'surrogateescape')
        q = req.target.find('?')
        req.path = req.target if q < 0 else req.target[:q]
        req.query = '' if q < 0 else req.target[q + 1:]
        resp = api_handle(s, req, web_dir)
        head = ('HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n'
                % (resp.status, _reason(resp.status), resp.content_type, len(resp.body)))
        c.sendall(head.encode('latin-1') + resp.body)
    except (OSError, socket.timeout):
        pass
    finally:
        c.close()


class ApiServer:
    def __init__(self, s, web_dir=''):
        self.s, self.web_dir = s, web_dir
        self.port, self.error = 0, ''
        self._sock, self._thread, self._stopping = None, None, False

    def start(self, port, bind='127.0.0.1'):
        try:
            self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            self._sock.bind((bind, port))
            self._sock.listen(16)
        except OSError:
            self.error = 'cannot listen on %s:%d' % (bind, port)
            return -1
        self.port = self._sock.getsockname()[1]
        self._thread = threading.Thread(target=self._accept_loop, daemon=True)
        self._thread.start()
        return 0

    def _accept_loop(self):
        while not self._stopping:
            try:
                c, _ = self._sock.accept()
            except OSError:
                break
            if self._stopping:
                c.close()
                break
            serve_one(self.s, self.web_dir, c, self.port)

    def stop(self):
        if self._sock is None:
            return
        self._stopping = True
        try:
            socket.create_connection(('127.0.0.1', self.port), timeout=2).close()
        except OSError:
            pass
        self._thread.join()
        self._sock.close()
        self._sock = None


def http_local_request(port, method, target, body=''):
    """(status, body) of a request to the local API; (0, '') when it cannot connect."""
    try:
        c = socket.create_connection(('127.0.0.1', port), timeout=5)
    except OSError:
        return 0, ''
    b = body.encode()
    c.sendall(('%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n'
               % (method, target, len(b))).encode() + b)
    data = b''
    c.settimeout(10)
    try:
        while True:
            chunk = c.recv(4096)
            if not chunk:
                break
            data += chunk
    except OSError:
        pass
    c.close()
    he = data.find(b'\r\n\r\n')
    if not data.startswith(b'HTTP/1.1 ') or he < 0:
        return 0, ''
    return int(data[9:12]), data[he + 4:].decode('utf-8', 'replace')
