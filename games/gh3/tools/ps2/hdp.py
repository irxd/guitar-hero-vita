import struct, sys, os, zlib, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hed import parse_hed, BS

def qbkey(s):
    return (zlib.crc32(s.lower().encode('latin1')) ^ 0xffffffff) & 0xffffffff

raw = sys.argv[1]
es = parse_hed(os.path.join(raw, 'DATAP.HED'))
byoff = {o: (s, n) for o, s, n in es}
keys = {}
for o, s, n in es:
    for v in (n, n.lstrip(BS), n.split(BS)[-1], n.lstrip(BS).replace(BS, '/')):
        keys[qbkey(v)] = v

d = open(os.path.join(raw, 'DATAPD.HDP'), 'rb').read()
print('PD header', struct.unpack_from('<4I', d, 0), len(d))
f = open(os.path.join(raw, 'DATAPF.HDP'), 'rb').read()
print('PF header', struct.unpack_from('<4I', f, 0), len(f))
# scan DATAPD for (hash, off, size) triples that match HED
hits = 0; names = 0; first = None
for p in range(0, len(d) - 12, 4):
    h, o, s = struct.unpack_from('<3I', d, p)
    if o in byoff and byoff[o][0] == s:
        hits += 1
        if first is None: first = p
        if h in keys: names += 1
print('PD triples matching HED', hits, 'hash named', names, 'first at', hex(first))
# what is before the first triple
print('PD pre-table words', struct.unpack_from('<%dI' % (min(first, 64) // 4), d, 0))
