// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-10: the PS2's .ske (the 360's in
// little-endian) and .ska (docs/ps2-models.md "Animation").
#include "data/anim.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "data/disc.h"

namespace anim {
namespace {

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error(what); }

void need(bool ok, const char* what) {
    if (!ok) fail(what);
}

void fits(size_t size, size_t o, size_t n) { need(o <= size && n <= size - o, "read past the end"); }
uint16_t le16(const uint8_t* d, size_t size, size_t o) {
    fits(size, o, 2);
    return uint16_t(d[o] | d[o + 1] << 8);
}
uint32_t le32(const uint8_t* d, size_t size, size_t o) {
    fits(size, o, 4);
    return uint32_t(d[o]) | uint32_t(d[o + 1]) << 8 | uint32_t(d[o + 2]) << 16 | uint32_t(d[o + 3]) << 24;
}
float lef(const uint8_t* d, size_t size, size_t o) {
    uint32_t u = le32(d, size, o);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
void zeros(const uint8_t* d, size_t size, size_t a, size_t b, const char* what) {
    need(a <= b && b <= size, what);
    for (size_t i = a; i < b; ++i) need(d[i] == 0, what);
}

}  // namespace

int Skeleton::find(uint32_t nameKey) const {
    for (size_t i = 0; i < bones.size(); ++i)
        if (bones[i].name == nameKey) return int(i);
    return -1;
}

// .ske: u16 1, u16 0x30, u32 count, 2 x u32 0, then the offsets of: names,
// parents, mirror names (u32 keys), mirror indices (i32), flags (u8), inverse
// bind matrices (16 f32), translations (vec4, w 1), rotations (xyzw) [C: all 35].
Skeleton parseSkeleton(const uint8_t* d, size_t size) {
    need(size >= 0x30 && le32(d, size, 0) == 0x00300001, "ske: header");
    need(le32(d, size, 8) == 0 && le32(d, size, 12) == 0, "ske: header");
    const uint32_t n = le32(d, size, 4);
    uint32_t off[8];
    for (int i = 0; i < 8; ++i) off[i] = le32(d, size, 16 + 4 * size_t(i));
    const uint32_t on = off[0], op = off[1], ofn = off[2], ofi = off[3], ofl = off[4], om = off[5],
                   ot = off[6], oq = off[7];
    need(n > 0 && n < 4096, "ske: bone count");
    need(ot == 0x30 && oq == ot + 16 * n && om == oq + 16 * n && on == om + 64 * n && op == on + 4 * n &&
             ofn == op + 4 * n && ofi == ofn + 4 * n && ofl == ofi + 4 * n,
         "ske: table layout");
    const size_t end = size_t(ofl) + n;
    need(((end + 3) & ~size_t(3)) == size, "ske: size");
    zeros(d, size, end, size, "ske: tail");
    Skeleton s;
    s.bones.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        Bone& b = s.bones[i];
        b.name = le32(d, size, on + 4 * i);
        b.parentName = le32(d, size, op + 4 * i);
        b.mirrorName = le32(d, size, ofn + 4 * i);
        b.mirror = int32_t(le32(d, size, ofi + 4 * i));
        b.flags = d[ofl + i];
        for (int k = 0; k < 3; ++k) b.pos[k] = lef(d, size, ot + 16 * i + 4 * k);
        need(lef(d, size, ot + 16 * i + 12) == 1.0f, "ske: translation w");
        for (int k = 0; k < 4; ++k) b.rot[k] = lef(d, size, oq + 16 * i + 4 * k);
        for (int k = 0; k < 16; ++k) b.invBind[k] = lef(d, size, om + 64 * i + 4 * k);
        const float n2 = b.rot[0] * b.rot[0] + b.rot[1] * b.rot[1] + b.rot[2] * b.rot[2] + b.rot[3] * b.rot[3];
        need(std::fabs(n2 - 1.0f) < 1e-3f, "ske: rotation not unit");
    }
    for (uint32_t i = 0; i < n; ++i) {
        Bone& b = s.bones[i];
        if (b.parentName != 0) {
            int p = s.find(b.parentName);
            need(p >= 0 && uint32_t(p) < i, "ske: parent");
            b.parent = p;
        }
        if (b.mirror < 0) {
            need(b.mirror == -1 && b.mirrorName == 0, "ske: mirror");
        } else {
            need(uint32_t(b.mirror) < n && s.bones[size_t(b.mirror)].name == b.mirrorName, "ske: mirror name");
        }
    }
    return s;
}

