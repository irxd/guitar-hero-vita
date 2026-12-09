import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ps2lib import Pak, load_qb_le, qbkey
import qbscript
q = load_qb_le(); n = bad = st = stbad = 0
QBT = {qbkey(x) for x in ('.qb', '.mqb', '.sqb', '.nqb')}
for dp, _, fs in os.walk(sys.argv[1]):
    for f in fs:
        if not f.endswith('.pak.ps2'): continue
        pk = Pak.open(os.path.join(dp, f))
        for e in pk.entries:
            if e.type not in QBT: continue
            for k, t, v in q.decode(pk.data(e), None)[0]:
                if t != q.T_SCRIPT: continue
                n += 1
                try:
                    for at, op, name, val in qbscript.tokens(v.code):
                        if op in (0x4A, 0x4E):
                            st += 1
                            try: q.Reader(val).struct(0)
                            except Exception: stbad += 1
                except Exception as ex:
                    bad += 1
                    if bad <= 5: print(f, e.path, str(ex)[:90])
print('scripts', n, 'token failures', bad, 'inline structs', st, 'inline struct failures (LE reader)', stbad)
