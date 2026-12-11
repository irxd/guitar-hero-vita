// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "data/ps2_skin.h"

#include <cstring>
#include <stdexcept>
#include <string>

namespace ps2skin {
namespace {

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("skin: " + what); }

struct View {
    const uint8_t* d;
    size_t size;
    void check(size_t o, size_t n) const {
        if (o > size || n > size - o) fail("read past the end at " + std::to_string(o));
    }
    uint8_t u8(size_t o) const {
        check(o, 1);
        return d[o];
    }
    uint16_t u16(size_t o) const {
        check(o, 2);
        return uint16_t(d[o] | d[o + 1] << 8);
    }
    int16_t s16(size_t o) const { return int16_t(u16(o)); }
    uint32_t u32(size_t o) const { return u16(o) | uint32_t(u16(o + 2)) << 16; }
    uint64_t u64(size_t o) const { return u32(o) | uint64_t(u32(o + 4)) << 32; }
    float f32(size_t o) const {
        const uint32_t u = u32(o);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
};

constexpr size_t kVuWords = 0x400;  // VU1 data memory, in 16-byte words

// One mesh's packet: a batch of vertices at a time, each put in one or two places of the batch's
// triangle strip.
struct Reader {
    const View& v;
    scene::Mesh& m;
    uint64_t alpha = 0x0A, test = 0, clamp = 0;
    int slot[kVuWords];             // the vertex at each VU address (a strip's), -1: none
    uint8_t bone[256];              // the bone each matrix place holds

    Reader(const View& view, scene::Mesh& mesh) : v(view), m(mesh) {
        for (int& s : slot) s = -1;
        std::memset(bone, 0, sizeof bone);
    }

    void direct(size_t p, size_t bytes) {  // a GIF packet of register writes
        const size_t end = p + bytes;
        const uint32_t n = v.u16(p) & 0x7FFF;
        p += 16;
        for (uint32_t i = 0; i < n && p + 16 <= end; ++i, p += 16) {
            const uint64_t data = v.u64(p);
            switch (v.u32(p + 8)) {
            case 0x08: clamp = data; break;
            case 0x42: alpha = data; break;
            case 0x47: test = data; break;
            default: break;
            }
        }
    }

    struct Head {
        uint8_t b[4] = {};
    };

    void batch(const std::vector<Head>& head, size_t pos, size_t nrm, size_t nrmBytes, size_t uv, uint32_t n, size_t tail, uint32_t tailN) {
        // The header: groups of vertices by bones {3 x count, places...}, {?, 0}, matrices to put
        // in place {place, 1 + 3 x bone}, {the header's length, ?}.
        size_t groups = 0;
        uint32_t total = 0;
        while (total < n && groups < head.size()) {
            if (head[groups].b[0] % 3) fail("group size");
            total += head[groups++].b[0] / 3;
        }
        if (total != n || head.size() < groups + 2 || head[groups].b[1]) fail("vertex groups");
        for (size_t i = groups + 1; i + 1 < head.size(); ++i) bone[head[i].b[0]] = uint8_t((head[i].b[1] - 1) / 3);

        const uint32_t base = uint32_t(m.positions.size());
        bool skip[kVuWords] = {};
        uint32_t i = 0;
        for (size_t g = groups; g-- > 0;) {  // the last group's vertices come first
            uint32_t bones = 0;
            std::array<uint8_t, 4> idx{};
            for (size_t k = 1; k < 4; ++k)
                if (head[g].b[k]) idx[bones++] = bone[head[g].b[k]];
            if (!bones) fail("group without a bone");
            for (uint32_t c = head[g].b[0] / 3; c > 0; --c, ++i) {
                std::array<float, 3> p, nn;
                for (size_t k = 0; k < 3; ++k) {
                    p[k] = float(v.s16(pos + 6 * size_t(i) + 2 * k)) / 4096;
                    nn[k] = float(int8_t(v.u8(nrm + nrmBytes * i + k))) / 127;
                }
                const size_t t = uv + 8 * size_t(i);
                m.positions.push_back(p);
                m.normals.push_back(nn);
                m.texcoords[0].push_back({float(v.s16(t)) / 4096, float(v.s16(t + 2)) / 4096, 0, 0});
                // Two strip places, each: bits 0..9 the VU address, 10..14 a weight / 32, 15: no
                // triangle ends there. The same place twice: the first word counts.
                const uint16_t a = v.u16(t + 4), b = v.u16(t + 6);
                const float w1 = float((a >> 10) & 31) / 32, w2 = float((b >> 10) & 31) / 32;
                std::array<float, 4> w{1, 0, 0, 0};
                if (bones == 2) w = {w1, 1 - w1, 0, 0};
                else if (bones == 3) w = {w1, w2, 1 - w1 - w2, 0};
                m.blendIndices.push_back(idx);
                m.blendWeights.push_back(w);
                if ((b & 0x3FF) != (a & 0x3FF)) slot[b & 0x3FF] = int(base + i), skip[b & 0x3FF] = b & 0x8000;
                slot[a & 0x3FF] = int(base + i), skip[a & 0x3FF] = a & 0x8000;
            }
        }
        // The tail: the strip's GIF tag {count | 0x8000, its address} and pairs {from, to} of strip
        // places to copy, also from the batch before.
        uint32_t count = 0, at = 0;
        for (uint32_t k = 0; k < tailN; ++k) {
            const uint16_t a = v.u16(tail + 4 * size_t(k)), b = v.u16(tail + 4 * size_t(k) + 2);
            if (a & 0x8000) {
                count = a & 0x7FFF, at = b;
            } else if (a || b) {
                slot[b & 0x3FF] = slot[a & 0x3FF];
                skip[b & 0x3FF] = b & 0x8000;
            }
        }
        if (!count || at + 3 * size_t(count) > kVuWords) fail("strip tag");
        int tri[3] = {-1, -1, -1};
        for (uint32_t k = 0; k < count; ++k) {
            const size_t place = at + 1 + 3 * size_t(k);
            tri[0] = tri[1], tri[1] = tri[2], tri[2] = slot[place];
            if (skip[place] || k < 2) continue;
            if (tri[0] < 0 || tri[1] < 0 || tri[2] < 0) fail("strip place without a vertex");
            for (int t : tri) m.indices.push_back(uint16_t(t));
            m.indices.push_back(0x7FFF);
        }
    }

