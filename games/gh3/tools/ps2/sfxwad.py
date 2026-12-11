"""Walk SOUNDS/SFX.WAD (concatenated VAGp files). usage: sfxwad.py <SFX.WAD> [out_dir to split .vag files]"""
import sys, struct, collections, os
d = open(sys.argv[1], 'rb').read(); out = sys.argv[2] if len(sys.argv) > 2 else None
pos = [i for i in range(0, len(d), 16) if d[i:i + 4] == b'VAGp']
rates = collections.Counter(); gaps = collections.Counter(); tot = 0; ch = collections.Counter(); names = []
for n, i in enumerate(pos):
    ver, _, size, rate = struct.unpack_from('>IIII', d, i + 4)
    name = d[i + 0x20:i + 0x30].split(b'\0')[0].decode('latin1')
    rates[rate] += 1; tot += size; names.append((i, size, rate, name))
    ch[d[i + 0x1e]] += 1
    nxt = pos[n + 1] if n + 1 < len(pos) else len(d)
    gaps[(nxt - (i + 0x30 + size)) // 16 * 16 if nxt - (i + 0x30 + size) < 4096 else 'big'] += 1
    if out:
        os.makedirs(out, exist_ok=True)
        open(os.path.join(out, '%04d_%s.vag' % (n, name or 'noname')), 'wb').write(d[i:i + 0x30 + size])
print('VAGp count', len(pos), 'first offsets', pos[:3], 'total data', tot, 'file', len(d))
print('rates', rates.most_common()); print('byte 0x1e (channels?)', ch.most_common(4))
print('gap after data (bytes):', gaps.most_common(6))
print('aligned to 2048:', sum(1 for i in pos if i % 2048 == 0), 'names sample', [x[3] for x in names[:8]])
print('dup names', len(names) - len({x[3] for x in names}))
