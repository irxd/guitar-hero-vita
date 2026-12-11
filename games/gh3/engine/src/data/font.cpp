// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: PS2 font format (replaces the Xbox 360 reader)
#include "data/font.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>

#include "data/bytes.h"

// PS2 fonts: pak members of type .fnc ("Compressed Font"), docs/ps2-fonts.md.
//
// A member is u32 LE decompressed size + LZSS (4 KiB ring buffer filled with
// zeros, first write at 0xFEE, flag byte LSB first, 1 = literal byte,
// 0 = two-byte match: offset = b0 | (b1 & 0xF0) << 4, length = (b1 & 0x0F) + 3).
// [C: all 5 fonts decompress to exactly their stated size, consuming every byte.]
//
// The decompressed font (all little-endian; "px16" = 1/16 pixel, the GS's
// fixed-point coordinate unit):
//   0x000 u32 line height (px16)
//   0x004 u32 baseline (px16): glyph top = baseline - glyph ascent
//   0x008 u32 0
//   0x00C u32 0x1A0, the glyph table offset
//   0x010 u8  char map[256] (Latin-1 code -> glyph; 0 = glyph 0, also "unmapped")
//   0x110 u8  button map[32] (the "\b" / "\s" glyphs; the buttons font only)
//   0x130 u64 GS TEX0 of the page (PSMT8, TW/TH = the page size)
//   0x140 u32 image upload packet offset, u32 bytes from there to the end,
//         u32 image BITBLTBUF data offset, u32 CLUT BITBLTBUF data offset
//   0x150 u16 CLUT base (GS blocks), u16 4, u16 4 [I], u32 space width (16.16)
//   0x1A0 glyphs, 10 bytes each: u16 u0, v0, u1, v1 (px16, texel centres
//         such as 1.5), s16 ascent above the baseline (px16)
//   then two GIF packets (16-aligned): A+D (BITBLTBUF, TRXPOS, TRXREG,
//   TRXDIR) + IMAGE with the page's texels, and the same for the CLUT
//   (16x16 PSMCT32, CSM1 order); the file ends with the CLUT.
// Glyph count: the highest index either map uses, plus one.