namespace {

// anims/standardkeyq.bin: 256 x 4 s16, the components x, y, z that a one-byte key picks and the value
// that a one-byte component picks.
std::array<std::array<float, 4>, 256> standardQ{};

// A Q key: u16 w (0x4000: short; 0x8000: w negative), then x, y, z / 32768. Long: the time in w's low 14
// bits, three s16. Short: the time in its low 11 bits; with none of 0x2000 / 0x1000 / 0x800 set a byte
// picks x, y and z from the table, else each one set is a byte picking its value, the others s16. With
// clip flag 0x100 a u16 time comes first.
size_t decodeRot(const uint8_t* d, size_t size, size_t p, uint32_t flags, RotKey& k) {
    uint16_t time = 0;
    if (flags & 0x100) time = le16(d, size, p), p += 2;
    const uint16_t w = le16(d, size, p);
    p += 2;
    if (!(flags & 0x100)) time = w & ((w & 0x4000) ? 0x7FF : 0x3FFF);
    float c[3];
    auto s16 = [&] {
        const float v = float(int16_t(le16(d, size, p))) / 32768.0f;
        p += 2;
        return v;
    };
    auto byte = [&] {
        fits(size, p, 1);
        return d[p++];
    };
    if (!(w & 0x4000)) {
        for (float& v : c) v = s16();
    } else if (!(w & 0x3800)) {
        const auto& t = standardQ[byte()];
        for (size_t i = 0; i < 3; ++i) c[i] = t[i];
    } else {
        for (int i = 0; i < 3; ++i) c[i] = (w & (0x2000 >> i)) ? standardQ[byte()][3] : s16();
    }
    k.frame = float(time);
    const float n2 = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
    const float qw = std::sqrt(std::max(0.0f, 1.0f - n2));
    k.q = {c[0], c[1], c[2], (w & 0x8000) ? -qw : qw};
    return p;
}

// A T key: a byte (0x40: the time in its low 6 bits, else a u16 time follows), then three s16 / 256.
size_t decodePos(const uint8_t* d, size_t size, size_t p, PosKey& k) {
    fits(size, p, 1);
    const uint8_t b = d[p++];
    need(!(b & 0x80), "ska: table t key (none on the disc)");
    if (b & 0x40) k.frame = float(b & 0x3F);
    else k.frame = float(le16(d, size, p)), p += 2;
    for (float& v : k.v) v = float(int16_t(le16(d, size, p))) / 256.0f, p += 2;
    return p;
}

}  // namespace

// Reads the table the clips' packed rotations use. Call before parseClip.
void loadStandardKeys(const Disc& disc) {
    const Bytes b = disc.read("anims/standardkeyq.bin");
    need(b.size() >= 2048, "standardkeyq.bin: short");
    for (size_t i = 0; i < 256; ++i)
        for (size_t j = 0; j < 4; ++j) standardQ[i][j] = float(int16_t(le16(b.data(), b.size(), 8 * i + 2 * j))) / 32768.0f;
}

