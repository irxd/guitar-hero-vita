// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// texdump <PS2 disc image or folder> <out dir> [path-substring filter] [--all] [--list]
//   Decodes every texture on the disc (docs/ps2-textures.md): loose .img.ps2 / .tex.ps2 files and the
//   .img / .pimg / .tex / .stex members of every .pak.ps2. Prints counts per container and GS format,
//   and every failure. Only files whose path contains the filter (case-insensitive) are read.
//   BMPs (level 0) go to <out dir> when a filter is given or with --all; --all also writes every
//   mip level; --list prints every texture (name, size, mips, format). Exit 0 when nothing failed.
//   <out dir> holds decoded game art: keep it under extracted/ (git-ignored) or a scratch folder.
#include <SDL3/SDL.h>

#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "data/disc.h"
#include "data/pak.h"
#include "data/qbkey.h"
#include "data/texture.h"

namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string safeName(std::string s) {
    for (char& c : s)
        if (c == '/' || c == '\\' || c == ':' || c == ' ') c = '_';
    return s;
}

struct Stats {
    std::map<std::string, size_t> counts;  // "<container> <format>" -> textures
    size_t files = 0, textures = 0, unsupported = 0, failures = 0, written = 0, writeFail = 0;
};

class Dumper {
public:
    Dumper(std::string out, bool write, bool allLevels, bool list)
        : out_(std::move(out)), write_(write), allLevels_(allLevels), list_(list) {}
    Stats stats;

    void texture(const std::string& container, const std::string& name, const gh3tex::Texture& t) {
        ++stats.textures;
        ++stats.counts[container + " " + t.sourceFormat + (t.mips > 1 ? " +mips" : "")];
        if (list_)
            std::printf("  %s: %dx%d, %d mips, %s, key %08x %s\n", name.c_str(), t.width, t.height, t.mips,
                        t.sourceFormat.c_str(), t.key, qbkey::name(t.key).c_str());
        if (!t.supported) {
            ++stats.unsupported;
            std::printf("  unsupported: %s (%s)\n", name.c_str(), t.sourceFormat.c_str());
            return;
        }
        if (t.levels.empty() || int(t.levels.size()) != t.mips) {
            ++stats.failures;
            std::printf("  FAIL %s: %zu levels for %d mips\n", name.c_str(), t.levels.size(), t.mips);
            return;
        }
        if (!write_) return;
        for (int i = 0; i < (allLevels_ ? t.mips : 1); ++i) {
            const int w = std::max(1, t.width >> i), h = std::max(1, t.height >> i);
            if (t.levels[size_t(i)].size() != size_t(w) * size_t(h) * 4) {
                ++stats.failures;
                std::printf("  FAIL %s: level %d holds %zu bytes for %dx%d\n", name.c_str(), i, t.levels[size_t(i)].size(), w, h);
                continue;
            }
            std::string file = out_ + "/" + safeName(name);
            if (i) file += "_mip" + std::to_string(i);
            file += ".bmp";
            SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, const_cast<uint8_t*>(t.levels[size_t(i)].data()), w * 4);
            if (s && SDL_SaveBMP(s, file.c_str())) {
                ++stats.written;
            } else {
                ++stats.writeFail;
                std::printf("  cannot write %s: %s\n", file.c_str(), SDL_GetError());
            }
            SDL_DestroySurface(s);
        }
    }

    void img(const std::string& container, const std::string& name, const uint8_t* p, size_t n) {
        try {
            texture(container, name, gh3tex::decodeImg(p, n));
        } catch (const std::exception& e) {
            ++stats.failures;
            std::printf("  FAIL %s: %s\n", name.c_str(), e.what());
        }
    }
    void dict(const std::string& container, const std::string& name, const uint8_t* p, size_t n) {
        try {
            const std::vector<gh3tex::Texture> ts = gh3tex::decodeTexDict(p, n);
            for (size_t i = 0; i < ts.size(); ++i) {
                char suffix[32];
                std::snprintf(suffix, sizeof suffix, "_%02zu_%08x", i, ts[i].key);
                texture(container, name + suffix, ts[i]);
            }
        } catch (const std::exception& e) {
            ++stats.failures;
            std::printf("  FAIL %s: %s\n", name.c_str(), e.what());
        }
    }

