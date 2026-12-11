"""Extract GH3 PS2 DATAP.WAD using DATAP.HED.

usage: python -I extract_wad.py <iso> <out_dir> [hed_copy]
HED entry: u32 WAD sector (2048 B), u32 size, NUL-terminated path ('\\pak\\x.pak.ps2'), padded to 4; 0xFFFFFFFF ends.
DATAP.WAD is read straight out of the ISO (LBA 1898304).
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hed import parse_hed, BS

ISO_LBA = {'DATAP.HED': (2106005, 414176), 'DATAP.WAD': (1898304, 425371648)}

def main():
    iso, out = sys.argv[1], sys.argv[2]
    f = open(iso, 'rb')
    lba, size = ISO_LBA['DATAP.HED']
    f.seek(lba * 2048); hed = f.read(size)
    tmp = os.path.join(out, '_DATAP.HED'); os.makedirs(out, exist_ok=True)
    open(tmp, 'wb').write(hed)
    es = parse_hed(tmp)
    wad0 = ISO_LBA['DATAP.WAD'][0] * 2048
    for off, sz, name in es:
        rel = name.strip(BS).replace(BS, os.sep)
        dst = os.path.join(out, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        f.seek(wad0 + off * 2048)
        open(dst, 'wb').write(f.read(sz))
    print('extracted', len(es))

if __name__ == '__main__':
    main()