namespace font {
namespace {

void need(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(std::string("fnc: ") + what);
}

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }

constexpr size_t kCharMap = 0x10, kButtonMap = 0x110, kTex0 = 0x130, kPackets = 0x140, kSpace = 0x158,
                 kGlyphs = 0x1A0, kGlyphSize = 10;
constexpr size_t kMaxFont = size_t(4) << 20;  // the largest is 134,224 bytes

// The decompressed layout, recognised by its fixed fields and its packets
// reaching exactly the end of the data.
bool isPlain(const uint8_t* d, size_t size) {
    if (size < kGlyphs || le32(d + 8) != 0 || le32(d + 0xC) != kGlyphs) return false;
    const uint64_t pk = le32(d + kPackets), bytes = le32(d + kPackets + 4);
    return pk >= kGlyphs && pk + bytes == size;
}

// A member's bytes as the decompressed font (a copy either way).
Bytes plainFont(const uint8_t* d, size_t size) {
    if (isPlain(d, size)) return Bytes(d, d + size);
    need(size >= 4, "short");
    const size_t outSize = le32(d);
    need(outSize >= kGlyphs && outSize <= kMaxFont, "decompressed size");
    Bytes out;
    out.reserve(outSize);
    uint8_t ring[4096] = {};
    unsigned r = 0xFEE, flags = 0;
    size_t pos = 4;
    while (out.size() < outSize) {
        flags >>= 1;
        if (!(flags & 0x100)) {
            need(pos < size, "compressed data ends early");
            flags = d[pos++] | 0xFF00u;
        }
        if (flags & 1) {
            need(pos < size, "compressed data ends early");
            const uint8_t c = d[pos++];
            out.push_back(c);
            ring[r] = c;
            r = (r + 1) & 0xFFF;
        } else {
            need(pos + 1 < size, "compressed data ends early");
            const unsigned off = d[pos] | (d[pos + 1] & 0xF0u) << 4, len = (d[pos + 1] & 0x0Fu) + 3;
            pos += 2;
            for (unsigned k = 0; k < len && out.size() < outSize; ++k) {
                const uint8_t c = ring[(off + k) & 0xFFF];
                out.push_back(c);
                ring[r] = c;
                r = (r + 1) & 0xFFF;
            }
        }
    }
    need(isPlain(out.data(), out.size()), "decompressed layout");
    return out;
}

// One GS upload as stored: GIFtag (A+D, NLOOP registers), the registers,
// GIFtag (IMAGE, NLOOP qwords), the data.
struct Upload {
    size_t data = 0, bytes = 0, end = 0;
    unsigned width = 0, height = 0, psm = 0;
};

Upload readUpload(const uint8_t* d, size_t size, size_t at) {
    need(at % 16 == 0 && at + 16 <= size, "upload offset");
    const uint64_t tag = le64(d + at);
    const unsigned nloop = unsigned(tag & 0x7FFF), nreg = unsigned(tag >> 60), flg = unsigned(tag >> 58) & 3;
    need(flg == 0 && nreg == 1 && (le64(d + at + 8) & 0xF) == 0xE && nloop >= 1 && nloop <= 8, "upload tag");
    Upload u;
    bool haveBlt = false, haveReg = false;
    size_t p = at + 16;
    for (unsigned i = 0; i < nloop; ++i, p += 16) {
        need(p + 16 <= size, "upload registers");
        const uint64_t v = le64(d + p);
        const unsigned reg = unsigned(le64(d + p + 8) & 0xFF);
        if (reg == 0x50) u.psm = unsigned(v >> 56) & 0x3F, haveBlt = true;                                   // BITBLTBUF.DPSM
        if (reg == 0x52) u.width = unsigned(v & 0xFFF), u.height = unsigned(v >> 32) & 0xFFF, haveReg = true;  // TRXREG
    }
    need(haveBlt && haveReg && u.width && u.height, "upload registers");
    need(p + 16 <= size, "image tag");
    const uint64_t img = le64(d + p);
    need((unsigned(img >> 58) & 3) == 2, "image tag");
    u.data = p + 16;
    u.bytes = size_t(img & 0x7FFF) * 16;
    u.end = u.data + u.bytes;
    need(u.end <= size, "image data");
    return u;
}

// GS pixel storage formats used here.
constexpr unsigned kCT32 = 0x00, kCT16 = 0x02, kT8 = 0x13, kT4 = 0x14;

// GS alpha: 0x80 = opaque (rounded as texture.cpp does). A small private
// decoder on purpose: texture.cpp's GS-memory helpers are internal to it,
// and a font page is uploaded linearly (PSMT8 to PSMT8, no swizzle).
uint8_t alpha(unsigned a) { return uint8_t(a >= 0x80 ? 255 : (a * 255 + 64) / 128); }

}  // namespace

