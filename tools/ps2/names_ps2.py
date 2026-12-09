"""Build a QB key -> name table from the PS2 data (dbg.pak.ps2 lines '0x%08x name', HED paths, pak entry paths).
usage: names_ps2.py <datap dir> <out.tsv>"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ps2lib import Pak, qbkey
root, out = sys.argv[1], sys.argv[2]
by = {}
def add(n):
    if n: by.setdefault(qbkey(n), n)
for e in ('qb', 'img', 'tex', 'scn', 'col', 'ska', 'ske', 'pak', 'pab', 'mqb', 'nqb', 'sqb', 'dbg', 'last', 'skin', 'mdl',
          'geom', 'pimg', 'stex', 'shd', 'pfx', 'fam', 'rag', 'cif', 'nav', 'clt', 'note', 'perm', 'fx', 'rnb', 'tvx', 'cam'):
    add('.' + e)
for dp, _, fs in os.walk(root):
    for f in fs:
        rel = os.path.relpath(os.path.join(dp, f), root).replace('/', chr(92))
        for v in (rel, rel.rsplit('.', 1)[0]):
            add(v); add('data' + chr(92) + v)
        b = f
        while '.' in b:
            add(b); b = b.rsplit('.', 1)[0]
        add(b)
        if f.endswith('.pak.ps2'):
            try: pk = Pak.open(os.path.join(dp, f))
            except Exception: continue
            for e in pk.entries:
                if e.path:
                    pth = e.path.replace('/', chr(92))
                    for v in (pth, pth[:-4] if pth.endswith('.ps2') else pth, 's' + pth, 's' + pth[:-4]):
                        add(v)
                if f.startswith('dbg') and not e.path or (e.path and e.path.endswith('.dbg')) or f == 'dbg.pak.ps2':
                    for line in pk.data(e).decode('latin-1', 'replace').splitlines():
                        p = line.strip().split(None, 1)
                        if len(p) == 2 and p[0].lower().startswith('0x'):
                            try: by.setdefault(int(p[0], 16), p[1].strip())
                            except ValueError: pass
with open(out, 'w', encoding='latin-1') as f:
    for k in sorted(by): f.write('%08x\t%s\n' % (k, by[k]))
print('names', len(by))
