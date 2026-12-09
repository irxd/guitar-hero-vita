// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: rewritten for the PS2 disc (ISO9660 image
// or folder; DATAP.HED / DATAP.WAD members by path; shared handles under a mutex; sceIo on the Vita); same public API.
#include "data/disc.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include <unordered_set>

#if defined(__vita__)
#include <SDL3/SDL_log.h>
#include <psp2/io/fcntl.h>
#endif

#include "data/pak.h"
#include "data/qbkey.h"

namespace fs = std::filesystem;

namespace {

constexpr uint64_t kSector = 2048;
constexpr size_t kMaxOpenFiles = 16;  // folder mode: loose files kept open at once

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string fromPathGeneric(const fs::path& p) {
    std::u8string u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

// The lookup form of a path: lower case, '/' separators, no leading slash.
std::string normalise(const std::string& p) {
    std::string out;
    out.reserve(p.size());
    for (char c : p) {
        if (c == '\\') c = '/';
        if (c == '/' && (out.empty() || out.back() == '/')) continue;
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        out += c;
    }
    while (!out.empty() && out.back() == '/') out.pop_back();
    return out;
}

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

// A backing file's handle (Disc::Backing::f): 0 when closed.
#if defined(__vita__)
// sceIo: 64-bit offsets (VitaSDK newlib's off_t is 32-bit: fseeko stops at 2 GB).
intptr_t openFile(const std::string& path) {
    const SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    return fd < 0 ? 0 : intptr_t(fd) + 1;
}
void closeFile(intptr_t h) { sceIoClose(SceUID(h - 1)); }
bool readAt(intptr_t h, uint64_t offset, void* dst, size_t size) {
    auto* p = static_cast<uint8_t*>(dst);
    while (size > 0) {
        const int n = sceIoPread(SceUID(h - 1), p, SceSize(size), SceOff(offset));
        if (n <= 0) return false;
        p += n, offset += uint64_t(n), size -= size_t(n);
    }
    return true;
}
uint64_t sizeOf(intptr_t h) {
    const SceOff end = sceIoLseek(SceUID(h - 1), 0, SCE_SEEK_END);
    return end < 0 ? 0 : uint64_t(end);
}
#else
std::FILE* fileOf(intptr_t h) { return reinterpret_cast<std::FILE*>(h); }
intptr_t openFile(const std::string& path) { return reinterpret_cast<intptr_t>(std::fopen(path.c_str(), "rb")); }
void closeFile(intptr_t h) { std::fclose(fileOf(h)); }
bool readAt(intptr_t h, uint64_t offset, void* dst, size_t size) {
#if defined(_WIN32)
    if (_fseeki64(fileOf(h), static_cast<long long>(offset), SEEK_SET) != 0) return false;
#else
    if (fseeko(fileOf(h), static_cast<off_t>(offset), SEEK_SET) != 0) return false;
#endif
    return std::fread(dst, 1, size, fileOf(h)) == size;
}
uint64_t sizeOf(intptr_t h) {
#if defined(_WIN32)
    _fseeki64(fileOf(h), 0, SEEK_END);
    return static_cast<uint64_t>(_ftelli64(fileOf(h)));
#else
    fseeko(fileOf(h), 0, SEEK_END);
    return static_cast<uint64_t>(ftello(fileOf(h)));
#endif
}
#endif

}  // namespace

Disc::~Disc() {
    for (Backing& b : backing_)
        if (b.f) closeFile(b.f);
}

void Disc::add(Entry e) {
    std::string key = normalise(e.path);
    auto it = index_.find(key);
    if (it != index_.end()) {
        entries_[it->second] = std::move(e);  // a later source wins (a folder's loose file over its WAD member)
        return;
    }
    const size_t slash = key.rfind('/');
    std::string name = slash == std::string::npos ? key : key.substr(slash + 1);
    auto [n, fresh] = byName_.emplace(std::move(name), entries_.size());
    if (!fresh) n->second = SIZE_MAX;
    index_.emplace(std::move(key), entries_.size());
    entries_.push_back(std::move(e));
}

const Disc::Entry* Disc::findExact(const std::string& key) const {
    auto it = index_.find(key);
    return it == index_.end() ? nullptr : &entries_[it->second];
}

// gd04 asks for the 360 layout ("DATA/COMPRESSED/ZONES/global.pak.xen"); the PS2 DATAP keeps the
// same files as "zones/global/global.pak.ps2". The rules, tried in order:
//   1. drop "data/compressed/" and turn ".xen" into ".ps2" ("songs/<id>_song.pak" is "songs/<id>.pak");
//   2. a file in its own folder: "<dir>/<stem>.<ext>" -> "<dir>/<stem>/<stem>.<ext>";
//   3. the file name alone, when exactly one file on the disc has it.
// A 360 path with no PS2 file is logged once, so missing content shows up in the log.
const Disc::Entry* Disc::translate(const std::string& key) const {
    std::string p = key;
    static const std::string kCompressed = "data/compressed/";
    if (p.compare(0, kCompressed.size(), kCompressed) == 0) p.erase(0, kCompressed.size());
    if (p.size() > 4 && p.compare(p.size() - 4, 4, ".xen") == 0) p.replace(p.size() - 4, 4, ".ps2");
    if (const Entry* e = findExact(p)) return e;
    // A song's pak: the 360's "songs/<id>_song.pak" (its chart and event QBs) is the PS2's
    // "songs/<id>.pak" [C: all 90 song paks].
    static const std::string kSongDir = "songs/", kSongPak = "_song.pak.ps2";
    if (p.compare(0, kSongDir.size(), kSongDir) == 0 && p.size() > kSongDir.size() + kSongPak.size() &&
        p.compare(p.size() - kSongPak.size(), kSongPak.size(), kSongPak) == 0)
        if (const Entry* e = findExact(p.substr(0, p.size() - kSongPak.size()) + ".pak.ps2")) return e;
    const size_t slash = p.rfind('/');
    const std::string dir = slash == std::string::npos ? std::string() : p.substr(0, slash + 1);
    const std::string name = slash == std::string::npos ? p : p.substr(slash + 1);
    const std::string stem = name.substr(0, name.find('.'));
    if (const Entry* e = findExact(dir + stem + "/" + name)) return e;
    auto n = byName_.find(name);
    if (n != byName_.end() && n->second != SIZE_MAX) return &entries_[n->second];
    return nullptr;
}

const Disc::Entry* Disc::find(const std::string& path, bool logMissing) const {
    const std::string key = normalise(path);
    if (const Entry* e = findExact(key)) return e;
    if (key.size() < 4 || key.compare(key.size() - 4, 4, ".xen") != 0) return nullptr;
    const Entry* e = translate(key);
    if (!e && logMissing) {
        static std::mutex logMutex;
        static std::unordered_set<std::string> logged;
        std::lock_guard<std::mutex> lock(logMutex);
        if (logged.insert(key).second) std::fprintf(stderr, "disc: no PS2 file for %s\n", path.c_str());
    }
    return e;
}

void Disc::readBacking(uint32_t backing, uint64_t offset, void* dst, size_t size) const {
    std::lock_guard<std::mutex> lock(mutex_);
    Backing& b = backing_[backing];
    if (!b.f) {
        size_t open = 0;
        for (const Backing& o : backing_) open += o.f != 0;
        if (open >= kMaxOpenFiles) {  // close the least recently used loose file (never the image: backing 0 in image mode)
            Backing* lru = nullptr;
            for (Backing& o : backing_)
                if (o.f && (!lru || o.lastUse < lru->lastUse)) lru = &o;
            if (lru) closeFile(lru->f), lru->f = 0;
        }
        b.f = openFile(b.realPath);
        if (!b.f) throw std::runtime_error("cannot open " + b.realPath);
    }
    b.lastUse = ++useClock_;
    if (size == 0) return;
    if (!readAt(b.f, offset, dst, size))
        throw std::runtime_error("read failed: " + b.realPath);
}

// DATAP.HED: {u32 WAD sector, u32 size, NUL-terminated path ("\pak\qb.pak.ps2"), pad to 4}...,
// ended by 0xFFFFFFFF [C: tools/ps2/hed.py, all 5,978 entries].
bool Disc::addHed(const Bytes& hed, uint32_t wadBacking, uint64_t wadOffset, uint64_t wadSize, std::string& error) {
    size_t p = 0;
    size_t count = 0;
    while (p + 4 <= hed.size()) {
        const uint32_t sector = le32(hed.data() + p);
        if (sector == 0xFFFFFFFFu) break;
        if (p + 8 >= hed.size()) break;
        const uint32_t size = le32(hed.data() + p + 4);
        const uint8_t* name = hed.data() + p + 8;
        const void* nul = std::memchr(name, 0, hed.size() - p - 8);
        if (!nul) {
            error = "DATAP.HED: unterminated name";
            return false;
        }
        const size_t len = size_t(static_cast<const uint8_t*>(nul) - name);
        std::string path(reinterpret_cast<const char*>(name), len);
        std::replace(path.begin(), path.end(), '\\', '/');
        while (!path.empty() && path[0] == '/') path.erase(0, 1);
        const uint64_t off = uint64_t(sector) * kSector;
        if (off + size > wadSize) {
            error = "DATAP.HED: " + path + " lies past the end of DATAP.WAD";
            return false;
        }
        add(Entry{std::move(path), wadBacking, wadOffset + off, size});
        ++count;
        p = (p + 8 + len + 1 + 3) & ~size_t(3);
    }
    if (!count) {
        error = "DATAP.HED: no entries";
        return false;
    }
    return true;
}

bool Disc::openImage(std::string& error) {
    backing_.push_back(Backing{path_, openFile(path_), 0});
    if (!backing_[0].f) {
        error = path_ + ": cannot open";
        return false;
    }
    const uint64_t imageSize = sizeOf(backing_[0].f);
    uint8_t pvd[kSector];
    try {
        if (imageSize < 17 * kSector) throw std::runtime_error("too small");
        readBacking(0, 16 * kSector, pvd, sizeof pvd);
    } catch (const std::exception&) {
        error = path_ + ": not a disc image";
        return false;
    }
    if (pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) {
        error = path_ + ": no ISO9660 file system in this image (not a PS2 disc image)";
        return false;
    }
    // Walk the directory tree from the root record (PVD offset 156).
    struct Dir {
        uint32_t lba, size;
        std::string path;
    };
    std::vector<Dir> todo{{le32(pvd + 156 + 2), le32(pvd + 156 + 10), ""}};
    std::unordered_set<uint32_t> seen;
    Bytes buf;
    while (!todo.empty()) {
        Dir d = todo.back();
        todo.pop_back();
        if (!seen.insert(d.lba).second) continue;
        if (uint64_t(d.lba) * kSector + d.size > imageSize || d.size > (64u << 20)) {
            error = path_ + ": broken directory " + d.path;
            return false;
        }
        buf.resize(d.size);
        readBacking(0, uint64_t(d.lba) * kSector, buf.data(), buf.size());
        size_t i = 0;
        while (i < buf.size()) {
            const uint8_t n = buf[i];
            if (n == 0) {  // records never cross a sector: skip to the next one
                i = (i / kSector + 1) * kSector;
                continue;
            }
            if (n < 34 || i + n > buf.size()) break;
            const uint8_t* rec = buf.data() + i;
            i += n;
            const uint8_t nameLen = rec[32];
            if (33u + nameLen > n) continue;
            if (nameLen == 1 && (rec[33] == 0 || rec[33] == 1)) continue;  // . and ..
            std::string name(reinterpret_cast<const char*>(rec + 33), nameLen);
            if (size_t semi = name.find(';'); semi != std::string::npos) name.resize(semi);
            if (!name.empty() && name.back() == '.') name.pop_back();
            std::string full = d.path.empty() ? name : d.path + "/" + name;
            const uint32_t lba = le32(rec + 2), size = le32(rec + 10);
            if (rec[25] & 2) todo.push_back(Dir{lba, size, full});
            else add(Entry{std::move(full), 0, uint64_t(lba) * kSector, size});
        }
    }
    const Entry* hed = find("DATAP.HED");
    const Entry* wad = find("DATAP.WAD");
    if (!hed || !wad) {
        error = path_ + ": not a Guitar Hero III (PS2) disc (no DATAP.HED / DATAP.WAD)";
        return false;
    }
    Bytes h(size_t(hed->size));
    readBacking(0, hed->offset, h.data(), h.size());
    const Entry w = *wad;
    return addHed(h, 0, w.offset, w.size, error);
}

bool Disc::openFolder(std::string& error) {
    std::error_code ec;
    const fs::path root = toPath(path_);
    std::vector<Entry> loose;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string rel = fromPathGeneric(it->path().lexically_relative(root));
        const uint64_t size = it->file_size(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        backing_.push_back(Backing{fromPathGeneric(it->path()), 0, 0});
        loose.push_back(Entry{std::move(rel), uint32_t(backing_.size() - 1), 0, size});
    }
    if (ec) {
        error = path_ + ": " + ec.message();
        return false;
    }
    entries_.reserve(loose.size());
    for (Entry& e : loose) add(std::move(e));
    // The disc's DATAP.HED / DATAP.WAD in the folder: their members too (loose files of the same path win).
    const Entry* hed = find("DATAP.HED");
    const Entry* wad = find("DATAP.WAD");
    if (hed && wad) {
        const Entry w = *wad;
        Bytes h(size_t(hed->size));
        readBacking(hed->backing, 0, h.data(), h.size());
        std::vector<Entry> looseCopy = entries_;  // loose member copies override the WAD's
        std::string why;
        if (!addHed(h, w.backing, 0, w.size, why)) {
            error = path_ + ": " + why;
            return false;
        }
        for (Entry& e : looseCopy) add(std::move(e));
    }
    if (!find("pak/qb.pak.ps2")) {
        error = path_ + ": not a Guitar Hero III (PS2) disc folder (no DATAP.HED / DATAP.WAD or pak/qb.pak.ps2)";
        return false;
    }
    return true;
}

std::unique_ptr<Disc> Disc::open(const std::string& path, std::string& error) {
    auto d = std::unique_ptr<Disc>(new Disc());
    d->path_ = path;
    std::error_code ec;
    const bool folder = fs::is_directory(toPath(path), ec);
#if defined(__vita__)
    SDL_Log("disc: opening %s (%s)", path.c_str(), folder ? "folder" : "image");
#endif
    try {
        if (!(folder ? d->openFolder(error) : d->openImage(error))) return nullptr;
    } catch (const std::exception& e) {
        error = path + ": " + e.what();
        return nullptr;
    }
    if (!d->find("pak/qb.pak.ps2")) {
        error = path + ": not a Guitar Hero III (PS2) disc (no pak/qb.pak.ps2 in DATAP)";
        return nullptr;
    }
    return d;
}

std::optional<uint64_t> Disc::size(const std::string& path) const {
    const Entry* e = find(path);
    if (!e) return std::nullopt;
    return e->size;
}

bool Disc::exists(const std::string& path) const { return find(path, false) != nullptr; }

void Disc::readRange(const std::string& path, uint64_t offset, void* dst, size_t size) const {
    const Entry* e = find(path);
    if (!e) throw std::runtime_error("not on the disc: " + path);
    if (offset > e->size || size > e->size - offset) throw std::runtime_error("read past the end of " + path);
    readBacking(e->backing, e->offset + offset, dst, size);
}

Bytes Disc::readRaw(const std::string& path) const {
    const Entry* e = find(path);
    if (!e) throw std::runtime_error("not on the disc: " + path);
    Bytes b(size_t(e->size));
    if (!b.empty()) readBacking(e->backing, e->offset, b.data(), b.size());
    return b;
}

Bytes Disc::read(const std::string& path) const { return readRaw(path); }

std::vector<std::string> Disc::list() const {
    std::vector<std::string> out;
    out.reserve(entries_.size());
    for (const Entry& e : entries_) out.push_back(e.path);
    std::sort(out.begin(), out.end());
    return out;
}

void Disc::loadNames() const {
    qbkey::Names& n = qbkey::names();
    for (const Entry& f : entries_) {
        // Pak paths name their members without ".ps2" and with '\' ("songs\slowride.mid.qb").
        std::string p = f.path;
        n.add(p);
        std::replace(p.begin(), p.end(), '/', '\\');
        n.add(p);
        if (p.size() > 4 && normalise(p.substr(p.size() - 4)) == ".ps2") n.add(p.substr(0, p.size() - 4));
        size_t slash = p.rfind('\\');
        std::string base = slash == std::string::npos ? p : p.substr(slash + 1);
        while (true) {
            n.add(base);
            size_t dot = base.rfind('.');
            if (dot == std::string::npos || dot == 0) break;
            n.add(base.substr(dot));
            base = base.substr(0, dot);
        }
    }
    for (const char* e : {".qb", ".img", ".tex", ".scn", ".col", ".ska", ".ske", ".fnt", ".pak", ".pab", ".last", ".table",
                          ".pfx", ".hkc", ".nqb", ".mqb", ".sqb", ".dbg", ".qs", ".qs.en", ".qs.fr", ".qs.de", ".qs.it",
                          ".qs.es", ".mdl", ".skin", ".fam", ".rag", ".cif", ".dat", ".fsb", ".stex", ".geom", ".ps2"})
        n.add(e);
    // The debug pak: one text file per script file with its checksums [C: data, as on the 360].
    try {
        Pak dbg = Pak::load(*this, "pak/dbg.pak.ps2");
        for (const PakEntry& e : dbg.entries()) {
            auto span = dbg.data(e);
            n.addDebugText(std::string_view(reinterpret_cast<const char*>(span.first), span.second));
        }
    } catch (const std::exception&) {
        // A disc without the debug pak still plays; names then print as hex.
    }
}