// .ska: u32 0x28, flags, f32 duration, u8 0, u8 bones, u16 Q keys, u16 T keys, u16 0, 5 x -1, u32 Q bytes,
// T bytes; per bone u16 Q bytes, then T bytes; with flags 0x80000 the bone mask (u32 count, a bit per
// bone); the Q keys, the T keys [C: all 3,463].
Clip parseClip(const uint8_t* d, size_t size) {
    need(size >= 0x30 && le32(d, size, 0) == 0x28, "ska: header");
    Clip c;
    c.flags = le32(d, size, 4);
    c.duration = lef(d, size, 8);
    const size_t nb = d[13];
    const uint16_t nq16 = le16(d, size, 14), nt16 = le16(d, size, 16);
    need(!(c.flags & 0x10000000), "ska: single-pose clip (none on the disc)");
    c.bones.resize(nb);
    size_t o = 0x30 + 4 * nb;
    if (c.flags & 0x80000) {
        c.mask.resize(nb);
        const size_t words = (nb + 31) / 32;
        fits(size, o, 4 + 4 * words);
        for (size_t i = 0; i < nb; ++i) c.mask[i] = (le32(d, size, o + 4 + 4 * (i / 32)) >> (i % 32)) & 1u;
        o += 4 + 4 * words;
    }
    size_t nq = 0, nt = 0;
    for (size_t b = 0; b < nb; ++b) {
        const size_t end = o + le16(d, size, 0x30 + 2 * b);
        while (o < end) {
            RotKey k;
            o = decodeRot(d, size, o, c.flags, k);
            c.bones[b].rot.push_back(k);
        }
        need(o == end, "ska: q track");
        c.bones[b].rot.shrink_to_fit();
        nq += c.bones[b].rot.size();
    }
    for (size_t b = 0; b < nb; ++b) {
        const size_t end = o + le16(d, size, 0x30 + 2 * nb + 2 * b);
        while (o < end) {
            PosKey k;
            o = decodePos(d, size, o, k);
            c.bones[b].pos.push_back(k);
        }
        need(o == end, "ska: t track");
        c.bones[b].pos.shrink_to_fit();
        nt += c.bones[b].pos.size();
    }
    need((nq & 0xFFFF) == nq16 && (nt & 0xFFFF) == nt16, "ska: key counts");
    for (const Track& t : c.bones) {
        for (size_t i = 1; i < t.rot.size(); ++i) need(t.rot[i].frame > t.rot[i - 1].frame, "ska: q key order");
        for (size_t i = 1; i < t.pos.size(); ++i) need(t.pos[i].frame > t.pos[i - 1].frame, "ska: t key order");
    }
    return c;
}

namespace {

template <class Key>
size_t keyBefore(const std::vector<Key>& keys, float f) {
    auto it = std::upper_bound(keys.begin(), keys.end(), f, [](float v, const Key& k) { return v < k.frame; });
    return it == keys.begin() ? 0 : size_t(it - keys.begin()) - 1;
}

}  // namespace

void sample(const Clip& clip, float seconds, std::vector<BonePose>& out) {
    out.assign(clip.bones.size(), BonePose{});
    const float last = std::round(clip.duration * Clip::kFps);
    const float f = std::clamp(seconds * Clip::kFps, 0.0f, last);
    for (size_t b = 0; b < clip.bones.size(); ++b) {
        const Track& tr = clip.bones[b];
        BonePose& p = out[b];
        if (!tr.rot.empty()) {
            const size_t i = keyBefore(tr.rot, f);
            Quat q = tr.rot[i].q;
            if (i + 1 < tr.rot.size()) {
                const RotKey &k0 = tr.rot[i], &k1 = tr.rot[i + 1];
                const float t = (f - k0.frame) / (k1.frame - k0.frame);
                float dot = 0;
                for (size_t c = 0; c < 4; ++c) dot += k0.q[c] * k1.q[c];
                const float s = dot < 0 ? -1.0f : 1.0f;
                float n2 = 0;
                for (size_t c = 0; c < 4; ++c) {
                    q[c] = k0.q[c] + (s * k1.q[c] - k0.q[c]) * t;
                    n2 += q[c] * q[c];
                }
                const float inv = n2 > 0 ? 1.0f / std::sqrt(n2) : 1.0f;
                for (auto& v : q) v *= inv;
            }
            p.rot = q;
            p.hasRot = true;
        }
        if (!tr.pos.empty()) {
            const size_t i = keyBefore(tr.pos, f);
            Vec3 v = tr.pos[i].v;
            if (i + 1 < tr.pos.size()) {
                const PosKey &k0 = tr.pos[i], &k1 = tr.pos[i + 1];
                const float t = (f - k0.frame) / (k1.frame - k0.frame);
                for (size_t c = 0; c < 3; ++c) v[c] = k0.v[c] + (k1.v[c] - k0.v[c]) * t;
            }
            p.pos = v;
            p.hasPos = true;
        }
    }
}

}  // namespace anim
