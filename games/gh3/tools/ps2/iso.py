"""Reads files from the GH3 PS2 disc image (ISO9660) by path.

The image is $GH3_PS2_ISO, else original_isos/gh3/Guitar Hero III - Legends of Rock (USA).iso in the repo.
Used by msv.py, pss.py, survey_hdr.py and hashtry.py.
"""
import os
import struct
import sys

ISO = os.environ.get('GH3_PS2_ISO') or os.path.join(
    os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', 'original_isos', 'gh3', 'Guitar Hero III - Legends of Rock (USA).iso')
_f = open(ISO, 'rb')


def _rd(lba, n):
    _f.seek(lba * 2048)
    return _f.read(n)


def _walk(lba, size, path, out):
    data = _rd(lba, size)
    i = 0
    while i < len(data):
        n = data[i]
        if n == 0:
            i = (i // 2048 + 1) * 2048
            continue
        rec = data[i:i + n]
        i += n
        elba, esz = struct.unpack_from('<I', rec, 2)[0], struct.unpack_from('<I', rec, 10)[0]
        name = rec[33:33 + rec[32]]
        if name in (b'\x00', b'\x01'):
            continue
        name = name.decode('latin-1').split(';')[0]
        full = f'{path}/{name}' if path else name
        if rec[25] & 2:
            _walk(elba, esz, full, out)
        else:
            out[full] = (esz, elba)


files = {}  # path -> (size, lba)
_root = _rd(16, 2048)[156:190]
_walk(struct.unpack_from('<I', _root, 2)[0], struct.unpack_from('<I', _root, 10)[0], '', files)


def read(path, off=0, n=None):
    sz, lba = files[path]
    if n is None:
        n = sz - off
    _f.seek(lba * 2048 + off)
    return _f.read(min(n, sz - off))


def hexd(b, w=16):
    for i in range(0, len(b), w):
        c = b[i:i + w]
        print('%06x ' % i + ' '.join('%02x' % x for x in c).ljust(w * 3) + ' ' +
              ''.join(chr(x) if 32 <= x < 127 else '.' for x in c))
