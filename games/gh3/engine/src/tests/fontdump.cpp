// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// fontdump <PS2 disc image or folder> <out dir>: finds every font (.fnc pak member) on the disc,
// prints its metrics and glyph count, and writes into <out dir> (keep it under extracted/: the
// images are game art):
//   <name>_page.bmp    the glyph page over a dark background;
//   <name>_sample.bmp  "GUITAR HERO III  Quick Play 0123456789 !?" laid out with the font's
//                      metrics the way gd04's UI draws text (the buttons font: its button glyphs),
//                      with grey lines at the line's top and bottom.
// Exit 0 when at least one font was found and every font parsed and decoded.
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "data/disc.h"
#include "data/font.h"
#include "data/pak.h"
#include "data/qbkey.h"

namespace {

struct Image {
    int w = 0, h = 0;
    std::vector<std::array<uint8_t, 3>> px;
    Image(int w_, int h_, std::array<uint8_t, 3> bg) : w(w_), h(h_), px(size_t(w_) * size_t(h_), bg) {}
    void blend(int x, int y, const uint8_t* rgba) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        auto& p = px[size_t(y) * size_t(w) + size_t(x)];
        for (int c = 0; c < 3; ++c) p[c] = uint8_t((rgba[c] * rgba[3] + p[c] * (255 - rgba[3])) / 255);
    }
    void hline(int y, std::array<uint8_t, 3> c) {
        if (y < 0 || y >= h) return;
        for (int x = 0; x < w; ++x) px[size_t(y) * size_t(w) + size_t(x)] = c;
    }
};

bool writeBmp(const std::string& path, const Image& im) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t row = (uint32_t(im.w) * 3 + 3) & ~3u, dataSize = row * uint32_t(im.h);
    uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int at, uint32_t v) {
        for (int i = 0; i < 4; ++i) hdr[at + i] = uint8_t(v >> (8 * i));
    };
    put32(2, 54 + dataSize);
    put32(10, 54);
    put32(14, 40);
    put32(18, uint32_t(im.w));
    put32(22, uint32_t(im.h));
    hdr[26] = 1;
    hdr[28] = 24;
    put32(34, dataSize);
    std::fwrite(hdr, 1, sizeof hdr, f);
    std::vector<uint8_t> line(row, 0);
    for (int y = im.h - 1; y >= 0; --y) {
        for (int x = 0; x < im.w; ++x) {
            const auto& p = im.px[size_t(y) * size_t(im.w) + size_t(x)];
            line[size_t(x) * 3] = p[2], line[size_t(x) * 3 + 1] = p[1], line[size_t(x) * 3 + 2] = p[0];
        }
        std::fwrite(line.data(), 1, row, f);
    }
    return std::fclose(f) == 0;
}

constexpr std::array<uint8_t, 3> kBg{40, 40, 90};

// Draws a glyph with its top-left at (x0, y0), nearest texel.
void drawGlyph(Image& im, const gh3tex::Texture& t, const font::Glyph& g, float x0, float y0) {
    const int gw = int(std::lround(g.width)), gh = int(std::lround(g.height));
    const float tx = g.u0 * float(t.width), ty = g.v0 * float(t.height);
    const float sx = gw ? (g.u1 - g.u0) * float(t.width) / float(gw) : 0.0f, sy = gh ? (g.v1 - g.v0) * float(t.height) / float(gh) : 0.0f;
    const int ox = int(std::lround(x0)), oy = int(std::lround(y0));
    for (int y = 0; y < gh; ++y)
        for (int x = 0; x < gw; ++x) {
            const int u = std::clamp(int(tx + (float(x) + 0.5f) * sx), 0, t.width - 1);
            const int v = std::clamp(int(ty + (float(y) + 0.5f) * sy), 0, t.height - 1);
            im.blend(ox + x, oy + y, &t.levels[0][(size_t(v) * size_t(t.width) + size_t(u)) * 4]);
        }
}

// gd04's layout (ui_system.cpp, drawText of a TextElement): x0 = pen - x offset - bearing,
// top = line top + lineHeight - (height - baseline) - vShift, next pen = x0 + width + advance
// adjust + tracking; a space moves the pen by spaceWidth - bearing + tracking.
Image sample(const font::Font& f, const gh3tex::Texture& t, const std::u16string& text, const std::vector<const font::Glyph*>& buttons) {
    const int margin = 8, lineTop = 12;
    float width = 0;
    for (char16_t c : text) width += c == u' ' ? f.spaceWidth - float(f.bearing) + float(f.tracking) : f.glyphFor(c).width + float(f.tracking);
    for (const font::Glyph* g : buttons) width += g->width + 4;
    Image im(int(width) + 2 * margin, int(f.lineHeight * 1.6f) + 2 * lineTop, kBg);
    im.hline(lineTop - 1, {110, 110, 110});
    im.hline(lineTop + int(std::lround(f.lineHeight)), {110, 110, 110});
    float pen = float(margin);
    auto put = [&](const font::Glyph& g, float extra) {
        const float x0 = pen - float(g.xOffset) - float(f.bearing);
        const float y0 = float(lineTop) + f.lineHeight - (g.height - g.baseline) - float(f.vShift);
        drawGlyph(im, t, g, x0, y0);
        pen = x0 + g.width + float(g.advanceAdjust) + float(f.tracking) + extra;
    };
    for (char16_t c : text) {
        if (c == u' ') pen += f.spaceWidth - float(f.bearing) + float(f.tracking);
        else put(f.glyphFor(c), 0);
    }
    for (const font::Glyph* g : buttons) put(*g, 4);
    return im;
}

