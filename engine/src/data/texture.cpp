// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: PS2 texture formats (replaces the Xbox 360 decoder)
#include "data/texture.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

// GH3 PS2 textures (docs/ps2-textures.md) [C data: every texture on the disc].
//   .img / .pimg  version 4: a 0x60-byte header (GS TEX0 at 0x30), then one GIF
//                 packet for the CLUT and one for the texels, each a 0x60-byte
//                 A+D / IMAGE preamble followed by the data, uploaded in the
//                 texture's own pixel format (no pre-swizzle).
//   .tex / .stex  version 6 dictionary: VRAM groups, 0x40-byte texture records
//                 (key, TEX0, MIPTBP1/2, data offsets) and a DMA chain whose
//                 REF tags point into the data area. Texels and mips are often
//                 uploaded in a different GS format (8-bit and 4-bit data sent as
//                 PSMCT32 / PSMCT16), so they are pre-swizzled: we replay the
//                 uploads into a model of GS local memory and read the texture
//                 back in its own format.
// Output: RGBA8, palette expanded, PS2 alpha (0x80 = opaque) scaled to 0xFF.
namespace gh3tex {
namespace {

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("gh3 ps2 texture: " + what); }

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }

// GS pixel storage modes (PSM).
enum Psm : int {
    CT32 = 0x00, CT24 = 0x01, CT16 = 0x02, CT16S = 0x0A,
    T8 = 0x13, T4 = 0x14, T8H = 0x1B, T4HL = 0x24, T4HH = 0x2C,
};

const char* psmName(int psm) {
    switch (psm) {
    case CT32: return "CT32";
    case CT24: return "CT24";
    case CT16: return "CT16";
    case CT16S: return "CT16S";
    case T8: return "T8";
    case T4: return "T4";
    case T8H: return "T8H";
    case T4HL: return "T4HL";
    case T4HH: return "T4HH";
    default: return "?";
    }
}

// Bits per pixel of a transfer in this format (0: unknown).
int transferBits(int psm) {
    switch (psm) {
    case CT32: return 32;
    case CT24: return 24;
    case CT16: case CT16S: return 16;
    case T8: case T8H: return 8;
    case T4: case T4HL: case T4HH: return 4;
    default: return 0;
    }
}

struct Tex0 {
    int tbp = 0, tbw = 0, psm = 0, tw = 0, th = 0, tcc = 0, cbp = 0, cpsm = 0, csm = 0, csa = 0;
    explicit Tex0(uint64_t v) {
        tbp = int(v & 0x3FFF);
        tbw = int((v >> 14) & 0x3F);
        psm = int((v >> 20) & 0x3F);
        tw = int((v >> 26) & 0xF);
        th = int((v >> 30) & 0xF);
        tcc = int((v >> 34) & 1);
        cbp = int((v >> 37) & 0x3FFF);
        cpsm = int((v >> 51) & 0xF);
        csm = int((v >> 55) & 1);
        csa = int((v >> 56) & 0x1F);
    }
};

// One host -> local transfer (BITBLTBUF / TRXPOS / TRXREG and its data).
struct Transfer {
    int dbp = 0, dbw = 0, dpsm = 0, dx = 0, dy = 0, w = 0, h = 0;
    const uint8_t* data = nullptr;
    size_t size = 0;      // bytes supplied
    size_t fileOffset = 0;
};

// Texel i of a transfer's data, as the GS takes it (4-bit: low nibble first).
uint32_t texel(const Transfer& t, int bits, size_t i) {
    const uint8_t* p = t.data;
    switch (bits) {
    case 32: return le32(p + i * 4);
    case 24: return uint32_t(p[i * 3]) | uint32_t(p[i * 3 + 1]) << 8 | uint32_t(p[i * 3 + 2]) << 16;
    case 16: return uint32_t(p[i * 2]) | uint32_t(p[i * 2 + 1]) << 8;
    case 8: return p[i];
    case 4: return (p[i >> 1] >> ((i & 1) * 4)) & 15;
    default: fail("texel size");
    }
}

// ---------------------------------------------------------------------------
// GS local memory (4 MB) with the GS's swizzled page / block / column layouts
// (GS User's Manual, "Local memory"; the tables are the standard ones).

