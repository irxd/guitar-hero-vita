// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "data/ps2_geom.h"

#include <cstring>
#include <stdexcept>
#include <string>

namespace ps2geom {
namespace {

constexpr uint32_t kNone = 0xFFFFFFFFu;
constexpr uint32_t kBase = 0x10;  // the file's offsets count from here
constexpr uint32_t kNodeBytes = 0x50;
constexpr uint32_t kLeaf = 2;      // node flag
constexpr float kPosScale = 1.0f / 4096, kUvScale = 1.0f / 4096;

struct View {
    const uint8_t* d;
    size_t size;
    void check(size_t o, size_t n) const {
        if (o > size || n > size - o) throw std::runtime_error("geom: read past the end at " + std::to_string(o));
    }
    uint32_t u32(size_t o) const {
        check(o, 4);
        return uint32_t(d[o]) | uint32_t(d[o + 1]) << 8 | uint32_t(d[o + 2]) << 16 | uint32_t(d[o + 3]) << 24;
    }
    uint64_t u64(size_t o) const { return u32(o) | uint64_t(u32(o + 4)) << 32; }
    uint16_t u16(size_t o) const {
        check(o, 2);
        return uint16_t(d[o] | d[o + 1] << 8);
    }
    float f32(size_t o) const {
        const uint32_t u = u32(o);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
};

// Bytes of one element of an UNPACK (vn components of vl bits); 0: not a form used here.
uint32_t unpackBytes(uint32_t cmd) {
    const uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3;
    return vl == 3 ? 2 : (vn + 1) * (vl == 0 ? 4 : vl == 1 ? 2 : 1);
}

// One leaf's DMA packet: any number of batches, each
//   V4-32 x1 GIF tag, V3-32 xN GS registers (data low, data high, address),
//   V4-32 x1 GIF tag, V2-32 UVs, [V3-16 normals,] V3-8 / V4-8 colours, V4-16 / V4-32 positions, MSCAL.
void readPacket(const View& v, size_t at, const Mesh& proto, Geom& out) {
    const uint32_t qwc = v.u16(at);
    v.check(at, 16 + size_t(qwc) * 16);
    const size_t end = at + 16 + size_t(qwc) * 16;
    size_t p = at + 8;
    Mesh m = proto;
    size_t uv = 0, col = 0, pos = 0;
    uint32_t uvN = 0, colN = 0, posN = 0, colBytes = 0;
    bool wide = false, odd = false;
    bool hasTex = false;  // the registers stay from one batch to the next
    auto reset = [&] {
        uv = col = pos = 0, uvN = colN = posN = 0;
        odd = false;
    };
    while (p + 4 <= end) {
        const uint32_t w = v.u32(p);
        p += 4;
        const uint32_t cmd = (w >> 24) & 0x7F, num = ((w >> 16) & 0xFF) ? ((w >> 16) & 0xFF) : 256;
        if (cmd >= 0x60) {
            const uint32_t form = cmd & 0x6F, eb = unpackBytes(form);
            const size_t bytes = (size_t(eb) * num + 3) & ~size_t(3);
            v.check(p, bytes);
            if (cmd & 0x10) {  // masked writes: a sprite's UVs (the VU makes its corners)
                odd = true;
                if (form == 0x64) uv = p, uvN = num;
            }
            else if (form == 0x68) {
                for (uint32_t i = 0; i < num; ++i) {
                    const uint64_t data = v.u64(p + 12 * i);
                    switch (v.u32(p + 12 * i + 8)) {
                    case 0x06: m.tex0 = data, hasTex = true; break;
                    case 0x08: m.clamp = data; break;
                    case 0x42: m.alpha = data; break;
                    case 0x47: m.test = data; break;
                    default: break;
                    }
                }
            } else if (form == 0x64) uv = p, uvN = num;
            else if (form == 0x6A || form == 0x6E) col = p, colN = num, colBytes = eb;
            else if (form == 0x6D || (form == 0x6C && num > 1)) pos = p, posN = num, wide = form == 0x6C;
            p += bytes;
            continue;
        }
        if (cmd == 0x20) p += 4;                        // STMASK
        else if (cmd == 0x30 || cmd == 0x31) p += 16;   // STROW / STCOL
        else if (cmd == 0x14 || cmd == 0x15 || cmd == 0x17) {  // MSCAL / MSCALF / MSCNT: the batch is whole
            if (odd && uvN == 4 && colN == 4 && colBytes == 4 && posN == 4 && wide) {
                Sprite sp{};
                sp.mesh = m;
                sp.mesh.textured = hasTex;
                for (size_t k = 0; k < 3; ++k) sp.centre[k] = v.f32(pos + 4 * k);
                for (size_t k = 0; k < 2; ++k) sp.half[k] = v.f32(pos + 16 + 4 * k);
                for (size_t i = 0; i < 4; ++i) {
                    for (size_t k = 0; k < 2; ++k) sp.uv[i][k] = v.f32(uv + 8 * i + 4 * k);
                    for (size_t k = 0; k < 4; ++k) sp.rgba[i][k] = v.d[col + 4 * i + k];
                }
                out.sprites.push_back(sp);
                reset();
                continue;
            }
            if (odd || !posN || (uvN && uvN != posN) || (colN && colN != posN)) {
                ++out.skipped;
                reset();
                continue;
            }
            m.textured = hasTex && uvN;
            m.firstVertex = uint32_t(out.vertices.size()), m.vertexCount = posN;
            m.firstIndex = uint32_t(out.indices.size());
            for (uint32_t i = 0; i < posN; ++i) {
                Vertex vt{};
                bool kick;
                for (size_t k = 0; k < 3; ++k) {
                    const float q = wide ? float(int32_t(v.u32(pos + 16 * i + 4 * k))) : float(int16_t(v.u16(pos + 8 * i + 2 * k)));
                    vt.pos[k] = m.centre[k] + q * kPosScale;
                }
                kick = !((wide ? v.u32(pos + 16 * i + 12) : v.u16(pos + 8 * i + 6)) & 0x8000u);
                if (uvN)
                    for (size_t k = 0; k < 2; ++k) vt.uv[k] = float(int32_t(v.u32(uv + 8 * i + 4 * k))) * kUvScale;
                vt.rgba[0] = vt.rgba[1] = vt.rgba[2] = vt.rgba[3] = 128;
                if (colN)
                    for (size_t k = 0; k < colBytes; ++k) vt.rgba[k] = v.d[col + colBytes * i + k];
                out.vertices.push_back(vt);
                if (kick && i >= 2)
                    for (uint32_t k : {i - 2, i - 1, i}) out.indices.push_back(uint16_t(k));
            }
            m.indexCount = uint32_t(out.indices.size()) - m.firstIndex;
            if (m.indexCount) out.meshes.push_back(m);
            reset();
        }
    }
}

// The crowd's packet (docs/ps2-models.md "Crowd").
void readCrowd(const View& v, size_t at, uint32_t object, Geom& out) {
    float origin[3];
    for (size_t k = 0; k < 3; ++k) origin[k] = v.f32(at + 0x10 + 4 * k);
    const float scale = v.f32(at + 0x1C);
    size_t p = at + 0x40, colours = 0, pos = 0;
    uint32_t colourN = 0, posN = 0;
    uint8_t view = 0;
    float half[2] = {};
    while (p + 4 <= v.size) {
        const uint32_t w = v.u32(p), cmd = (w >> 24) & 0x7F, num = ((w >> 16) & 0xFF) ? ((w >> 16) & 0xFF) : 256;
        p += 4;
        if (cmd >= 0x60) {
            const uint32_t form = cmd & 0x6F;
            const size_t bytes = (size_t(unpackBytes(form)) * num + 3) & ~size_t(3);
            v.check(p, bytes);
            if (form == 0x6A && !colourN) colours = p, colourN = num;
            else if (form == 0x68) half[0] = v.f32(p) / 506.0f, half[1] = v.f32(p + 4) / 440.0f;
            else if (form == 0x69) pos = p, posN = num;
            else if (form == 0x6C) ++view;  // the next viewport's texture
            else if (form == 0x6E && num == posN) {
                for (uint32_t i = 0; i < num; ++i) {
                    CrowdCard c{};
                    c.object = object, c.view = view;
                    for (size_t k = 0; k < 3; ++k) c.centre[k] = origin[k] + float(v.u16(pos + 6 * i + 2 * k)) * scale;
                    c.half[0] = half[0], c.half[1] = half[1];
                    for (size_t k = 0; k < 4; ++k) {
                        const uint32_t ci = v.d[p + 4 * i + k];
                        for (size_t r = 0; r < 3; ++r) c.rgb[k][r] = ci < colourN ? v.d[colours + 3 * ci + r] : 128;
                    }
                    out.crowd.push_back(c);
                }
            }
            p += bytes;
        } else if (cmd == 0x01 && (w & 0xFFFF) == 0x0101) {
            return;  // STCYCL 1,1: the end
        }
    }
}

}  // namespace

Geom parse(const uint8_t* data, size_t size) {
    const View v{data, size};
    Geom g;
    if (size < 0x14 || v.u32(0) != 0x10) throw std::runtime_error("geom: bad header");
    struct Todo {
        uint32_t off, object;
    };
    std::vector<Todo> stack{{v.u32(kBase), 0}};
    size_t visited = 0;
    while (!stack.empty()) {
        const Todo t = stack.back();
        stack.pop_back();
        if (t.off == kNone) continue;
        if (++visited > size / kNodeBytes) throw std::runtime_error("geom: the node tree loops");
        const size_t n = size_t(t.off) + kBase;
        v.check(n, kNodeBytes);
        const uint32_t flags = v.u32(n + 0x1C), child = v.u32(n + 0x20);
        const uint32_t key = v.u32(n + 0x30), object = key ? key : t.object;
        // The sibling after this node's children: the file's order is the draw order.
        stack.push_back({v.u32(n + 0x28), t.object});
        if (!(flags & kLeaf)) {
            if (key) ++g.objects;
            stack.push_back({child, object});
            continue;
        }
        Mesh m;
        m.object = object;
        for (size_t k = 0; k < 3; ++k) m.centre[k] = v.f32(n + 4 * k);
        m.radius = v.f32(n + 0x0C);
        m.flags = flags;
        m.group = int(v.u32(n + 0x2C)) - 1;
        if (child == kNone) continue;
        if ((flags & 0x8000) && v.u32(size_t(child) + kBase) == 0x60000000u) readCrowd(v, size_t(child) + kBase, object, g);
        else readPacket(v, size_t(child) + kBase, m, g);
    }
    return g;
}

uint64_t texKey(int group, uint64_t tex0) { return tex0 ^ (uint64_t(uint32_t(group)) * 0x9E3779B97F4A7C15ull); }

std::unordered_map<uint64_t, uint32_t> texIndex(const uint8_t* data, size_t size) {
    const View v{data, size};
    std::unordered_map<uint64_t, uint32_t> out;
    const uint32_t groups = v.u16(2), count = v.u32(4);
    std::unordered_map<uint32_t, int> groupOf;
    for (uint32_t i = 0; i < groups; ++i) groupOf.emplace(v.u32(0x10 + size_t(i) * 0x50 + 8), int(i));
    for (uint32_t i = 0; i < count; ++i) {
        const size_t r = 0x10 + size_t(groups) * 0x50 + size_t(i) * 0x40;
        auto it = groupOf.find(v.u32(r + 4));
        out.emplace(texKey(it == groupOf.end() ? -1 : it->second, v.u64(r + 0x10)), i);
    }
    return out;
}

}  // namespace ps2geom
