"""Walk every .pak.ps2 under a dir: entry types, QB decode with LE qb.py. usage: pakcheck.py <datap dir>"""
import os, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ps2lib import Pak, load_qb_le, qbkey
qb = load_qb_le()
names = qb.default_table() if hasattr(qb, 'default_table') else None
root = sys.argv[1]
types_ = collections.Counter(); tsz = collections.Counter(); ext_of_type = {}
paks = 0; noend = 0; qbf = 0; qbbad = 0; secs = 0; scripts = 0; badlist = []; unnamed_paths = 0; flags = collections.Counter()
QBT = {qbkey(x) for x in ('.qb', '.mqb', '.sqb', '.nqb')}
for dp, _, fs in os.walk(root):
    for f in fs:
        if not f.endswith('.pak.ps2'): continue
        p = os.path.join(dp, f)
        try:
            pk = Pak.open(p)
        except Exception as ex:
            print('PAKFAIL', p, ex); continue
        paks += 1
        if not pk.ended: noend += 1
        for e in pk.entries:
            flags[e.flags] += 1
            if e.path:
                x = '.' + '.'.join(e.path.replace('/', '\\').split('\\')[-1].lower().split('.')[1:])
                ext_of_type.setdefault(e.type, x)
            types_[e.type] += 1; tsz[e.type] += e.size
            if e.type in QBT:
                qbf += 1
                try:
                    items, unused = qb.decode(pk.data(e), None)
                    secs += len(items); scripts += sum(1 for _, t, _ in items if t == qb.T_SCRIPT)
                    if unused: raise qb.QbError('%d unused' % len(unused))
                except Exception as ex:
                    qbbad += 1
                    if len(badlist) < 10: badlist.append((f, e.path, str(ex)[:80]))
print('paks', paks, 'without .last', noend)
print('flags', flags.most_common())
for t, c in types_.most_common():
    print('%6d %11d %08x %s' % (c, tsz[t], t, ext_of_type.get(t, names.get(t) if names else '?')))
print('qb files', qbf, 'sections', secs, 'scripts', scripts, 'bad', qbbad)
for b in badlist: print(' ', b)
