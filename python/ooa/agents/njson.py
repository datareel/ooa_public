# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""JSON the way ooa_prod's C++ writes and reads it with nlohmann::json, so the agents' files (decisions, contexts,
policies, outcomes) come out byte for byte the same:

    dump(v)            compact: keys sorted, no spaces ('{"a":1,"b":[2.0]}')
    dump(v, 1)         pretty, indent 1 (nlohmann dump(1))
    parse(text)        the value, or DISCARDED (nlohmann's is_discarded) for text that is not JSON
    value(j, k, d)     nlohmann j.value(k, d): d when k is absent, else j[k] converted to d's type (a type mismatch
                       raises TypeError, where the C++ throws)
    cut(s, n)          std::string::substr(0, n) on UTF-8 bytes (a cut inside a character drops it)

Numbers: Python int = nlohmann integer, float = nlohmann double (printed shortest round trip, '1.0', '1e+16';
NaN and infinities print null). Keys sort by their bytes, as std::map does.
"""
import json
import math
import struct


class _Discarded:
    def __repr__(self):
        return 'DISCARDED'


DISCARDED = _Discarded()


def _reject_constant(s):
    raise ValueError(s)


def parse(text):
    try:
        return json.loads(text, parse_constant=_reject_constant)
    except (ValueError, RecursionError, TypeError):
        return DISCARDED


def is_discarded(v):
    return v is DISCARDED


def is_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


_M64 = (1 << 64) - 1
# nlohmann::detail::dtoa_impl's cached powers of ten (f, e, k)
_CACHED = [
    (0xAB70FE17C79AC6CA, -1060, -300), (0xFF77B1FCBEBCDC4F, -1034, -292), (0xBE5691EF416BD60C, -1007, -284),
    (0x8DD01FAD907FFC3C, -980, -276), (0xD3515C2831559A83, -954, -268), (0x9D71AC8FADA6C9B5, -927, -260),
    (0xEA9C227723EE8BCB, -901, -252), (0xAECC49914078536D, -874, -244), (0x823C12795DB6CE57, -847, -236),
    (0xC21094364DFB5637, -821, -228), (0x9096EA6F3848984F, -794, -220), (0xD77485CB25823AC7, -768, -212),
    (0xA086CFCD97BF97F4, -741, -204), (0xEF340A98172AACE5, -715, -196), (0xB23867FB2A35B28E, -688, -188),
    (0x84C8D4DFD2C63F3B, -661, -180), (0xC5DD44271AD3CDBA, -635, -172), (0x936B9FCEBB25C996, -608, -164),
    (0xDBAC6C247D62A584, -582, -156), (0xA3AB66580D5FDAF6, -555, -148), (0xF3E2F893DEC3F126, -529, -140),
    (0xB5B5ADA8AAFF80B8, -502, -132), (0x87625F056C7C4A8B, -475, -124), (0xC9BCFF6034C13053, -449, -116),
    (0x964E858C91BA2655, -422, -108), (0xDFF9772470297EBD, -396, -100), (0xA6DFBD9FB8E5B88F, -369, -92),
    (0xF8A95FCF88747D94, -343, -84), (0xB94470938FA89BCF, -316, -76), (0x8A08F0F8BF0F156B, -289, -68),
    (0xCDB02555653131B6, -263, -60), (0x993FE2C6D07B7FAC, -236, -52), (0xE45C10C42A2B3B06, -210, -44),
    (0xAA242499697392D3, -183, -36), (0xFD87B5F28300CA0E, -157, -28), (0xBCE5086492111AEB, -130, -20),
    (0x8CBCCC096F5088CC, -103, -12), (0xD1B71758E219652C, -77, -4), (0x9C40000000000000, -50, 4),
    (0xE8D4A51000000000, -24, 12), (0xAD78EBC5AC620000, 3, 20), (0x813F3978F8940984, 30, 28),
    (0xC097CE7BC90715B3, 56, 36), (0x8F7E32CE7BEA5C70, 83, 44), (0xD5D238A4ABE98068, 109, 52),
    (0x9F4F2726179A2245, 136, 60), (0xED63A231D4C4FB27, 162, 68), (0xB0DE65388CC8ADA8, 189, 76),
    (0x83C7088E1AAB65DB, 216, 84), (0xC45D1DF942711D9A, 242, 92), (0x924D692CA61BE758, 269, 100),
    (0xDA01EE641A708DEA, 295, 108), (0xA26DA3999AEF774A, 322, 116), (0xF209787BB47D6B85, 348, 124),
    (0xB454E4A179DD1877, 375, 132), (0x865B86925B9BC5C2, 402, 140), (0xC83553C5C8965D3D, 428, 148),
    (0x952AB45CFA97A0B3, 455, 156), (0xDE469FBD99A05FE3, 481, 164), (0xA59BC234DB398C25, 508, 172),
    (0xF6C69A72A3989F5C, 534, 180), (0xB7DCBF5354E9BECE, 561, 188), (0x88FCF317F22241E2, 588, 196),
    (0xCC20CE9BD35C78A5, 614, 204), (0x98165AF37B2153DF, 641, 212), (0xE2A0B5DC971F303A, 667, 220),
    (0xA8D9D1535CE3B396, 694, 228), (0xFB9B7CD9A4A7443C, 720, 236), (0xBB764C4CA7A44410, 747, 244),
    (0x8BAB8EEFB6409C1A, 774, 252), (0xD01FEF10A657842C, 800, 260), (0x9B10A4E5E9913129, 827, 268),
    (0xE7109BFBA19C0C9D, 853, 276), (0xAC2820D9623BF429, 880, 284), (0x80444B5E7AA7CF85, 907, 292),
    (0xBF21E44003ACDD2D, 933, 300), (0x8E679C2F5E44FF8F, 960, 308), (0xD433179D9C8CB841, 986, 316),
    (0x9E19DB92B4E31BA9, 1013, 324)]


def _mul(xf, xe, yf, ye):
    u_lo, u_hi, v_lo, v_hi = xf & 0xFFFFFFFF, xf >> 32, yf & 0xFFFFFFFF, yf >> 32
    p0, p1, p2, p3 = u_lo * v_lo, u_lo * v_hi, u_hi * v_lo, u_hi * v_hi
    q = (p0 >> 32) + (p1 & 0xFFFFFFFF) + (p2 & 0xFFFFFFFF) + (1 << 31)
    return (p3 + (p2 >> 32) + (p1 >> 32) + (q >> 32)) & _M64, xe + ye + 64


def _normalize(f, e):
    while not (f >> 63):
        f, e = f << 1, e - 1
    return f, e


def _cdiv_int(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def _grisu2(value):
    """nlohmann's grisu2: (digits, decimal_exponent) with value = digits * 10^exponent (not always the shortest)."""
    bits = struct.unpack('<Q', struct.pack('<d', value))[0]
    E, F = bits >> 52, bits & ((1 << 52) - 1)
    if E == 0:
        vf, ve = F, 1 - 1075
    else:
        vf, ve = F + (1 << 52), E - 1075
    lower_closer = F == 0 and E > 1
    mp_f, mp_e = _normalize(2 * vf + 1, ve - 1)
    mm_f, mm_e = (4 * vf - 1, ve - 2) if lower_closer else (2 * vf - 1, ve - 1)
    mm_f, mm_e = mm_f << (mm_e - mp_e), mp_e
    w_f, w_e = _normalize(vf, ve)
    f = -60 - mp_e - 1
    k = _cdiv_int(f * 78913, 1 << 18) + (1 if f > 0 else 0)
    cf, ce, ck = _CACHED[_cdiv_int(300 + k + 7, 8)]
    w = _mul(w_f, w_e, cf, ce)
    wm = _mul(mm_f, mm_e, cf, ce)
    wp = _mul(mp_f, mp_e, cf, ce)
    Mm_f, Mp_f, e = wm[0] + 1, wp[0] - 1, wp[1]
    dec = -ck
    delta, dist = (Mp_f - Mm_f) & _M64, (Mp_f - w[0]) & _M64
    sh = -e
    one_f = 1 << sh
    p1 = Mp_f >> sh
    p2 = Mp_f & (one_f - 1)
    buf = []

    def rnd(dist, delta, rest, ten_k):
        while rest < dist and delta - rest >= ten_k and (rest + ten_k < dist or dist - rest > rest + ten_k - dist):
            buf[-1] -= 1
            rest += ten_k
    n = len(str(p1)) if p1 else 1
    pow10 = 10 ** (n - 1)
    while n > 0:
        d, p1 = divmod(p1, pow10)
        buf.append(d)
        n -= 1
        rest = (p1 << sh) + p2
        if rest <= delta:
            dec += n
            rnd(dist, delta, rest, pow10 << sh)
            return ''.join(chr(48 + x) for x in buf), dec
        pow10 //= 10
    m = 0
    while True:
        p2 *= 10
        d, p2 = p2 >> sh, p2 & (one_f - 1)
        buf.append(d)
        m += 1
        delta, dist = (delta * 10) & _M64, (dist * 10) & _M64
        if p2 <= delta:
            break
    dec -= m
    rnd(dist, delta, p2, one_f)
    return ''.join(chr(48 + x) for x in buf), dec