    void packet(size_t at) {
        const size_t end = at + 16 + size_t(v.u16(at)) * 16;
        v.check(at, end - at);
        size_t p = at + 8;
        std::vector<Head> head;
        size_t pos = 0, nrm = 0, nrmBytes = 3, uv = 0, tail = 0;
        uint32_t n = 0, uvN = 0, tailN = 0;
        while (p + 4 <= end) {
            const uint32_t w = v.u32(p);
            p += 4;
            const uint32_t cmd = (w >> 24) & 0x7F, num = ((w >> 16) & 0xFF) ? ((w >> 16) & 0xFF) : 256;
            if (cmd >= 0x60) {
                const uint32_t form = cmd & 0x6F, vn = ((form >> 2) & 3) + 1, eb = vn * (4u >> (form & 3));
                if (form == 0x69) {
                    if (n) fail("two vertex lists");
                    pos = p, n = num;
                } else if (n && !nrm && (form == 0x6A || form == 0x6E)) {
                    nrm = p, nrmBytes = eb;
                } else if (form == 0x6D) {
                    if (!uv) uv = p, uvN = num;
                    else tail = p, tailN = 2 * num;
                } else if (form == 0x66 || form == 0x6A || form == 0x6E) {
                    for (uint32_t i = 0; i < num; ++i) {
                        Head h;
                        for (uint32_t k = 0; k < vn; ++k) h.b[k] = v.u8(p + size_t(eb) * i + k);
                        head.push_back(h);
                    }
                } else {
                    fail("unpack " + std::to_string(cmd));
                }
                p += (size_t(eb) * num + 3) & ~size_t(3);
                continue;
            }
            switch (cmd) {
            case 0x20: p += 4; break;               // STMASK
            case 0x30: case 0x31: p += 16; break;   // STROW, STCOL
            case 0x50: case 0x51:                   // DIRECT
                direct(p, size_t(w & 0xFFFF) * 16);
                p += size_t(w & 0xFFFF) * 16;
                break;
            case 0x14: case 0x15: case 0x17:        // MSCAL, MSCALF, MSCNT: the batch is whole
                if (n) {
                    if (!nrm || uvN != n || !tail) fail("batch");
                    batch(head, pos, nrm, nrmBytes, uv, n, tail, tailN);
                }
                head.clear();
                pos = nrm = uv = tail = 0, n = uvN = tailN = 0;
                break;
            default: break;
            }
        }
    }
};

}  // namespace

bool isSkin(const uint8_t* data, size_t size) {
    const View v{data, size};
    return size >= 0x30 && v.u32(0) == 1 && v.u32(12) + 0x10 == size && v.u32(4) == v.u32(0x24);
}

scene::Scene parse(const uint8_t* data, size_t size) {
    const View v{data, size};
    if (!isSkin(data, size)) fail("header");
    const uint32_t meshes = v.u32(4), mats = v.u32(8);
    scene::Scene sc;
    sc.kind = scene::Kind::Skin;
    for (size_t k = 0; k < 4; ++k) sc.sphere[k] = v.f32(0x10 + 4 * k);
    const size_t table = 0x30 + size_t(mats) * 0x40;
    v.check(table, size_t(meshes) * 0x50);
    for (uint32_t i = 0; i < meshes; ++i) {
        const size_t r = table + size_t(i) * 0x50;
        const uint32_t key = v.u32(r + 8);
        scene::Mesh m;
        m.material = i + 1;
        for (size_t k = 0; k < 4; ++k) m.sphere[k] = v.f32(r + 0x30 + 4 * k);
        Reader rd(v, m);
        rd.packet(v.u32(r + 12));
        scene::Material mat;
        mat.key = i + 1;
        for (uint32_t j = 0; j < mats; ++j)
            if (const size_t t = 0x28 + size_t(j) * 0x40; v.u32(t + 4) == key) {
                mat.textures.push_back(v.u32(t + 0x20));
                break;
            }
        const unsigned A = rd.alpha & 3, B = (rd.alpha >> 2) & 3, C = (rd.alpha >> 4) & 3;
        mat.d8 = A == B ? 0 : B == 2 ? 1 : 3;
        mat.d4 = C == 2 && mat.d8 ? float((rd.alpha >> 32) & 0xFF) / 128 : -1.0f;
        mat.cc = (rd.clamp & 3) ? 1 : 0;
        mat.e8 = (rd.test & 1) ? uint32_t((rd.test >> 4) & 0xFF) : 0;
        sc.materials.push_back(std::move(mat));
        sc.meshes.push_back(std::move(m));
    }
    return sc;
}

}  // namespace ps2skin
