# Lists an ISO9660 image: size, LBA and path of every file (tab-separated). Usage: isolist.py <iso> [file-to-print]
import struct, sys
iso = open(sys.argv[1], 'rb')
def rd(lba, n): iso.seek(lba * 2048); return iso.read(n)
pvd = rd(16, 2048); root = pvd[156:190]
out = []
def walk(lba, size, path):
    data = rd(lba, size); i = 0
    while i < len(data):
        l = data[i]
        if l == 0: i = (i // 2048 + 1) * 2048; continue
        rec = data[i:i+l]; elba = struct.unpack_from('<I', rec, 2)[0]; esz = struct.unpack_from('<I', rec, 10)[0]
        flags = rec[25]; nl = rec[32]; name = rec[33:33+nl]
        i += l
        if name in (b'\x00', b'\x01'): continue
        name = name.decode('latin-1').split(';')[0]
        full = f'{path}/{name}' if path else name
        if flags & 2: walk(elba, esz, full)
        else: out.append((full, elba, esz))
walk(struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0], '')
if len(sys.argv) > 2:
    for p, lba, sz in out:
        if p.upper() == sys.argv[2].upper(): sys.stdout.write(rd(lba, sz).decode('latin-1'))
else:
    for p, lba, sz in sorted(out): print(f'{sz}\t{lba}\t{p}')