Font parseFont(const uint8_t* data, size_t size) {
    const Bytes b = plainFont(data, size);
    const uint8_t* d = b.data();
    Font f;
    const float lineHeight = float(le32(d)) / 16.0f, baseline = float(int32_t(le32(d + 4))) / 16.0f;
    need(lineHeight > 0.0f && lineHeight < 512.0f, "line height");
    f.lineHeight = lineHeight;
    // gd04 draws a glyph's top at lineHeight - (height - baseline) - vShift;
    // here it is baseline - ascent. vShift takes the whole-pixel part of
    // (lineHeight - baseline), each glyph's baseline the rest.
    f.vShift = int32_t(std::lround(lineHeight - baseline));
    const float rest = float(f.vShift) - (lineHeight - baseline);
    f.bearing = 0;   // no such field on the PS2 [I]
    f.tracking = 0;
    f.spaceWidth = float(le32(d + kSpace)) / 65536.0f;

    uint16_t maxIndex = 0;
    f.charMap.assign(65536, 0);
    for (size_t c = 0; c < 256; ++c) {
        f.charMap[c] = d[kCharMap + c];
        maxIndex = std::max<uint16_t>(maxIndex, f.charMap[c]);
    }
    // Characters the PS2's fonts lack (they would draw as glyph 0, an "A"): the nearest they have.
    // For the port's own texts; GH3's use none of them.
    static constexpr struct {
        uint16_t from, to;
    } kNearest[] = {{'"', '\''}, {';', ':'}, {'[', '('}, {']', ')'}, {'|', '/'}, {'`', '\''},
                    {0x2018, '\''}, {0x2019, '\''}, {0x201C, '\''}, {0x201D, '\''}, {0x2013, '-'}, {0x2014, '-'}};
    for (const auto& p : kNearest)
        if (!f.charMap[p.from]) f.charMap[p.from] = f.charMap[p.to];
    for (size_t i = 0; i < f.buttonMap.size(); ++i) {
        f.buttonMap[i] = d[kButtonMap + i];
        maxIndex = std::max<uint16_t>(maxIndex, f.buttonMap[i]);
    }
    // PS Vita: the button bar and the setlist tabs show the buttons that work the menus
    // (vita/gd04/input/input.cpp), not guitar frets. The disc's font has them: \b0 Triangle, \b1
    // Square, \b2 Circle, \b3 Cross, \bg D-pad up / down, \bn R. GH3's scripts use these codes
    // nowhere else (the tutorials show frets as images). GH3_PAD_GLYPHS=1 shows them on a PC.
#if defined(__vita__)
    const bool padGlyphs = true;
#else
    const bool padGlyphs = std::getenv("GH3_PAD_GLYPHS") != nullptr;
#endif
    if (padGlyphs) {
        constexpr size_t kFrom[] = {4, 5, 6, 7, 8, 11}, kTo[] = {3, 2, 0, 1, 23, 16};  // green .. orange, strum bar
        for (size_t i = 0; i < std::size(kFrom); ++i) f.buttonMap[kFrom[i]] = f.buttonMap[kTo[i]];
    }

    // The page: TEX0 gives the size, the image upload the texels.
    const uint64_t tex0 = le64(d + kTex0);
    const unsigned tw = unsigned(tex0 >> 26) & 0xF, th = unsigned(tex0 >> 30) & 0xF;
    need(tw <= 10 && th <= 10, "TEX0 size");
    f.texWidth = uint16_t(1u << tw);
    f.texHeight = uint16_t(1u << th);
    f.textureOffset = le32(d + kPackets);
    need(le32(d + kPackets + 8) == f.textureOffset + 16, "image packet");
    const Upload img = readUpload(d, b.size(), f.textureOffset);
    need(img.width == f.texWidth && img.height == f.texHeight, "page size");
    need(le32(d + kPackets + 12) == img.end + 16, "CLUT packet");
    f.pixelOffset = uint32_t(img.data);
    f.pixelBytes = uint32_t(img.bytes);

    const size_t count = size_t(maxIndex) + 1, glyphEnd = kGlyphs + kGlyphSize * count;
    need(glyphEnd <= f.textureOffset, "glyph table");
    for (size_t i = glyphEnd; i < f.textureOffset; ++i) need(d[i] == 0, "glyph padding");
    f.glyphs.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* g = d + kGlyphs + kGlyphSize * i;
        const float x0 = le16(g) / 16.0f, y0 = le16(g + 2) / 16.0f, x1 = le16(g + 4) / 16.0f, y1 = le16(g + 6) / 16.0f;
        const float ascent = float(int16_t(le16(g + 8))) / 16.0f;
        // A box may end half a texel past the page (num_a7: v1 = 32.5 on a 32-high page).
        need(x0 <= x1 && y0 <= y1 && x1 <= f.texWidth + 1.0f && y1 <= f.texHeight + 1.0f, "glyph box");
        Glyph& o = f.glyphs[i];
        o.u0 = x0 / f.texWidth, o.v0 = y0 / f.texHeight, o.u1 = x1 / f.texWidth, o.v1 = y1 / f.texHeight;
        o.width = x1 - x0;  // the advance: glyphs are packed tight [C: sample renders]
        o.height = y1 - y0;
        o.baseline = o.height - ascent + rest;
        o.xOffset = o.advanceAdjust = 0;
    }
    // The PS2's texts put '^' round words to keep on one line ("^memory card (8MB)(for
    // PlayStation2)^"): a mark, not a letter. Nothing is drawn for it; the words may still wrap.
    f.charMap['^'] = uint16_t(f.glyphs.size());
    f.glyphs.emplace_back();
    return f;
}

