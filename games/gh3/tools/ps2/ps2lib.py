"""PS2 helpers: little-endian .pak.ps2 reader and an LE build of upstream qb.py (source patched in memory)."""
import os, sys, struct, types, zlib

UP = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', 'upstream', 'gd-game-04', 'tools')
sys.path.insert(0, UP)
import qbkey as _qbkey  # noqa
qbkey = _qbkey.qbkey

KEY_LAST = qbkey('.last'); KEY_LAST2 = qbkey('last')

# PS2 bytecode: opcode 0x4C (the 360's wide string) is "!=" with no operand. With that rule all
# 6,341 PS2 scripts tokenize; 28 of its 48 uses sit where the 360 script has 0x4D (docs/ps2-survey.md).
import qbscript as _qbscript  # noqa
_qbscript.OPS[0x4C] = ('!=', None)


class Entry:
    pass


class Pak:
    """Entry = 32 bytes little-endian (same 8 fields as 360) ; if flags & 0x20 a 160-byte path string follows.
    Offset is relative to the entry start; data may continue into a .pab.ps2."""
    def __init__(self, header, data, path=''):
        self.path = path; self.buf = data; self.entries = []; self.ended = False
        pos = 0; i = 0
        while pos + 32 <= len(header):
            v = struct.unpack_from('<8I', header, pos)
            e = Entry(); e.index, e.pos = i, pos
            (e.type, e.offset, e.size, e.pakname, e.fullname, e.name, e.parent, e.flags) = v
            step = 32; e.path = None
            if e.flags & 0x20:
                s = header[pos + 32:pos + 192]; e.path = s.split(b'\0')[0].decode('latin1'); step = 192
            if e.type in (KEY_LAST, KEY_LAST2):
                self.ended = True; self.last = e; break
            self.entries.append(e); pos += step; i += 1

    @staticmethod
    def open(path):
        h = open(path, 'rb').read(); d = h
        if path.endswith('.pak.ps2'):
            pab = path[:-8] + '.pab.ps2'
            if os.path.exists(pab): d = h + open(pab, 'rb').read()
        return Pak(h, d, path)

    def data(self, e):
        a = e.pos + e.offset; return self.buf[a:a + e.size]


def load_qb_le():
    src = open(os.path.join(UP, 'qb.py'), encoding='utf-8').read()
    src = src.replace('">I"', '"<I"').replace('">f"', '"<f"').replace('">i"', '"<i"').replace('utf-16-be', 'utf-16-le')
    # PS2 QB: keys / values / offsets are LE, but type / header words keep the 360 byte order
    # (section 00 04 TT 00 instead of 00 20 TT 00). Read those words big-endian.
    src = src.replace('    def f32(self, o):',
        '    def u32h(self, o):\n        self.u32(o)\n        return struct.unpack_from(">I", self.d, o)[0]\n\n    def f32(self, o):', 1)
    for a, b in [('t = r.u32(o)', 't = r.u32h(o)'), ('hdr = self.u32(v)', 'hdr = self.u32h(v)'),
                 ('hdr = self.u32(o)', 'hdr = self.u32h(o)'), ('t = self.u32(nxt)', 't = self.u32h(nxt)'),
                 ('(t >> 16) & 0xFF != 0x20', '(t >> 16) & 0xFF not in (0x20, 0x04)'),
                 # struct item type byte: 360 = 0x80|type, PS2 = (type<<1)|1
                 ('if t & 0xFF00FFFF or not t & 0x00800000:', 'if t & 0xFF00FFFF or not t & 0x00010000:'),
                 ('tt = (t >> 16) & 0x7F', 'tt = (t >> 17) & 0x7F')]:
        assert a in src, a
        src = src.replace(a, b)
    m = types.ModuleType('qb_le'); m.__file__ = os.path.join(UP, 'qb.py')
    exec(compile(src, 'qb_le', 'exec'), m.__dict__)
    return m

def load_qb_be():
    import qb; return qb
