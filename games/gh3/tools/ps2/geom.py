"""GH3 PS2 scene geometry (.geom / .mdl): the node tree and its VIF vertex packets.

File: u32 0x10, 0x10, 0, 0, then (offsets below count from 0x10) u32 at 0: the root node's offset.
Node, 0x50 bytes: f32 centre[3], radius, half extents[3]; u32 flags (bit 0 active, 1 leaf, 2 has children);
  0x20 child offset (leaf: its DMA packet), 0x24 leaf: word, 0x28 next sibling, 0x2C texture group,
  0x30 name key, 0x38 ?, 0x3C colour, 0x48 f32, 0x4C ?. None = 0xFFFFFFFF.
usage: geom.py <file.geom>...   (summary per file)
"""
import struct, sys, collections
NONE = 0xFFFFFFFF


class Node:
    pass


def nodes(d):
    """[(depth, Node)] of a file's tree."""
    root, = struct.unpack_from('<I', d, 0x10)
    out = []

    def walk(off, depth):
        while off != NONE:
            p = off + 0x10
            n = Node(); n.off = p
            f = struct.unpack_from('<7f', d, p); n.centre, n.radius, n.half = f[:3], f[3], f[4:]
            (n.flags, n.child, n.w24, n.next, n.group, n.key, n.w34, n.w38, n.colour, n.w40, n.w44, n.w48, n.w4c) = struct.unpack_from('<13I', d, p + 0x1C)
            n.leaf = bool(n.flags & 2); out.append((depth, n))
            if not n.leaf and n.child != NONE: walk(n.child, depth + 1)
            off = n.next
    walk(root, 0)
    return out


SZ = {0x6c: 16, 0x68: 12, 0x64: 8, 0x60: 4, 0x6d: 8, 0x69: 6, 0x65: 4, 0x61: 2, 0x6e: 4, 0x6a: 3, 0x66: 2, 0x62: 1}


def vif(d, p):
    """The VIF codes of the packet at file offset p: (cmd, num, imm, offset of its data)."""
    qwc, = struct.unpack_from('<H', d, p); end = p + 16 + qwc * 16; p += 8; out = []
    while p < end:
        w, = struct.unpack_from('<I', d, p); p += 4
        cmd, num, imm = w >> 24 & 0x7f, w >> 16 & 0xff, w & 0xffff
        if cmd >= 0x60:
            base = cmd & 0x6f; n = num or 256
            out.append((cmd, n, imm, p)); p += (SZ[base] * n + 3) & ~3
        else:
            out.append((cmd, num, imm, p))
            if cmd == 0x20: p += 4
            elif cmd in (0x30, 0x31): p += 16
            elif cmd in (0x50, 0x51): raise ValueError('DIRECT')
    return out, p - end


if __name__ == '__main__':
    for path in sys.argv[1:]:
        d = open(path, 'rb').read(); ns = nodes(d); leaves = [n for _, n in ns if n.leaf]
        print(path, len(d), 'nodes', len(ns), 'leaves', len(leaves), 'depth', max(x for x, _ in ns))
        seqs = collections.Counter(); ratio = collections.Counter(); tags = collections.Counter(); over = collections.Counter()
        for n in leaves:
            try: v, ov = vif(d, n.child + 0x10)
            except Exception as ex: print('  bad', hex(n.off), hex(n.child), ex); continue
            over[ov] += 1
            s = ' '.join('%02x%s' % (c, '/%x' % (imm) if c < 0x60 else '@%x' % (imm & 0x3ff)) for c, num, imm, o in v if c)
            seqs[(hex(n.flags), s[:150])] += 1
        print('  over', over)
        for k, c in seqs.most_common(25): print('  ', c, k)
