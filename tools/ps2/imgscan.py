"""Tally .img.ps2 headers: GS TEX0 register at 0x30 (PSM, TW, TH, CPSM). usage: imgscan.py <datap dir>"""
import os, sys, struct, collections
PSM = {0: 'PSMCT32', 1: 'PSMCT24', 2: 'PSMCT16', 10: 'PSMCT16S', 19: 'PSMT8', 20: 'PSMT4', 27: 'PSMT8H', 36: 'PSMT4HL', 44: 'PSMT4HH'}
root = sys.argv[1]; c = collections.Counter(); sizes = collections.Counter(); ok = bad = 0; ver = collections.Counter(); exact = 0
for dp, _, fs in os.walk(root):
    for f in fs:
        if not f.endswith('.img.ps2'): continue
        d = open(os.path.join(dp, f), 'rb').read()
        ver[struct.unpack_from('<I', d, 0)[0]] += 1
        t0, = struct.unpack_from('<Q', d, 0x30)
        psm = (t0 >> 20) & 0x3f; tw = 1 << ((t0 >> 26) & 0xf); th = 1 << ((t0 >> 30) & 0xf); cpsm = (t0 >> 51) & 0xf
        # pixel data offset/size and clut offset/size candidates at 0x14..0x24
        poff, psz = struct.unpack_from('<II', d, 0x14 + 0) if False else (struct.unpack_from('<I', d, 0x14)[0], struct.unpack_from('<I', d, 0x1c)[0])
        coff, csz = struct.unpack_from('<I', d, 0x24)[0], struct.unpack_from('<I', d, 0x20)[0]
        bpp = {19: 8, 20: 4, 0: 32, 1: 24, 2: 16, 10: 16}.get(psm, 0)
        if bpp and tw * th * bpp // 8 <= psz: ok += 1
        else: bad += 1
        c[(PSM.get(psm, psm), PSM.get(cpsm, cpsm) if psm in (19, 20) else '-')] += 1
        sizes[(tw, th)] += 1
print('img.ps2 versions', ver.most_common())
print('formats (psm, clut psm):', c.most_common())
print('TEX0 size fits pixel-size field:', ok, 'not:', bad)
print('common sizes', sizes.most_common(8))
