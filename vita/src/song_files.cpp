// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: a Clone Hero song's files, from a folder or a .sng. See song_files.h.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1  // fopencookie
#endif
#include "song_files.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace ch {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A file of a package, read through fopencookie: its own position, the
// package read with plain read() at offset + position, the mask undone.
struct PackedFile {
    int fd = -1;
    uint64_t offset = 0, size = 0, pos = 0;
    int64_t fdPos = -1;  // where fd is, or -1
    uint8_t mask[16] = {};
};

ssize_t packedRead(void* cookie, char* buf, size_t n) {
    auto& p = *static_cast<PackedFile*>(cookie);
    if (p.pos >= p.size) return 0;
    n = size_t(std::min<uint64_t>(n, p.size - p.pos));
    const int64_t at = int64_t(p.offset + p.pos);
    if (p.fdPos != at && lseek(p.fd, off_t(at), SEEK_SET) != off_t(at)) return -1;
    const ssize_t got = read(p.fd, buf, n);
    if (got < 0) {
        p.fdPos = -1;
        return -1;
    }
    for (ssize_t k = 0; k < got; ++k) {
        const uint64_t i = p.pos + uint64_t(k);
        buf[k] = char(uint8_t(buf[k]) ^ p.mask[i & 15] ^ uint8_t(i & 0xFF));
    }
    p.pos += uint64_t(got);
    p.fdPos = at + got;
    return got;
}

// The offset type differs (off_t, off64_t): deduced from the slot it fills.
template <class Off>
int packedSeek(void* cookie, Off* off, int whence) {
    auto& p = *static_cast<PackedFile*>(cookie);
    const int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? int64_t(p.pos) : int64_t(p.size);
    const int64_t to = base + int64_t(*off);
    if (to < 0) return -1;
    p.pos = uint64_t(to);
    *off = Off(to);
    return 0;
}

int packedClose(void* cookie) {
    auto* p = static_cast<PackedFile*>(cookie);
    const int r = close(p->fd);
    delete p;
    return r;
}

// Little-endian reads from the package's head, bounds checked.
struct Reader {
    const std::vector<uint8_t>& b;
    size_t at = 0;
    bool ok = true;
    uint64_t u(int n) {
        if (at + size_t(n) > b.size()) return ok = false, 0;
        uint64_t v = 0;
        for (int k = n - 1; k >= 0; --k) v = (v << 8) | b[at + size_t(k)];
        at += size_t(n);
        return v;
    }
    std::string str(uint64_t n) {
        if (n > b.size() || at + n > b.size()) return ok = false, std::string();
        std::string s(reinterpret_cast<const char*>(b.data() + at), size_t(n));
        at += size_t(n);
        return s;
    }
};

}  // namespace

std::unique_ptr<SongFiles> SongFiles::open(const std::string& path) {
    auto sf = std::unique_ptr<SongFiles>(new SongFiles());
    sf->path_ = path;
    if (!path.empty() && path.back() == '/') {
        DIR* d = opendir(path.c_str());
        if (!d) return nullptr;
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name == "." || name == "..") continue;
            struct stat st {};
            if (stat((path + name).c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) sf->names_.push_back(name);
        }
        closedir(d);
        return sf;
    }
    // A .sng: the head (header, metadata, file index) read in one go.
    sf->package_ = true;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        SDL_Log("ch: %s: cannot open", path.c_str());
        return nullptr;
    }
    auto fail = [&](const char* why) -> std::unique_ptr<SongFiles> {
        std::fclose(f);
        SDL_Log("ch: %s: not a readable .sng (%s)", path.c_str(), why);
        return nullptr;
    };
    std::vector<uint8_t> head(26 + 8);
    if (std::fread(head.data(), 1, head.size(), f) != head.size()) return fail("too short");
    if (std::memcmp(head.data(), "SNGPKG", 6) != 0) return fail("no SNGPKG mark");
    Reader r{head, 6};
    const uint64_t version = r.u(4);
    if (version != 1) SDL_Log("ch: %s: .sng version %u (the port reads version 1); trying", path.c_str(), unsigned(version));
    std::memcpy(sf->mask_, head.data() + 10, 16);
    r.at = 26;
    const uint64_t metaLen = r.u(8);
    if (metaLen > (4u << 20)) return fail("metadata too large");
    // Metadata, then the file index's length field.
    head.resize(34 + size_t(metaLen) + 8);
    if (std::fread(head.data() + 34, 1, size_t(metaLen) + 8, f) != size_t(metaLen) + 8) return fail("cut short");
    const uint64_t metaCount = r.u(8);
    for (uint64_t k = 0; k < metaCount && r.ok; ++k) {
        std::string key = r.str(r.u(4));
        std::string value = r.str(r.u(4));
        if (r.ok) sf->meta_.emplace_back(std::move(key), std::move(value));
    }
    if (!r.ok) return fail("bad metadata");
    r.at = 34 + size_t(metaLen);
    const uint64_t indexLen = r.u(8);
    if (indexLen > (4u << 20)) return fail("file index too large");
    const size_t indexAt = head.size();
    head.resize(indexAt + size_t(indexLen));
    if (std::fread(head.data() + indexAt, 1, size_t(indexLen), f) != size_t(indexLen)) return fail("cut short");
    std::fseek(f, 0, SEEK_END);
    const uint64_t total = uint64_t(std::max(0L, std::ftell(f)));
    std::fclose(f);
    f = nullptr;
    r.at = indexAt;
    const uint64_t count = r.u(8);
    for (uint64_t k = 0; k < count && r.ok; ++k) {
        std::string name = r.str(r.u(1));
        Entry e;
        e.size = r.u(8), e.offset = r.u(8);
        if (!r.ok) break;
        if (e.offset > total || e.size > total - e.offset) {
            SDL_Log("ch: %s: %s lies past the end of the package; left out", path.c_str(), name.c_str());
            continue;
        }
        sf->names_.push_back(std::move(name));
        sf->entries_.push_back(e);
    }
    if (!r.ok) {
        SDL_Log("ch: %s: not a readable .sng (bad file index)", path.c_str());
        return nullptr;
    }
    return sf;
}

