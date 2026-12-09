// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: PS2 paks (.pak.ps2 / .pab.ps2,
// little-endian, optional 160-byte path after an entry); find() falls back to the entry's path.
#include "data/pak.h"

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <cctype>
#include <cstring>
#include <list>
#include <mutex>
#include <stdexcept>
#include <string_view>

#include "data/disc.h"
#include "data/qbkey.h"

// PS2 layout [C: tools/ps2/ps2lib.py, all 884 paks]: the 360's 32-byte entry
// with its 8 fields little-endian. When flags & 0x20, a 160-byte NUL-padded
// path follows the entry ("data/songs/slowride.mid.qb.ps2"; in some paks
// only its tail fits, "cripts\zone_sizes_ps2.qb.ps2"), so the next entry
// starts 192 bytes on. The offset counts from the entry's own start. On the
// PS2 the full name key is 0 in every entry; the short name key is set.

namespace {

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

constexpr uint32_t kLast = qbkey::key(".last");
constexpr uint32_t kLast2 = qbkey::key("last");
constexpr uint32_t kFlagPath = 0x20;
constexpr size_t kPathBytes = 160;

// The entry's path string, or empty.
std::string_view entryPath(const uint8_t* buf, size_t bufSize, const PakEntry& e) {
    if (!(e.flags & kFlagPath) || e.pos + 32 + kPathBytes > bufSize) return {};
    const char* s = reinterpret_cast<const char*>(buf + e.pos + 32);
    return std::string_view(s, strnlen(s, kPathBytes));
}

// Whether the entry's path names `key`: the key of the path as the game
// names files ('\', no ".ps2", no leading "data\") or of any of its
// '\'-separated tails ("songs\slowride.mid.qb", "slowride.mid.qb").
bool pathMatches(std::string_view path, uint32_t key) {
    if (path.empty()) return false;
    std::string p(path);
    for (char& c : p) c = c == '/' ? '\\' : char(std::tolower(static_cast<unsigned char>(c)));
    if (p.size() > 4 && p.compare(p.size() - 4, 4, ".ps2") == 0) p.resize(p.size() - 4);
    if (qbkey::key(p) == key) return true;
    for (size_t s = p.find('\\'); s != std::string::npos; s = p.find('\\', s + 1))
        if (qbkey::key(std::string_view(p).substr(s + 1)) == key) return true;
    return false;
}

}  // namespace

std::shared_ptr<const Pak> Pak::shared(const Disc& disc, const std::string& pakPath) {
    static std::mutex mutex;
    static std::list<std::pair<std::string, std::shared_ptr<const Pak>>> cache;  // most recent first
    static const Disc* cacheDisc = nullptr;
    // The disc's names match in any case and with either slash: one entry for all.
    std::string key = pakPath;
    for (char& c : key) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    auto find = [&]() -> std::shared_ptr<const Pak> {
        if (cacheDisc != &disc) cache.clear(), cacheDisc = &disc;
        for (auto it = cache.begin(); it != cache.end(); ++it)
            if (it->first == key) {
                cache.splice(cache.begin(), cache, it);
                return cache.front().second;
            }
        return nullptr;
    };
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (auto hit = find()) return hit;
    }
    // Read without the lock (as upstream): two readers of one pak keep the first one cached.
    auto pak = std::make_shared<const Pak>(load(disc, pakPath));
    std::lock_guard<std::mutex> lock(mutex);
    if (auto hit = find()) return hit;
    cache.emplace_front(key, pak);
    constexpr size_t kBudget = size_t(32) << 20;  // the PS2's paks are small (the largest is a few MB)
    size_t used = 0;
    for (auto it = cache.begin(); it != cache.end();) {
        const bool pinned = it->first == "zones/global/global.pak.ps2";
        used += pinned ? 0 : it->second->bytes();
        if (!pinned && it != cache.begin() && used > kBudget) it = cache.erase(it);
        else ++it;
    }
    return pak;
}

