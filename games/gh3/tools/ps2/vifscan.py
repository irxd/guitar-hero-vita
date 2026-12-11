import sys, struct, collections, os
for p in sys.argv[1:]:
    d = open(p, 'rb').read(); c = collections.Counter()
    for i in range(0, len(d) - 4, 4):
        w, = struct.unpack_from('<I', d, i); cmd = w >> 24
        if w == 0x01000101: c['STCYCL 1,1'] += 1
        elif w == 0x01000404 or w == 0x01000103: c['STCYCL other'] += 1
        elif cmd & 0x60 == 0x60 and (cmd & 0x0f) in (0x0c, 0x0d, 0x0e, 0x08, 0x09, 0x0a, 0x05) and ((w >> 16) & 0xff) and (w & 0x3ff) < 0x400 and (w >> 14) & 3 == 0: c['UNPACK-ish %02x' % cmd] += 1
        elif w == 0x14000000 or w == 0x15000000 or w == 0x17000000: c['MSCAL/MSCNT'] += 1
        elif (w & 0x70000000) == 0x10000000 and (w & 0xffff) < 0x400 and ((w >> 16) & 0xff) == 0 and (w >> 28) in (1, 3, 6, 7): c['DMAtag-ish'] += 1
    print(os.path.basename(p), len(d), c.most_common(6))
