import zlib,sys,os,itertools
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import iso
def qk(s): return (zlib.crc32(s.lower().encode())^0xFFFFFFFF)&0xFFFFFFFF
def crc(s): return zlib.crc32(s.lower().encode())&0xFFFFFFFF
def crcu(s): return zlib.crc32(s.encode())&0xFFFFFFFF
targets={}
for p in iso.files:
    if p.endswith(('.IMF','.ISF','.MSV')) and p.startswith('MUSIC'):
        targets.setdefault(int(p.rsplit('/',1)[1][:8],16),[]).append(p)
# internal names (full) from headers
names=set(l.strip() for l in open('names360.txt'))
import struct
for p in iso.files:
    if p.startswith('MUSIC') and p.endswith(('.IMF','.ISF','.MSV')):
        n=iso.read(p,0x20,16).split(b'\0')[0].decode(); names.add(n)
        names.add(n.split('_')[0])
cands=set()
for n in names:
    for suf in ['','_guitar','_song','_rhythm','_preview','_coop','.imf','.isf','.msv']:
        B=chr(92)
        for pre in ['','music'+B,'music/',B+'music'+B]:
            cands.add(pre+n+suf)
hits={}
for c in cands:
    for f,fn in (('qk',qk),('crc',crc),('crcu',crcu)):
        h=fn(c)
        if h in targets: hits.setdefault(h,set()).add((f,c))
print(len(targets),'targets',len(hits),'hit')
for h,v in sorted(hits.items())[:30]: print('%08X'%h, targets[h][0], sorted(v)[:4])
with open('hashmap.tsv','w') as o:
    for h,ps in sorted(targets.items()):
        v=sorted(c for f,c in hits.get(h,[]) if f=='qk')
        for p in ps: o.write('%08X\t%s\t%s\n'%(h,p,v[0] if v else '?'))
print('unresolved',[(('%08X'%h),targets[h],iso.read(targets[h][0],0x20,16)) for h in targets if h not in hits])
print('non-qk hits',[(h,v) for h,v in hits.items() if any(f!='qk' for f,c in v)])
