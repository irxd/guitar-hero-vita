"""Extract only 360 files whose path matches a regex. usage: x360_pick.py <iso> <out> <regex>"""
import os, re, sys, struct
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', 'upstream', 'gd-game-04', 'tools'))
import xdvdfs
iso, out, rx = sys.argv[1], sys.argv[2], re.compile(sys.argv[3], re.I)
with open(iso, 'rb') as f:
    base = xdvdfs.find_partition(f)
    f.seek(base + 32 * 2048 + 20); root, rs = struct.unpack('<II', f.read(8))
    ents = list(xdvdfs.walk(f, base, root, rs)); n = 0
    for p, s, sz, d in ents:
        if d or not rx.search(p): continue
        dst = os.path.join(out, *p.split('/')); os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.exists(dst) and os.path.getsize(dst) == sz: n += 1; continue
        f.seek(base + s * 2048); open(dst, 'wb').write(f.read(sz)); n += 1
    print('extracted', n)
