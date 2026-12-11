# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.api.http_api: a served replay answers the endpoints, takes orders and previews (the API parity gate
compares the raw HTTP responses with ooa_prod's on 40 scenarios; these pin the behaviour)."""
import io
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ooa.api.http_api import ApiServer, HttpRequest, api_handle, http_local_request, url_decode  # noqa: E402
from ooa.core import Date  # noqa: E402
from ooa.marketdata import SyntheticConfig, SyntheticSource, read_all  # noqa: E402
from ooa.trading import Session, SessionConfig  # noqa: E402
from ooa.trading.strategies import iron_condor, legs_text, parse_legs, vertical  # noqa: E402
from ooa.core.occ import parse_occ  # noqa: E402


def session():
    src = lambda: SyntheticSource(SyntheticConfig(seed=9, days=2, expiries=[Date(2026, 12, 18)], start=Date(2026, 12, 7)))  # noqa: E731
    s = Session(SessionConfig(account_type='margin'), io.StringIO(), read_all(src())[0].ts)
    s.run(src(), read_all(src())[0].ts + 3600 * 10 ** 9)
    return s


class ApiTest(unittest.TestCase):
    def test_handle(self):
        s = session()
        get = lambda t: api_handle(s, HttpRequest('GET', t, t.split('?')[0], t.split('?')[1] if '?' in t else ''))  # noqa: E731
        self.assertEqual(json.loads(get('/api/account').body)['account'], 'margin')
        chain = json.loads(get('/api/chain?underlying=SYN').body)
        self.assertTrue(chain['contracts'])
        self.assertEqual(get('/api/nope').status, 404)
        r = api_handle(s, HttpRequest('POST', '/api/order', '/api/order', '', json.dumps({'symbol': 'SYN261218C00100000', 'intent': 'BTO', 'qty': 1})))
        self.assertEqual(json.loads(r.body)['state'], 'filled')
        self.assertEqual(len(json.loads(get('/api/positions').body)), 1)
        self.assertEqual(json.loads(get('/api/payoff').body)['positions'], 1)
        pv = api_handle(s, HttpRequest('POST', '/api/preview', '/api/preview', '', json.dumps({'symbol': 'BAD'})))
        self.assertEqual((pv.status, json.loads(pv.body)['error']), (400, 'symbol must be an OCC option symbol'))
        self.assertEqual(url_decode('a%20b+c%zz'), 'a b c%zz')

    def test_server(self):
        s = session()
        api = ApiServer(s)
        self.assertEqual(api.start(0), 0)
        try:
            st, body = http_local_request(api.port, 'GET', '/api/clock')
            self.assertEqual(st, 200)
            self.assertFalse(json.loads(body)['live'])
            st, body = http_local_request(api.port, 'POST', '/api/cancel', '{"order_id": 99}')
            self.assertEqual((st, json.loads(body)), (409, {'cancelled': False}))
        finally:
            api.stop()

    def test_bad_requests_and_web_paths(self):
        """A wrong-typed field is a 400 and the API keeps serving; the web folder serves only its own files (12/09/2026
        release review, as ooa_prod's test_live api_bad_requests_and_web_paths)."""
        import shutil
        import tempfile
        web = tempfile.mkdtemp(prefix='ooa_test_web_')
        os.makedirs(os.path.join(web, 'sub'))
        with open(os.path.join(web, 'index.html'), 'w') as f:
            f.write('<html>ok</html>')
        with open(os.path.join(web, 'sub', 'a.js'), 'w') as f:
            f.write('var a;')
        s = session()
        api = ApiServer(s, web)
        self.assertEqual(api.start(0), 0)
        try:
            req = lambda m, t, b='': http_local_request(api.port, m, t, b)[0]  # noqa: E731
            self.assertEqual(req('POST', '/api/order', '{"intent": 5, "symbol": "SYN261218C00100000", "qty": 1}'), 400)
            self.assertEqual(req('POST', '/api/order', '{"legs": [5, 6], "qty": 1}'), 400)
            self.assertEqual(req('POST', '/api/replace', '{"order_id": 1, "qty": "two"}'), 400)
            self.assertEqual(req('GET', '/api/account'), 200)
            st, body = http_local_request(api.port, 'GET', '/')
            self.assertEqual(st, 200)
            self.assertIn('ok', body)
            self.assertEqual(req('GET', '/sub/a.js'), 200)
            st, body = http_local_request(api.port, 'GET', '//etc/passwd')
            self.assertEqual(st, 400)
            self.assertNotIn('root:', body)
            self.assertEqual(req('GET', '/../etc/passwd'), 400)
            self.assertEqual(req('GET', '/sub'), 404)
            self.assertEqual(req('GET', '/api/whatif?spot=' + '1' * 4000 + ',2'), 200)
        finally:
            api.stop()
            shutil.rmtree(web)

    def test_local_only(self):
        from ooa.api.http_api import local_request_refusal as refuse
        self.assertEqual(refuse('GET', '127.0.0.1', '', '', 8787), '')
        self.assertEqual(refuse('POST', 'localhost:8787', 'http://127.0.0.1:8787', 'application/json', 8787), '')
        self.assertEqual(refuse('GET', 'evil.example', '', '', 8787), 'Host must be the loopback')
        self.assertEqual(refuse('GET', '127.0.0.1', 'http://evil.example', '', 8787), 'cross-origin request')
        self.assertEqual(refuse('POST', '127.0.0.1', '', 'text/plain', 8787), 'Content-Type must be application/json')

    def test_strategies(self):
        a, b, c, d = (parse_occ('SYN261218%s%08d' % (r, k * 1000))[0] for r, k in (('P', 90), ('P', 95), ('C', 105), ('C', 110)))
        o = vertical(c, d, 2, 5000)
        self.assertEqual((o.intent, o.type, o.tag, o.quantity), ('COMBO', 'limit', 'vertical', 2))
        self.assertEqual(legs_text(iron_condor(a, b, c, d, 1).legs),
                         'BTO:SYN261218P00090000*1|STO:SYN261218P00095000*1|STO:SYN261218C00105000*1|BTO:SYN261218C00110000*1')
        legs, err = parse_legs('BTO:SYN261218C00105000*2|STO:SYN261218C00110000')
        self.assertEqual([(l.intent, l.ratio) for l in legs], [('BTO', 2), ('STO', 1)])
        self.assertEqual(parse_legs('XTO:SYN261218C00105000'), (None, 'bad leg intent'))


if __name__ == '__main__':
    unittest.main()