bool endsWithNoCase(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i])) != suffix[i]) return false;
    return true;
}

// Does the pak's header (the .pak.ps2 file alone) list a member of this type?
bool listsType(const Bytes& h, uint32_t type) {
    auto le32 = [&](size_t p) { return uint32_t(h[p]) | uint32_t(h[p + 1]) << 8 | uint32_t(h[p + 2]) << 16 | uint32_t(h[p + 3]) << 24; };
    for (size_t pos = 0; pos + 32 <= h.size();) {
        const uint32_t t = le32(pos);
        if (t == type) return true;
        if (t == qbkey::key(".last") || t == qbkey::key("last")) return false;
        pos += (le32(pos + 28) & 0x20) ? 192 : 32;
    }
    return false;
}

// The font's own name: the pak entry's key (the PS2 sets only pakName for fonts).
std::string fontName(uint32_t k) {
    for (const char* n : {"text_a4", "fontgrid_title_gh3", "num_a7", "num_a9", "buttonsps2"})
        if (qbkey::key(n) == k) return n;
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08x", k);
    return buf;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: fontdump <PS2 disc image or folder> <out dir>\n");
        return 2;
    }
    std::string err;
    auto disc = Disc::open(argv[1], err);
    if (!disc) {
        std::fprintf(stderr, "fontdump: %s\n", err.c_str());
        return 1;
    }
    const std::string out = argv[2];
    const uint32_t kFnc = qbkey::key(".fnc");
    const std::u16string text = u"GUITAR HERO III  Quick Play 0123456789 !?";
    int found = 0, failed = 0;
    for (const std::string& path : disc->list()) {
        if (!endsWithNoCase(path, ".pak.ps2")) continue;
        try {
            if (!listsType(disc->read(path), kFnc)) continue;
        } catch (const std::exception& ex) {
            std::printf("%s: FAILED to read: %s\n", path.c_str(), ex.what());
            ++failed;
            continue;
        }
        try {
            const Pak pak = Pak::load(*disc, path);
            std::vector<size_t> seen;  // Pak lists text_a4 twice (also as text_a1)
            for (const PakEntry& e : pak.entries()) {
                // Pak presents .fnc members as .fnt (for gd04's UI).
                if (e.type != qbkey::key(".fnt") || std::find(seen.begin(), seen.end(), e.dataOffset()) != seen.end()) continue;
                seen.push_back(e.dataOffset());
                ++found;
                const std::string name = fontName(e.pakName ? e.pakName : e.name);
                try {
                    auto [p, n] = pak.data(e);
                    const font::Font f = font::parseFont(p, n);
                    const gh3tex::Texture t = font::decodeFontTexture(f, p, n);
                    size_t mapped = 0;
                    for (size_t c = 33; c < 256; ++c) mapped += f.charMap[c] != 0;
                    size_t buttons = 0;
                    for (uint16_t b : f.buttonMap) buttons += b != 0;
                    std::printf("%s: %s (%zu bytes): %zu glyphs, page %dx%d %s, line height %.2f, vShift %d, space %.2f, "
                                "chars mapped %zu, buttons %zu\n",
                                path.c_str(), name.c_str(), n, f.glyphs.size(), t.width, t.height, t.sourceFormat.c_str(),
                                double(f.lineHeight), f.vShift, double(f.spaceWidth), mapped, buttons);
                    Image page(t.width, t.height, kBg);
                    for (int y = 0; y < t.height; ++y)
                        for (int x = 0; x < t.width; ++x) page.blend(x, y, &t.levels[0][(size_t(y) * size_t(t.width) + size_t(x)) * 4]);
                    std::vector<const font::Glyph*> btn;
                    const bool isButtons = mapped == 0 && buttons > 0;  // no characters, only button glyphs
                    if (isButtons)
                        for (size_t i = 0; i < f.buttonMap.size(); ++i)
                            if (i == 0 || f.buttonMap[i]) btn.push_back(&f.button(i));
                    const Image s = sample(f, t, isButtons ? std::u16string() : text, btn);
                    if (!writeBmp(out + "/" + name + "_page.bmp", page) || !writeBmp(out + "/" + name + "_sample.bmp", s))
                        throw std::runtime_error("cannot write into " + out);
                } catch (const std::exception& ex) {
                    ++failed;
                    std::printf("%s: %s: FAILED: %s\n", path.c_str(), name.c_str(), ex.what());
                }
            }
        } catch (const std::exception& ex) {
            ++failed;
            std::printf("%s: FAILED: %s\n", path.c_str(), ex.what());
        }
    }
    std::printf("fonts %d, failed %d\n", found, failed);
    return found > 0 && failed == 0 ? 0 : 1;
}