gh3tex::Texture decodeFontTexture(const Font& f, const uint8_t* data, size_t size) {
    const Bytes b = plainFont(data, size);
    const uint8_t* d = b.data();
    const Upload img = readUpload(d, b.size(), f.textureOffset);
    const Upload clut = readUpload(d, b.size(), img.end);
    const unsigned w = img.width, h = img.height;
    const size_t texels = size_t(w) * h;

    // The palette, in index order (an 8-bit CLUT is stored in CSM1 order:
    // entries 8-15 and 16-23 of each 32 swapped).
    std::vector<std::array<uint8_t, 4>> pal;
    if (img.psm == kT8 || img.psm == kT4) {
        const size_t n = size_t(clut.width) * clut.height;
        need(n == (img.psm == kT8 ? 256u : 16u), "CLUT size");
        need(clut.psm == kCT32 || clut.psm == kCT16, "CLUT format");
        need(clut.bytes >= n * (clut.psm == kCT32 ? 4 : 2), "CLUT data");
        pal.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const size_t j = n == 256 ? ((i & ~size_t(0x18)) | (i & 0x08) << 1 | (i & 0x10) >> 1) : i;
            if (clut.psm == kCT32) {
                const uint8_t* c = d + clut.data + 4 * j;
                pal[i] = {c[0], c[1], c[2], alpha(c[3])};
            } else {
                const unsigned v = le16(d + clut.data + 2 * j);
                pal[i] = {uint8_t((v & 31) * 255 / 31), uint8_t((v >> 5 & 31) * 255 / 31), uint8_t((v >> 10 & 31) * 255 / 31),
                          uint8_t(v & 0x8000 ? 255 : 0)};
            }
        }
    }

    Bytes rgba(texels * 4);
    const uint8_t* px = d + img.data;
    if (img.psm == kT8) {
        need(img.bytes >= texels, "page data");
        for (size_t i = 0; i < texels; ++i) std::memcpy(&rgba[i * 4], pal[px[i]].data(), 4);
    } else if (img.psm == kT4) {
        need(img.bytes * 2 >= texels, "page data");
        for (size_t i = 0; i < texels; ++i) std::memcpy(&rgba[i * 4], pal[(px[i / 2] >> (i & 1) * 4) & 15].data(), 4);
    } else if (img.psm == kCT32) {
        need(img.bytes >= texels * 4, "page data");
        for (size_t i = 0; i < texels; ++i) {
            std::memcpy(&rgba[i * 4], px + i * 4, 3);
            rgba[i * 4 + 3] = alpha(px[i * 4 + 3]);
        }
    } else {
        throw std::runtime_error("fnc: page format " + std::to_string(img.psm));
    }

    gh3tex::Texture t;
    t.width = int(w);
    t.height = int(h);
    t.format = gfx::TexFormat::RGBA8;
    t.sourceFormat = img.psm == kT8 ? "PSMT8" : img.psm == kT4 ? "PSMT4" : "PSMCT32";
    t.levels.push_back(std::move(rgba));
    return t;
}

}  // namespace font