private:
    std::string out_;
    bool write_, allLevels_, list_;
};

}  // namespace

int main(int argc, char** argv) {
    std::string discPath, outDir, filter;
    bool all = false, list = false;
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--all") all = true;
        else if (a == "--list") list = true;
        else pos.push_back(a);
    }
    if (pos.size() < 2 || pos.size() > 3) {
        std::fprintf(stderr, "usage: texdump <GH3 PS2 disc image (.iso) or folder> <out dir> [path-substring filter] [--all] [--list]\n");
        return 2;
    }
    discPath = pos[0], outDir = pos[1];
    if (pos.size() == 3) filter = lower(pos[2]);
    const bool write = all || !filter.empty();

    std::string error;
    auto disc = Disc::open(discPath, error);
    if (!disc) {
        std::printf("disc: %s\n", error.c_str());
        return 1;
    }
    disc->loadNames();
    if (write) {
        std::error_code ec;
        std::filesystem::create_directories(outDir, ec);
        if (ec) {
            std::printf("cannot create %s: %s\n", outDir.c_str(), ec.message().c_str());
            return 1;
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    Dumper d(outDir, write, all, list);
    const uint32_t tImg = qbkey::key(".img"), tPimg = qbkey::key(".pimg"), tTex = qbkey::key(".tex"), tStex = qbkey::key(".stex");
    for (const std::string& f : disc->list()) {
        const std::string lf = lower(f);
        if (!filter.empty() && lf.find(filter) == std::string::npos) continue;
        try {
            if (endsWith(lf, ".img.ps2")) {
                const Bytes b = disc->read(f);
                ++d.stats.files;
                d.img("img.ps2", f, b.data(), b.size());
            } else if (endsWith(lf, ".tex.ps2")) {
                const Bytes b = disc->read(f);
                ++d.stats.files;
                d.dict("tex.ps2", f, b.data(), b.size());
            } else if (endsWith(lf, ".pak.ps2")) {
                if (disc->size(f).value_or(0) < 64) {  // the 47-byte "Dummy file" stubs (song _gfx / _sfx)
                    char head[13] = {};
                    if (disc->size(f).value_or(0) >= 12) disc->readRange(f, 0, head, 12);
                    if (std::string(head) == "\\\\Dummy file") continue;
                }
                const Pak pak = Pak::load(*disc, f);
                for (size_t i = 0; i < pak.entries().size(); ++i) {
                    const PakEntry& e = pak.entries()[i];
                    const bool isImg = e.type == tImg || e.type == tPimg, isDict = e.type == tTex || e.type == tStex;
                    if (!isImg && !isDict) continue;
                    const char* ext = e.type == tImg ? "img" : e.type == tPimg ? "pimg" : e.type == tTex ? "tex" : "stex";
                    char idx[32];
                    std::snprintf(idx, sizeof idx, "#%u", unsigned(i));
                    const uint32_t k = e.name ? e.name : e.fullName;
                    const std::string name = f + idx + (k ? "_" + qbkey::name(k) : std::string()) + "." + ext;
                    auto [p, n] = pak.data(e);
                    ++d.stats.files;
                    if (isImg) d.img(std::string("pak ") + ext, name, p, n);
                    else d.dict(std::string("pak ") + ext, name, p, n);
                }
            }
        } catch (const std::exception& e) {
            ++d.stats.failures;
            std::printf("  FAIL %s: %s\n", f.c_str(), e.what());
        }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    std::printf("\ncontainer / GS format (texel format / CLUT format, \"as X\": uploaded as X):\n");
    for (const auto& [k, n] : d.stats.counts) std::printf("  %6zu  %s\n", n, k.c_str());
    std::printf("files %zu, textures %zu, unsupported %zu, failures %zu, BMPs written %zu (%zu failed), %.0f ms\n",
                d.stats.files, d.stats.textures, d.stats.unsupported, d.stats.failures, d.stats.written, d.stats.writeFail, ms);
    return d.stats.failures || d.stats.writeFail ? 1 : 0;
}
