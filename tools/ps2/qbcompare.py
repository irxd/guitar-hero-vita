"""Compare QB files of PS2 qb.pak.ps2 vs 360 qb.pak.xen.
usage: qbcompare.py <ps2 qb.pak.ps2> <360 qb.pak.xen> [substr]"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ps2lib import Pak as PakPS2, load_qb_le, load_qb_be, qbkey
import pak as pak360
qle = load_qb_le(); qbe = load_qb_be(); names = qbe.default_table() if False else None
import qbkey as _q
names = _q.Names(); names.load_tsv(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'names_ps2.tsv'))

import qbscript
CUR = [None]
def scr(code):
    out = []
    try:
        for at, op, name, val in qbscript.tokens(code):
            if op in (0x4A, 0x4E):
                try: val = norm(CUR[0].Reader(val).struct(0))
                except Exception as ex: val = ('badstruct', bytes(val))
            elif isinstance(val, float): val = round(val, 4)
            elif isinstance(val, tuple): val = tuple(round(x, 4) if isinstance(x, float) else x for x in val)
            out.append((op, val))
    except Exception as ex:
        return ('tokfail', bytes(code))
    return out

def norm(v):
    if isinstance(v, list): return [norm(x) for x in v]
    if isinstance(v, tuple): return tuple(norm(x) for x in v)
    if hasattr(v, 'code'): return ('script', scr(v.code))
    for cls in ('Key', 'KeyPtr', 'StrPtr'):
        if type(v).__name__ == cls: return (cls, getattr(v, 'crc', None) or getattr(v, 'key', None) or repr(v))
    if isinstance(v, float): return round(v, 4)
    return v

ps2 = PakPS2.open(sys.argv[1]); x = pak360.Pak.open(sys.argv[2]); sub = sys.argv[3] if len(sys.argv) > 3 else ''
p2 = {}
for e in ps2.entries:
    if e.path and e.path.endswith('.qb.ps2'):
        p2[e.path.split(chr(92))[-1][:-4].lower()] = e
tot = same = 0; only360 = []
for e in x.entries:
    n = names.get(e.fullname); b = n.split(chr(92))[-1].lower()
    if sub and sub not in b: continue
    if b not in p2: only360.append(b); continue
    a, _ = qle.decode(ps2.data(p2[b]), None); c, _ = qbe.decode(x.data(e), None)
    CUR[0] = qle; da = {k: (t, norm(v)) for k, t, v in a}; CUR[0] = qbe; dc = {k: (t, norm(v)) for k, t, v in c}
    common = set(da) & set(dc); eq = sum(1 for k in common if da[k] == dc[k])
    eqns = sum(1 for k in common if da[k][0] == dc[k][0] and (da[k][1] == dc[k][1] or da[k][0] != 7))
    tot += 1; same += (eq == len(common) and len(da) == len(dc))
    print('%-34s ps2 %4d  360 %4d  common %4d  identical %4d  (non-script identical %4d)' % (b, len(da), len(dc), len(common), eq, eqns))
    if sub:
        for k in sorted(set(da) ^ set(dc), key=lambda k: names.get(k)):
            print('   only', 'ps2' if k in da else '360', names.get(k))
        for k in sorted(common, key=lambda k: names.get(k)):
            if da[k] != dc[k]: print('   differs', names.get(k), da[k][0])
print('files compared', tot, 'fully identical', same, 'only on 360', only360, 'only on ps2', sorted(set(p2) - {names.get(e.fullname).split(chr(92))[-1].lower() for e in x.entries}))