Pak Pak::load(const Disc& disc, const std::string& pakPath) {
    struct Timer {
        const std::string& p;
        uint64_t t0 = SDL_GetTicksNS();
        ~Timer() {
            static const bool on = [] { const char* v = SDL_getenv("GD04_FRAMELOG"); return v && *v && *v != '0'; }();
            if (const double ms = double(SDL_GetTicksNS() - t0) / 1e6; on && ms > 20) SDL_Log("pak: %s read in %.0f ms", p.c_str(), ms);
        }
    } timer{pakPath};
    Bytes header = disc.read(pakPath);
    const size_t headerSize = header.size();
    // The companion data file: "x.pak.ps2" -> "x.pab.ps2" (also for gd04's "x.pak.xen" names).
    if (pakPath.size() > 8) {
        std::string tail = pakPath.substr(pakPath.size() - 8);
        for (char& c : tail) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (tail == ".pak.ps2" || tail == ".pak.xen") {
            std::string pab = pakPath.substr(0, pakPath.size() - 8) + ".pab" + pakPath.substr(pakPath.size() - 4);
            if (disc.exists(pab)) {
                Bytes data = disc.read(pab);
                header.insert(header.end(), data.begin(), data.end());
            }
        }
    }
    return fromBytes(std::move(header), headerSize, pakPath);
}

Pak Pak::fromBytes(Bytes buffer, size_t headerSize, std::string name) {
    Pak p;
    p.name_ = std::move(name);
    p.buf_ = std::move(buffer);
    if (headerSize > p.buf_.size()) headerSize = p.buf_.size();
    // 180 song _gfx / _sfx paks are 47-byte text stubs (two backslashes, then "Dummy file -
    // just here to fix dependencies.") [C: data]: say so instead of reporting a broken entry.
    static constexpr char kDummy[] = "\\\\Dummy file";
    if (p.buf_.size() >= sizeof kDummy - 1 && std::memcmp(p.buf_.data(), kDummy, sizeof kDummy - 1) == 0)
        throw std::runtime_error(p.name_ + ": a dummy file, not a pak");
    size_t pos = 0;
    while (pos + 32 <= headerSize) {
        const uint8_t* e = p.buf_.data() + pos;
        PakEntry en;
        en.type = le32(e);
        if (en.type == kLast || en.type == kLast2) {
            p.ended_ = true;
            break;
        }
        en.offset = le32(e + 4);
        en.size = le32(e + 8);
        en.pakName = le32(e + 12);
        en.fullName = le32(e + 16);
        en.name = le32(e + 20);
        en.parent = le32(e + 24);
        en.flags = le32(e + 28);
        en.pos = pos;
        if (en.dataOffset() + en.size > p.buf_.size())
            throw std::runtime_error(p.name_ + ": entry " + std::to_string(p.entries_.size()) + " lies outside the data");
        p.entries_.push_back(en);
        pos += (en.flags & kFlagPath) ? 32 + kPathBytes : 32;
    }
    if (!p.ended_) throw std::runtime_error(p.name_ + ": no .last entry");
    // PS2 fonts are ".fnc" members keyed only by pakName (docs/ps2-fonts.md). gd04's UI looks for
    // ".fnt" members by fullName, so present them that way. The PS2 scripts fall back to text_a4
    // (`missing_font`), and gd04 falls back to text_a1, which the PS2 disc lacks: text_a1 is
    // added as a second name for text_a4.
    static constexpr uint32_t kFnc = qbkey::key(".fnc"), kFnt = qbkey::key(".fnt");
    static constexpr uint32_t kTextA4 = qbkey::key("text_a4"), kTextA1 = qbkey::key("text_a1");
    bool hasA1 = false;
    const PakEntry* a4 = nullptr;
    for (PakEntry& e : p.entries_) {
        if (e.type != kFnc) continue;
        e.type = kFnt;
        if (!e.fullName) e.fullName = e.pakName;
        hasA1 |= e.fullName == kTextA1;
        if (e.fullName == kTextA4) a4 = &e;
    }
    if (a4 && !hasA1) {
        PakEntry alias = *a4;
        alias.fullName = alias.pakName = kTextA1;
        p.entries_.push_back(alias);
    }
    return p;
}

const PakEntry* Pak::find(uint32_t key) const {
    for (const PakEntry& e : entries_)
        if (e.fullName && e.fullName == key) return &e;
    for (const PakEntry& e : entries_)
        if (e.name == key) return &e;
    for (const PakEntry& e : entries_)
        if (!e.fullName && pathMatches(entryPath(buf_.data(), buf_.size(), e), key)) return &e;
    return nullptr;
}

const PakEntry* Pak::findType(uint32_t key, uint32_t type) const {
    for (const PakEntry& e : entries_)
        if (e.type == type && ((e.fullName && e.fullName == key) || e.name == key)) return &e;
    for (const PakEntry& e : entries_)
        if (e.type == type && !e.fullName && pathMatches(entryPath(buf_.data(), buf_.size(), e), key)) return &e;
    return nullptr;
}