constexpr int kBlock32[4][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
constexpr int kBlock16[8][4] = {
    {0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15},
    {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
// kBlock8 == kBlock32, kBlock4 == kBlock16.

constexpr int kColumn32[8][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},     {2, 3, 6, 7, 10, 11, 14, 15},
    {16, 17, 20, 21, 24, 25, 28, 29}, {18, 19, 22, 23, 26, 27, 30, 31},
    {32, 33, 36, 37, 40, 41, 44, 45}, {34, 35, 38, 39, 42, 43, 46, 47},
    {48, 49, 52, 53, 56, 57, 60, 61}, {50, 51, 54, 55, 58, 59, 62, 63}};

constexpr int kColumn16[8][16] = {
    {0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27},
    {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31},
    {32, 34, 40, 42, 48, 50, 56, 58, 33, 35, 41, 43, 49, 51, 57, 59},
    {36, 38, 44, 46, 52, 54, 60, 62, 37, 39, 45, 47, 53, 55, 61, 63},
    {64, 66, 72, 74, 80, 82, 88, 90, 65, 67, 73, 75, 81, 83, 89, 91},
    {68, 70, 76, 78, 84, 86, 92, 94, 69, 71, 77, 79, 85, 87, 93, 95},
    {96, 98, 104, 106, 112, 114, 120, 122, 97, 99, 105, 107, 113, 115, 121, 123},
    {100, 102, 108, 110, 116, 118, 124, 126, 101, 103, 109, 111, 117, 119, 125, 127}};

// Columns 0 and 2 / 1 and 3 share a pattern (+128 / +256); built below.
struct ColumnTables {
    int t8[16][16];
    int t4[16][32];
    ColumnTables() {
        static constexpr int c8[4][16] = {
            {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
            {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
            {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
            {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31}};
        static constexpr int c8b[4][16] = {
            {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86},
            {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
            {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119},
            {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127}};
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) {
                const int col = y >> 2, r = y & 3;
                t8[y][x] = (col & 1 ? c8b[r][x] : c8[r][x]) + (col >> 1) * 128;
            }
        static constexpr int c4[4][32] = {
            {0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106,
             4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110},
            {16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122,
             20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126},
            {65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43,
             69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47},
            {81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59,
             85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63}};
        static constexpr int c4b[4][32] = {
            {192, 200, 224, 232, 128, 136, 160, 168, 194, 202, 226, 234, 130, 138, 162, 170,
             196, 204, 228, 236, 132, 140, 164, 172, 198, 206, 230, 238, 134, 142, 166, 174},
            {208, 216, 240, 248, 144, 152, 176, 184, 210, 218, 242, 250, 146, 154, 178, 186,
             212, 220, 244, 252, 148, 156, 180, 188, 214, 222, 246, 254, 150, 158, 182, 190},
            {129, 137, 161, 169, 193, 201, 225, 233, 131, 139, 163, 171, 195, 203, 227, 235,
             133, 141, 165, 173, 197, 205, 229, 237, 135, 143, 167, 175, 199, 207, 231, 239},
            {145, 153, 177, 185, 209, 217, 241, 249, 147, 155, 179, 187, 211, 219, 243, 251,
             149, 157, 181, 189, 213, 221, 245, 253, 151, 159, 183, 191, 215, 223, 247, 255}};
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 32; ++x) {
                const int col = y >> 2, r = y & 3;
                t4[y][x] = (col & 1 ? c4b[r][x] : c4[r][x]) + (col >> 1) * 256;
            }
    }
};
const ColumnTables& columns() {
    static const ColumnTables t;
    return t;
}

class GsMemory {
public:
    static constexpr uint32_t kWords = 1u << 20;  // 4 MB
    GsMemory() : mem_(kWords, 0) {}

    // Word / halfword / byte / nibble addresses (bp in 256-byte blocks, bw in 64-pixel units).
    static uint32_t addr32(int bp, int bw, int x, int y) {
        const uint32_t page = uint32_t((y >> 5) * bw + (x >> 6));
        const uint32_t block = uint32_t(bp) + page * 32 + uint32_t(kBlock32[(y >> 3) & 3][(x >> 3) & 7]);
        return ((block << 6) + uint32_t(kColumn32[y & 7][x & 7])) & (kWords - 1);
    }
    static uint32_t addr16(int bp, int bw, int x, int y) {
        const uint32_t page = uint32_t((y >> 6) * bw + (x >> 6));
        const uint32_t block = uint32_t(bp) + page * 32 + uint32_t(kBlock16[(y >> 3) & 7][(x >> 4) & 3]);
        return ((block << 7) + uint32_t(kColumn16[y & 7][x & 15])) & (kWords * 2 - 1);
    }
    static uint32_t addr8(int bp, int bw, int x, int y) {
        const int pagesAcross = std::max(1, bw >> 1);
        const uint32_t page = uint32_t((y >> 6) * pagesAcross + (x >> 7));
        const uint32_t block = uint32_t(bp) + page * 32 + uint32_t(kBlock32[(y >> 4) & 3][(x >> 4) & 7]);
        return ((block << 8) + uint32_t(columns().t8[y & 15][x & 15])) & (kWords * 4 - 1);
    }
    static uint32_t addr4(int bp, int bw, int x, int y) {
        const int pagesAcross = std::max(1, bw >> 1);
        const uint32_t page = uint32_t((y >> 7) * pagesAcross + (x >> 7));
        const uint32_t block = uint32_t(bp) + page * 32 + uint32_t(kBlock16[(y >> 4) & 7][(x >> 5) & 3]);
        return ((block << 9) + uint32_t(columns().t4[y & 15][x & 31])) & (kWords * 8 - 1);
    }

    void write(int psm, int bp, int bw, int x, int y, uint32_t v) {
        switch (psm) {
        case CT32: mem_[addr32(bp, bw, x, y)] = v; break;
        case CT24: { uint32_t& w = mem_[addr32(bp, bw, x, y)]; w = (w & 0xFF000000u) | (v & 0xFFFFFFu); break; }
        case CT16: case CT16S: half()[addr16(bp, bw, x, y)] = uint16_t(v); break;
        case T8: bytes()[addr8(bp, bw, x, y)] = uint8_t(v); break;
        case T8H: { uint32_t& w = mem_[addr32(bp, bw, x, y)]; w = (w & 0x00FFFFFFu) | (v & 0xFF) << 24; break; }
        case T4: {
            const uint32_t a = addr4(bp, bw, x, y);
            uint8_t& b = bytes()[a >> 1];
            b = (a & 1) ? uint8_t((b & 0x0F) | (v & 15) << 4) : uint8_t((b & 0xF0) | (v & 15));
            break;
        }
        case T4HL: { uint32_t& w = mem_[addr32(bp, bw, x, y)]; w = (w & 0xF0FFFFFFu) | (v & 15) << 24; break; }
        case T4HH: { uint32_t& w = mem_[addr32(bp, bw, x, y)]; w = (w & 0x0FFFFFFFu) | (v & 15) << 28; break; }
        default: fail(std::string("write in GS format ") + std::to_string(psm));
        }
    }
    uint32_t read(int psm, int bp, int bw, int x, int y) const {
        switch (psm) {
        case CT32: return mem_[addr32(bp, bw, x, y)];
        case CT24: return mem_[addr32(bp, bw, x, y)] & 0xFFFFFFu;
        case CT16: case CT16S: return chalf()[addr16(bp, bw, x, y)];
        case T8: return cbytes()[addr8(bp, bw, x, y)];
        case T8H: return mem_[addr32(bp, bw, x, y)] >> 24;
        case T4: { const uint32_t a = addr4(bp, bw, x, y); return (cbytes()[a >> 1] >> ((a & 1) * 4)) & 15; }
        case T4HL: return (mem_[addr32(bp, bw, x, y)] >> 24) & 15;
        case T4HH: return mem_[addr32(bp, bw, x, y)] >> 28;
        default: fail(std::string("read in GS format ") + std::to_string(psm));
        }
    }

    // Replays one transfer (pixels in row order from (dx, dy), as the GS takes them).
    void upload(const Transfer& t) {
        const int bits = transferBits(t.dpsm);
        if (!bits) fail(std::string("upload in GS format ") + std::to_string(t.dpsm));
        const size_t pixels = std::min(size_t(t.w) * size_t(t.h), t.size * 8 / size_t(bits));
        if (t.w <= 0) return;
        for (size_t i = 0; i < pixels; ++i) {
            const int x = t.dx + int(i % size_t(t.w)), y = t.dy + int(i / size_t(t.w));
            write(t.dpsm, t.dbp, t.dbw, x, y, texel(t, bits, i));
        }
    }

private:
    uint16_t* half() { return reinterpret_cast<uint16_t*>(mem_.data()); }
    uint8_t* bytes() { return reinterpret_cast<uint8_t*>(mem_.data()); }
    const uint16_t* chalf() const { return reinterpret_cast<const uint16_t*>(mem_.data()); }
    const uint8_t* cbytes() const { return reinterpret_cast<const uint8_t*>(mem_.data()); }
    std::vector<uint32_t> mem_;
};

// ---------------------------------------------------------------------------
// Colours

uint8_t alpha80(uint32_t a) { return uint8_t(a >= 0x80 ? 255 : (a * 255 + 64) / 128); }

// One GS colour (CT32 / CT24 / CT16) as RGBA8 bytes packed little-endian (R first).
uint32_t toRgba(int psm, uint32_t v) {
    switch (psm) {
    case CT32: return (v & 0xFFFFFFu) | uint32_t(alpha80(v >> 24)) << 24;
    case CT24: return (v & 0xFFFFFFu) | 0xFF000000u;
    case CT16: case CT16S: {
        const uint32_t r = v & 31, g = (v >> 5) & 31, b = (v >> 10) & 31;
        // Opaque whatever bit 15 says: every 16-bit CLUT entry on the disc has it set and every
        // direct 16-bit texel has it clear (loading screens), both drawn opaque [C data; TEXA not read].
        const uint32_t a = 255;
        return (r << 3 | r >> 2) | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) << 16 | a << 24;
    }
    default: fail(std::string("colour format ") + std::to_string(psm));
    }
}

// The CLUT as RGBA8, indexed by texel value (CSM1: the GS's 8-entry column swap for 256 entries).
std::vector<uint32_t> readClut(const GsMemory& gs, const Tex0& t, int entries) {
    std::vector<uint32_t> pal(size_t(entries), 0);
    if (t.csm != 0) fail("CSM2 CLUT");
    if (t.cpsm != CT32 && t.cpsm != CT16 && t.cpsm != CT16S) fail(std::string("CLUT format ") + psmName(t.cpsm));
    for (int i = 0; i < entries; ++i) {
        const int j = (entries == 16 ? t.csa * 16 : 0) + i;
        const int x = (j & 7) | ((j & 0x10) >> 1), y = ((j >> 5) << 1) | ((j >> 3) & 1);
        pal[size_t(i)] = toRgba(t.cpsm, gs.read(t.cpsm, t.cbp, 1, x, y));
    }
    return pal;
}

// One level (w x h from the buffer at bp / bw) as RGBA8.
Bytes readLevel(const GsMemory& gs, const Tex0& t, int bp, int bw, int w, int h, const std::vector<uint32_t>& pal) {
    Bytes out(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint32_t v = gs.read(t.psm, bp, bw, x, y);
            const uint32_t c = pal.empty() ? toRgba(t.psm, v) : pal[v & uint32_t(pal.size() - 1)];
            std::memcpy(&out[(size_t(y) * size_t(w) + size_t(x)) * 4], &c, 4);
        }
    return out;
}

bool indexed(int psm) { return psm == T8 || psm == T8H || psm == T4 || psm == T4HL || psm == T4HH; }
bool knownTexFormat(int psm) {
    return psm == CT32 || psm == CT24 || psm == CT16 || psm == CT16S || indexed(psm);
}

std::string describe(const Tex0& t, int uploadPsm) {
    std::string s = psmName(t.psm);
    if (indexed(t.psm)) s += std::string("/") + psmName(t.cpsm);
    if (uploadPsm >= 0 && uploadPsm != t.psm) s += std::string(" as ") + psmName(uploadPsm);
    return s;
}

// Decodes the texture from transfers already replayed into `gs`.
void readTexture(Texture& out, const GsMemory& gs, const Tex0& t, int w, int h, const int (*mipBuf)[2], int mips) {
    std::vector<uint32_t> pal;
    if (indexed(t.psm)) pal = readClut(gs, t, (t.psm == T8 || t.psm == T8H) ? 256 : 16);
    out.width = w, out.height = h, out.mips = mips;
    out.levels.clear();
    for (int i = 0; i < mips; ++i) {
        const int lw = std::max(1, w >> i), lh = std::max(1, h >> i);
        const int bp = i ? mipBuf[i - 1][0] : t.tbp, bw = i ? mipBuf[i - 1][1] : t.tbw;
        out.levels.push_back(readLevel(gs, t, bp, bw, lw, lh, pal));
    }
}

// The A+D registers of a GIF packet at `p` (an A+D tag of n registers, then an IMAGE tag).
// Returns the transfer described (without data) and the IMAGE tag's qword count.
Transfer parseUploadPacket(const uint8_t* p, size_t avail, size_t& imageQwords, size_t& headerBytes) {
    if (avail < 16) fail("GIF packet outside the file");
    const uint64_t tag = le64(p);
    const int nloop = int(tag & 0x7FFF), flg = int((tag >> 58) & 3), nreg = int((tag >> 60) & 0xF);
    if (flg != 0 || nreg != 1 || (le64(p + 8) & 0xF) != 0xE || nloop > 8) fail("unexpected GIF tag (want A+D)");
    if (avail < size_t(nloop + 2) * 16) fail("GIF packet outside the file");
    Transfer t;
    for (int i = 0; i < nloop; ++i) {
        const uint64_t v = le64(p + 16 + i * 16);
        const int reg = int(le64(p + 24 + i * 16) & 0xFF);
        if (reg == 0x50) {  // BITBLTBUF
            t.dbp = int((v >> 32) & 0x3FFF), t.dbw = int((v >> 48) & 0x3F), t.dpsm = int((v >> 56) & 0x3F);
        } else if (reg == 0x51) {  // TRXPOS
            t.dx = int((v >> 32) & 0x7FF), t.dy = int((v >> 48) & 0x7FF);
            if (v >> 59) fail("TRXPOS direction bits");
        } else if (reg == 0x52) {  // TRXREG
            t.w = int(v & 0xFFF), t.h = int((v >> 32) & 0xFFF);
        }
    }
    const uint8_t* img = p + 16 + size_t(nloop) * 16;
    const uint64_t itag = le64(img);
    if (((itag >> 58) & 3) != 2) fail("unexpected GIF tag (want IMAGE)");
    imageQwords = size_t(itag & 0x7FFF);
    headerBytes = 32 + size_t(nloop) * 16;
    return t;
}

// .img pictures are stored bottom row first (the engine's V runs up): the GH3 logo and its
// "TM" decode upside down otherwise, and no header field or TRXPOS direction marks it
// [C: logo_gh3_lor_256, menu_main_illustrations, boot screens]. gd04 wants the top row first.
void flipRows(Texture& t) {
    if (t.levels.empty() || t.width <= 0 || t.height <= 1) return;
    Bytes& b = t.levels[0];
    const size_t row = b.size() / size_t(t.height);
    Bytes tmp(row);
    for (int y = 0; y < t.height / 2; ++y) {
        uint8_t* a = b.data() + size_t(y) * row;
        uint8_t* z = b.data() + size_t(t.height - 1 - y) * row;
        std::memcpy(tmp.data(), a, row);
        std::memcpy(a, z, row);
        std::memcpy(z, tmp.data(), row);
    }
}

}  // namespace

std::vector<gfx::TexLevel> Texture::texLevels() const {
    std::vector<gfx::TexLevel> v;
    v.reserve(levels.size());
    for (const Bytes& b : levels) v.push_back({b.data(), b.size()});
    return v;
}

// ---------------------------------------------------------------------------
// .img / .pimg (version 4)
//
// Header (little-endian u32 unless noted):
//   0x00 version 4          0x04 name key: qbkey("<name>.img.ps2")  0x08 0x400 or 0
//   0x14 texel packet       0x18 CLUT packet (0x60)                0x1C texel bytes
//   0x20 CLUT bytes         0x24 end of texels                     0x28 file size
//   0x30 u64 GS TEX0        0x38 u64 0x61 (TEX1 register number?)
//   0x40 u32 ?              0x44 u32 ?                              0x48 u16 width, height (original)
//   0x4C u16 texel bytes / 256   0x4E u16 4 (palettised) or 0       0x50 u16 x2 (GS addresses)
// Each packet: A+D tag + BITBLTBUF/TRXPOS/TRXREG/TRXDIR + IMAGE tag (0x60 bytes),
// then the data (the IMAGE tag's count may be 0 for big textures: the data follows raw).
Texture decodeImg(const uint8_t* data, size_t size) {
    constexpr size_t kHeader = 0x60, kPreamble = 0x60;
    if (size < kHeader) fail("short .img");
    if (le32(data) != 4) fail("unknown .img version " + std::to_string(le32(data)));
    Texture out;
    // Pak .img entries carry no name key on the PS2; this is the only name: qbkey("<name>.img.ps2"),
    // i.e. the script's qbkey("<name>") with the CRC continued over ".img.ps2" [C data].
    out.key = le32(data + 4);
    const Tex0 t(le64(data + 0x30));
    const uint32_t pixPacket = le32(data + 0x14), clutPacket = le32(data + 0x18);
    const uint32_t pixBytes = le32(data + 0x1C), clutBytes = le32(data + 0x20);
    const int hdrW = data[0x48] | data[0x49] << 8, hdrH = data[0x4A] | data[0x4B] << 8;
    out.sourceFormat = describe(t, -1);
    if (!knownTexFormat(t.psm)) {
        out.supported = false;
        SDL_Log("gh3tex: .img in GS format %d (%s): not supported", t.psm, psmName(t.psm));
        return out;
    }
    auto packet = [&](uint32_t off, uint32_t bytes) {
        if (size_t(off) + kPreamble > size) fail(".img packet outside the file");
        size_t q = 0, hb = 0;
        Transfer tr = parseUploadPacket(data + off, size - off, q, hb);
        if (hb != kPreamble) fail(".img packet preamble size");
        tr.fileOffset = off + kPreamble;
        if (tr.fileOffset + bytes > size) fail(".img data outside the file");
        tr.data = data + tr.fileOffset;
        tr.size = bytes;
        return tr;
    };
    Transfer pix = packet(pixPacket, pixBytes);
    const int bits = transferBits(pix.dpsm);
    if (!bits) fail(".img texel upload in GS format " + std::to_string(pix.dpsm));
    const int texW = 1 << t.tw, texH = 1 << t.th;
    int w = hdrW > 0 ? std::min(hdrW, texW) : texW, h = hdrH > 0 ? std::min(hdrH, texH) : texH;
    out.sourceFormat = describe(t, pix.dpsm);
    Transfer clut;
    if (indexed(t.psm)) {
        if (!clutBytes) fail(".img: palettised without a CLUT");
        clut = packet(clutPacket, clutBytes);
    }
    const int entries = !indexed(t.psm) ? 0 : (t.psm == T8 || t.psm == T8H) ? 256 : 16;

    // Every .img on the disc uploads its texels and CLUT in their own formats at TEX0's
    // addresses: the data is linear and is read directly. Anything else goes through GS memory.
    const bool linear = pix.dpsm == t.psm && pix.dbp == t.tbp && !pix.dx && !pix.dy &&
                        (!entries || (clut.dpsm == t.cpsm && clut.dbp == t.cbp && !clut.dx && !clut.dy && t.csm == 0));
    if (!linear) {
        GsMemory gs;
        if (entries) gs.upload(clut);
        gs.upload(pix);
        readTexture(out, gs, t, w, h, nullptr, 1);
        flipRows(out);
        return out;
    }
    int rowW = pix.w;
    // Full-screen pictures (640x480 / 640x448: boot and legal screens) carry more texels than
    // TEX0 / TRXREG describe: the data is the header's width x height [C data, 9 files].
    if (hdrW > 0 && hdrH > 0 && size_t(hdrW) * size_t(hdrH) * size_t(bits) / 8 == pixBytes &&
        size_t(pix.w) * size_t(pix.h) * size_t(bits) / 8 != pixBytes)
        rowW = w = hdrW, h = hdrH;
    if (size_t(rowW) * size_t(h) * size_t(bits) / 8 > pixBytes) fail(".img: fewer texels than the image needs");
    std::vector<uint32_t> pal(static_cast<size_t>(entries));
    const int clutBits = entries ? transferBits(clut.dpsm) : 0;
    for (int i = 0; i < entries; ++i) {
        const int j = (entries == 16 ? t.csa * 16 : 0) + i;
        const int x = (j & 7) | ((j & 0x10) >> 1), y = ((j >> 5) << 1) | ((j >> 3) & 1);
        const size_t k = size_t(y) * size_t(clut.w) + size_t(x);
        if ((k + 1) * size_t(clutBits) / 8 > clut.size) fail(".img: CLUT too small");
        pal[size_t(i)] = toRgba(t.cpsm, texel(clut, clutBits, k));
    }
    out.levels.assign(1, Bytes(size_t(w) * size_t(h) * 4));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint32_t v = texel(pix, bits, size_t(y) * size_t(rowW) + size_t(x));
            const uint32_t c = entries ? pal[v & uint32_t(entries - 1)] : toRgba(t.psm, v);
            std::memcpy(&out.levels[0][(size_t(y) * size_t(w) + size_t(x)) * 4], &c, 4);
        }
    out.width = w, out.height = h, out.mips = 1;
    flipRows(out);
    return out;
}


// ---------------------------------------------------------------------------
// .tex / .stex dictionaries (version 6)
//
//   0x00 u16 6, u16 group count, u32 texture count, u32 DMA chain offset, u32 data offset
//   0x10 groups, 0x50 bytes each: +0x04 f32, +0x08 group key, +0x3C texture count,
//        +0x40 first texture index (textures uploaded to VRAM together)
//   then texture records, 0x40 bytes each:
//        +0x00 texture key (name checksum)   +0x04 group key
//        +0x08 mip count - 1                 +0x0C flags
//        +0x10 u64 TEX0   +0x18 u64 MIPTBP1   +0x20 u64 MIPTBP2
//        +0x28 texel offset, +0x2C texel bytes (all levels), +0x30 CLUT offset, +0x34 CLUT bytes
//        (offsets from the data area)   +0x38 DMA offset of the texture's IMAGE tag   +0x3C flags
//   DMA chain: CNT tags carrying VIF DIRECT GIF packets (A+D BITBLTBUF/TRXPOS/TRXREG/TRXDIR +
//   IMAGE tag), each followed by a REF tag to the data (address 0xEB000000 | offset | 0xA).
std::vector<Texture> decodeTexDict(const uint8_t* data, size_t size) {
    if (size < 0x10) fail("short .tex");
    const uint16_t version = uint16_t(data[0] | data[1] << 8), groups = uint16_t(data[2] | data[3] << 8);
    if (version != 6) fail("unknown .tex version " + std::to_string(version));
    const uint32_t count = le32(data + 4), chain = le32(data + 8), dataOff = le32(data + 12);
    const size_t records = 0x10 + size_t(groups) * 0x50;
    if (records + size_t(count) * 0x40 > size || chain > size || dataOff > size || chain > dataOff) fail(".tex tables outside the file");

    // Walk the DMA chain once, collecting every transfer with its data.
    std::vector<Transfer> transfers;
    {
        size_t pos = chain;
        bool pending = false;  // an IMAGE tag waits for its REF data
        Transfer cur;
        size_t want = 0;
        while (pos + 16 <= dataOff) {
            const uint32_t lo = le32(data + pos), addr = le32(data + pos + 4);
            const uint32_t vif1 = le32(data + pos + 12);
            const int id = int((lo >> 28) & 7);
            const size_t qwc = lo & 0xFFFF;
            pos += 16;
            const bool direct = (vif1 >> 24) == 0x50 || (vif1 >> 24) == 0x51;
            if (id == 1) {  // CNT: payload inline
                if (pos + qwc * 16 > dataOff) fail(".tex DMA CNT outside the chain");
                if (direct && qwc) {
                    // A+D upload setup + IMAGE tag, or (at the end of a group) other A+D state.
                    const uint64_t tag = le64(data + pos);
                    const int reg0 = int(le64(data + pos + 24) & 0xFF);
                    if (((tag >> 58) & 3) == 0 && (tag & 0x7FFF) >= 3 && reg0 == 0x50) {
                        size_t q = 0, hb = 0;
                        cur = parseUploadPacket(data + pos, qwc * 16, q, hb);
                        if (hb == qwc * 16) {
                            pending = true, want = q;
                        } else if (hb + q * 16 == qwc * 16) {  // data inline
                            cur.fileOffset = pos + hb, cur.data = data + cur.fileOffset, cur.size = q * 16;
                            transfers.push_back(cur);
                        } else {
                            fail(".tex DMA packet layout");
                        }
                    }
                }
                pos += qwc * 16;
            } else if (id == 3) {  // REF: payload in the data area
                if (!direct) continue;
                if (!pending) fail(".tex REF without an IMAGE tag");
                if (qwc != want) fail(".tex REF size differs from its IMAGE tag");
                if ((addr >> 24) != 0xEB || (addr & 0xF) != 0xA) fail(".tex REF address form");
                const size_t off = dataOff + (addr & 0x00FFFFF0u);
                if (off + qwc * 16 > size) fail(".tex REF data outside the file");
                cur.fileOffset = off, cur.data = data + off, cur.size = qwc * 16;
                transfers.push_back(cur);
                pending = false;
            } else if (id == 6 || id == 0 || id == 7) {  // RET / REFE / END: a group's chain ends
                if (pos + qwc * 16 > dataOff) break;
                pos += qwc * 16;
            } else {
                fail(".tex DMA tag id " + std::to_string(id));
            }
        }
    }

    std::vector<Texture> out;
    out.reserve(count);
    GsMemory gs;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* r = data + records + size_t(i) * 0x40;
        Texture tex;
        tex.key = le32(r);
        const int mips = int(le32(r + 8)) + 1;
        const Tex0 t(le64(r + 0x10));
        const uint64_t m1 = le64(r + 0x18), m2 = le64(r + 0x20);
        const size_t po = dataOff + le32(r + 0x28), ps = le32(r + 0x2C);
        const size_t co = dataOff + le32(r + 0x30), cs = le32(r + 0x34);
        tex.sourceFormat = describe(t, -1);
        if (!knownTexFormat(t.psm) || mips < 1 || mips > 7) {
            tex.supported = false;
            SDL_Log("gh3tex: .tex texture %08x: GS format %d (%s), %d mips: not supported", tex.key, t.psm, psmName(t.psm), mips);
            out.push_back(std::move(tex));
            continue;
        }
        int mipBuf[6][2];
        for (int k = 0; k < 3; ++k) {
            mipBuf[k][0] = int((m1 >> (k * 20)) & 0x3FFF), mipBuf[k][1] = int((m1 >> (k * 20 + 14)) & 0x3F);
            mipBuf[k + 3][0] = int((m2 >> (k * 20)) & 0x3FFF), mipBuf[k + 3][1] = int((m2 >> (k * 20 + 14)) & 0x3F);
        }
        int pixPsm = -1, uploads = 0;
        for (const Transfer& tr : transfers) {
            const bool inPix = tr.fileOffset >= po && tr.fileOffset < po + ps;
            const bool inClut = cs && tr.fileOffset >= co && tr.fileOffset < co + cs;
            if (!inPix && !inClut) continue;
            gs.upload(tr);
            ++uploads;
            if (inPix && tr.fileOffset == po) pixPsm = tr.dpsm;
        }
        if (!uploads || pixPsm < 0) fail(".tex texture without uploads");
        tex.sourceFormat = describe(t, pixPsm);
        readTexture(tex, gs, t, 1 << t.tw, 1 << t.th, mipBuf, mips);
        out.push_back(std::move(tex));
    }
    return out;
}

}  // namespace gh3tex
