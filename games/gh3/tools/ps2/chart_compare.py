"""Compare every song chart (.mid.qb) PS2 vs 360.
usage: chart_compare.py <ps2 datap dir> <360 extracted root> [song]"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ps2lib import Pak as PakPS2, load_qb_le, load_qb_be, qbkey
import pak as pak360, qbkey as _q
qle = load_qb_le(); qbe = load_qb_be()
names = _q.Names(); names.load_tsv(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'names_ps2.tsv'))
ps2root, xroot = sys.argv[1], sys.argv[2]; only = sys.argv[3] if len(sys.argv) > 3 else None
DIFFS = ['Easy', 'Medium', 'Hard', 'Expert']; PARTS = ['', '_rhythm', '_guitarcoop', '_rhythmcoop']

def norm(v):
    if isinstance(v, (list, tuple)): return tuple(norm(x) for x in v)
    if isinstance(v, float): return round(v, 4)
    if hasattr(v, 'code'): return ('script', len(v.code))
    return v

def mid_qb_ps2(song):
    p = os.path.join(ps2root, 'songs', song + '.pak.ps2')
    if not os.path.exists(p): return None, None
    pk = PakPS2.open(p)
    for e in pk.entries:
        if e.path and (song + '.mid.qb') in e.path.lower():
            return {k: (t, v) for k, t, v in qle.decode(pk.data(e), None)[0]}, hex(e.type)
    return None, None

def mid_qb_360(song):
    p = os.path.join(xroot, 'DATA', 'COMPRESSED', 'SONGS', song + '_song.pak.xen')
    if not os.path.exists(p): return None
    pk = pak360.Pak.open(p)
    k = qbkey('songs\\' + song + '.mid.qb')
    for e in pk.entries:
        if e.fullname == k:
            return {kk: (t, v) for kk, t, v in qbe.decode(pk.data(e), None)[0]}
    return None

ps2songs = sorted(f[:-8] for f in os.listdir(os.path.join(ps2root, 'songs')) if f.endswith('.pak.ps2') and not f.endswith(('_gfx.pak.ps2', '_sfx.pak.ps2')))
xsongs = sorted(f[:-len('_song.pak.xen')] for f in os.listdir(os.path.join(xroot, 'DATA', 'COMPRESSED', 'SONGS')) if f.endswith('_song.pak.xen'))
print('PS2 song paks', len(ps2songs), '360 song paks', len(xsongs))
print('only PS2', sorted(set(ps2songs) - set(xsongs)), 'only 360', sorted(set(xsongs) - set(ps2songs)))
tot_same = 0; summary = []
for s in sorted(set(ps2songs) & set(xsongs)):
    if only and s != only: continue
    a, typ = mid_qb_ps2(s); b = mid_qb_360(s)
    if a is None or b is None: summary.append((s, 'missing', a is None, b is None)); continue
    common = set(a) & set(b)
    same = [k for k in common if norm(a[k][1]) == norm(b[k][1])]
    diff = [names.get(k) for k in common if k not in same]
    notes_a = sum(len(a[qbkey(f'{s}_song{p}_{d}')][1][1]) // 3 for p in PARTS for d in DIFFS if qbkey(f'{s}_song{p}_{d}') in a)
    notes_b = sum(len(b[qbkey(f'{s}_song{p}_{d}')][1][1]) // 3 for p in PARTS for d in DIFFS if qbkey(f'{s}_song{p}_{d}') in b)
    ok = len(same) == len(common) == len(a) == len(b)
    tot_same += ok
    summary.append((s, len(a), len(b), len(same), notes_a, notes_b, diff[:6], [names.get(k) for k in set(a) ^ set(b)][:4]))
    if only:
        k = qbkey(f'{s}_song_Expert')
        print('expert notes PS2', len(a[k][1][1]) // 3, '360', len(b[k][1][1]) // 3, 'first 9 PS2', a[k][1][1][:9], '360', b[k][1][1][:9], 'pak entry type', typ)
for r in summary:
    if only or r[3] != r[1] or r[1] != r[2]: print(r)
print('songs fully identical', tot_same, 'of', len(summary))
print('total notes PS2 / 360:', sum(r[4] for r in summary if len(r) > 4), sum(r[5] for r in summary if len(r) > 5))
