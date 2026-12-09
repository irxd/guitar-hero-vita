import struct, sys, collections
BS = chr(92)

def parse_hed(path):
    """DATAP.HED: repeated {u32 sector_offset_in_WAD, u32 size, char name[] NUL, pad to 4}; ends with 0xFFFFFFFF."""
    d = open(path, 'rb').read(); p = 0; out = []
    while p + 4 <= len(d):
        off, = struct.unpack_from('<I', d, p)
        if off == 0xffffffff: break
        size, = struct.unpack_from('<I', d, p + 4)
        e = d.index(b'\0', p + 8); name = d[p + 8:e].decode('latin1')
        p = (e + 1 + 3) & ~3
        out.append((off, size, name))
    return out

def ext_of(n):
    b = n.split(BS)[-1].lower(); return '.'.join(b.split('.')[1:])

if __name__ == '__main__':
    es = parse_hed(sys.argv[1]); print('entries', len(es))
    ext = collections.Counter(); sz = collections.Counter(); top = collections.Counter()
    for o, s, n in es:
        x = ext_of(n); ext[x] += 1; sz[x] += s; top[n.split(BS)[1].lower()] += 1
    for k, v in ext.most_common(): print(f'{v:6} {sz[k]:12} {k}')
    print(top.most_common())
    es2 = sorted(es); last = max(o * 2048 + s for o, s, n in es); print('end', last)
    bad = sum(1 for i in range(len(es2) - 1) if es2[i][0] * 2048 + es2[i][1] > es2[i + 1][0] * 2048); print('overlaps', bad)