def float_text(x):
    """nlohmann's double: its grisu2 digits, fixed notation for decimal exponents -4 < n <= 15, else d.ddde+XX;
    NaN and infinities: null."""
    if x != x or x in (math.inf, -math.inf):
        return 'null'
    neg = math.copysign(1.0, x) < 0
    if x == 0:
        return '-0.0' if neg else '0.0'
    digits, dec = _grisu2(abs(x))
    k = len(digits)
    n = k + dec
    if k <= n <= 15:
        out = digits + '0' * (n - k) + '.0'
    elif 0 < n <= 15:
        out = digits[:n] + '.' + digits[n:]
    elif -4 < n <= 0:
        out = '0.' + '0' * (-n) + digits
    else:
        e = n - 1
        m = digits[0] + ('.' + digits[1:] if k > 1 else '')
        out = m + 'e' + ('-' if e < 0 else '+') + ('%02d' % abs(e))
    return ('-' if neg else '') + out


_ESC = {'"': '\\"', '\\': '\\\\', '\b': '\\b', '\f': '\\f', '\n': '\\n', '\r': '\\r', '\t': '\\t'}


def _str(s):
    out = []
    for c in s:
        if c in _ESC:
            out.append(_ESC[c])
        elif ord(c) < 0x20:
            out.append('\\u%04x' % ord(c))
        else:
            out.append(c)
    return '"' + ''.join(out) + '"'


