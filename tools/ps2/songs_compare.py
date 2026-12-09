"""Compare song list and career tiers PS2 vs 360. usage: songs_compare.py <ps2 qb.pak.ps2> <360 qb.pak.xen>"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ps2lib import Pak as PakPS2, load_qb_le, load_qb_be, qbkey
import pak as pak360, qbkey as _q
qle = load_qb_le(); qbe = load_qb_be()
names = _q.Names(); names.load_tsv(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'names_ps2.tsv'))
N = lambda k: names.get(k)

def globals_of(paths_items):
    g = {}
    for items in paths_items:
        for k, t, v in items: g[k] = v
    return g

ps2 = PakPS2.open(sys.argv[1]); x = pak360.Pak.open(sys.argv[2])
P = globals_of(qle.decode(ps2.data(e), None)[0] for e in ps2.entries if e.path and e.path.endswith('.qb.ps2'))
X = globals_of(qbe.decode(x.data(e), None)[0] for e in x.entries)

def keyv(v):
    return getattr(v, 'crc', None) or getattr(v, 'key', None) or getattr(v, 'k', None) or (v.__dict__ if hasattr(v, '__dict__') else v)

def kname(v):
    for a in ('crc', 'key', 'k', 'checksum', 'value'):
        if hasattr(v, a): return N(getattr(v, a))
    s = repr(v); return s

def song_list(G):
    v = G.get(qbkey('gh3_songlist'))
    return [kname(s) for s in v[1]] if v else None

def props(G):
    v = G.get(qbkey('permanent_songlist_props'))
    out = {}
    for name, t, s in v:
        d = {N(k): vv for k, tt, vv in s} if isinstance(s, list) else {}
        out[N(name)] = (d.get('title'), d.get('artist'))
    return out

for tag, G in (('PS2', P), ('360', X)):
    sl = song_list(G); pr = props(G)
    print(tag, 'gh3_songlist', len(sl) if sl else None, 'permanent_songlist_props', len(pr))
sp, sx = props(P), props(X)
print('props only PS2:', sorted(set(sp) - set(sx)))
print('props only 360:', sorted(set(sx) - set(sp)))
print('title/artist differ:', [(k, sp[k], sx[k]) for k in sorted(set(sp) & set(sx)) if sp[k] != sx[k]][:20])
lp, lx = song_list(P) or [], song_list(X) or []
print('gh3_songlist only PS2:', sorted(set(lp) - set(lx)), 'only 360:', sorted(set(lx) - set(lp)), 'same order:', lp == lx)

def tiers(G, name):
    v = G.get(qbkey(name))
    if v is None: return None
    out = []
    for k, t, s in v:
        if isinstance(s, list):
            d = {N(kk): vv for kk, tt, vv in s}
            if 'songs' in d:
                out.append((N(k), [kname(z) for z in d['songs'][1]]))
    return out
for t in ('GH3_Career_Songs', 'GH3_General_Songs', 'GH3_Bonus_Songs', 'GH3_GeneralP2_Songs', 'GH3_GeneralP2_Songs_Coop', 'GH3_Download_Songs'):
    a, b = tiers(P, t), tiers(X, t)
    print(t, 'identical' if a == b else 'DIFFER', 'tiers', len(a or []), len(b or []), 'songs', sum(len(s) for _, s in a or []), sum(len(s) for _, s in b or []))
    if a != b and a and b:
        for (ta, sa), (tb, sb) in zip(a, b):
            if sa != sb: print('  ', ta, 'PS2', sa, '\n  ', tb, '360', sb)
# characters
for nm in ('Secret_Characters', 'Bonus_Guitarists', 'guitarist_profiles', 'Guitarist_Profiles'):
    for tag, G in (('PS2', P), ('360', X)):
        v = G.get(qbkey(nm))
        if v is not None: print(tag, nm, type(v).__name__, len(v) if hasattr(v, '__len__') else '')
print('only-PS2 globals:', len(set(P) - set(X)), 'only-360 globals:', len(set(X) - set(P)))
print('--- characters')
for tag, G in (('PS2', P), ('360', X)):
    v = G.get(qbkey('Secret_Characters'))
    print(tag, [N(k) if not isinstance(s, list) else [ (N(kk), (N(vv) if isinstance(vv, int) else vv)) for kk, tt, vv in s if N(kk) in ('name', 'id', 'fullname', 'text', 'profile')] for k in [0] for s in v[1]][:20])
import re
for tag, G in (('PS2', P), ('360', X)):
    print(tag, 'globals with elroy/metalhead/bret/budvis/izzy:', sorted(N(k) for k in G if re.search('elroy|metalhead|bret|budvis|ripper|grim|lou|midori|god_of_rock|robot', N(k), re.I)))
print('only-PS2 sample:', sorted(N(k) for k in set(P) - set(X))[:80])
print('only-360:', sorted(N(k) for k in set(X) - set(P)))