int SongFiles::index(const std::string& name) const {
    for (size_t i = 0; i < names_.size(); ++i)
        if (names_[i] == name) return int(i);
    return -1;
}

std::string SongFiles::find(const std::string& lowerName) const {
    for (const std::string& n : names_)
        if (lower(n) == lowerName) return n;
    return "";
}

uint64_t SongFiles::size(const std::string& name) const {
    if (package_) {
        const int i = index(name);
        return i < 0 ? 0 : entries_[size_t(i)].size;
    }
    struct stat st {};
    return stat((path_ + name).c_str(), &st) == 0 ? uint64_t(st.st_size) : 0;
}

std::string SongFiles::stamp(const std::string& name) const {
    struct stat st {};
    stat((package_ ? path_ : path_ + name).c_str(), &st);
    return path_ + (package_ ? "/" : "") + name + "|" + std::to_string(size(name)) + "|" + std::to_string(int64_t(st.st_mtime));
}

std::FILE* SongFiles::openFile(const std::string& name, size_t buffer) const {
    std::FILE* f = nullptr;
    if (!package_) {
        f = std::fopen((path_ + name).c_str(), "rb");
    } else {
        const int i = index(name);
        if (i < 0) return nullptr;
        auto* p = new PackedFile();
        p->fd = ::open(path_.c_str(), O_RDONLY);
        if (p->fd < 0) {
            delete p;
            return nullptr;
        }
        p->offset = entries_[size_t(i)].offset, p->size = entries_[size_t(i)].size;
        std::memcpy(p->mask, mask_, sizeof(mask_));
        cookie_io_functions_t io = {};
        io.read = packedRead;
        io.seek = packedSeek;
        io.close = packedClose;
        f = fopencookie(p, "r", io);
        if (!f) packedClose(p);
    }
    if (f && buffer) std::setvbuf(f, nullptr, _IOFBF, buffer);
    return f;
}

// One read() for the whole file (stdio would read the card 1 KB at a time).
bool SongFiles::read(const std::string& name, std::string& out, uint64_t maxBytes) const {
    uint64_t n = 0, at = 0;
    std::string file = path_ + name;
    if (package_) {
        const int i = index(name);
        if (i < 0) return false;
        n = entries_[size_t(i)].size, at = entries_[size_t(i)].offset;
        file = path_;
    } else {
        n = size(name);
    }
    if (n > maxBytes) return false;
    const int fd = ::open(file.c_str(), O_RDONLY);
    if (fd < 0) return false;
    out.assign(size_t(n), '\0');
    size_t got = 0;
    if (lseek(fd, off_t(at), SEEK_SET) == off_t(at))
        while (got < size_t(n)) {
            const ssize_t r = ::read(fd, out.data() + got, size_t(n) - got);
            if (r <= 0) break;
            got += size_t(r);
        }
    close(fd);
    out.resize(got);
    if (package_)
        for (size_t k = 0; k < got; ++k) out[k] = char(uint8_t(out[k]) ^ mask_[k & 15] ^ uint8_t(k & 0xFF));
    return got == size_t(n);
}

std::string SongFiles::iniText() const {
    std::string text;
    if (!package_) {
        const std::string ini = find("song.ini");
        if (!ini.empty()) read(ini, text, 1u << 20);
        return text;
    }
    text = "[song]\n";
    for (const auto& [k, v] : meta_) text += k + " = " + v + "\n";
    return text;
}

}  // namespace ch