def _keys(d):
    return sorted(d, key=lambda k: k.encode('utf-8', 'surrogateescape'))


def dump(v, indent=-1, _level=0):
    if v is None:
        return 'null'
    if v is True:
        return 'true'
    if v is False:
        return 'false'
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return float_text(v)
    if isinstance(v, str):
        return _str(v)
    if isinstance(v, (list, tuple)):
        if not v:
            return '[]'
        if indent < 0:
            return '[' + ','.join(dump(x) for x in v) + ']'
        pad, inner = ' ' * (indent * _level), ' ' * (indent * (_level + 1))
        return '[\n' + ',\n'.join(inner + dump(x, indent, _level + 1) for x in v) + '\n' + pad + ']'
    if isinstance(v, dict):
        if not v:
            return '{}'
        if indent < 0:
            return '{' + ','.join(_str(k) + ':' + dump(v[k]) for k in _keys(v)) + '}'
        pad, inner = ' ' * (indent * _level), ' ' * (indent * (_level + 1))
        return '{\n' + ',\n'.join(inner + _str(k) + ': ' + dump(v[k], indent, _level + 1) for k in _keys(v)) + '\n' + pad + '}'
    raise TypeError('njson.dump: %r' % (v,))


def value(j, k, d):
    if not isinstance(j, dict):
        raise TypeError('cannot use value() with ' + type(j).__name__)
    if k not in j:
        return d
    v = j[k]
    if isinstance(d, bool):
        if isinstance(v, bool):
            return v
        raise TypeError('type must be boolean')
    if isinstance(d, int):
        if is_num(v):
            return int(v)
        raise TypeError('type must be number')
    if isinstance(d, float):
        if is_num(v):
            return float(v)
        raise TypeError('type must be number')
    if isinstance(d, str):
        if isinstance(v, str):
            return v
        raise TypeError('type must be string')
    return v


def cut(s, n):
    return s.encode('utf-8', 'surrogateescape')[:n].decode('utf-8', 'ignore')


def c_round(x):
    """C round(): halves away from zero."""
    return math.copysign(math.floor(abs(x) + 0.5), x) if x == x else x


def read_text(path):
    try:
        with open(path, encoding='utf-8', errors='surrogateescape') as f:
            return f.read()
    except OSError:
        return ''


def lines(path):
    """std::getline over a file: its lines without the newline ([] when it cannot be opened)."""
    t = read_text(path)
    if not t:
        return []
    out = t.split('\n')
    if out and out[-1] == '':
        out.pop()
    return out
