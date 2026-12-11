// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: the PS2 disc (ISO9660 image or folder,
// plus the DATAP.HED / DATAP.WAD members) instead of the Xbox 360 XDVDFS disc; same public API.
#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "data/bytes.h"

// The player's Guitar Hero III (PS2) disc: an ISO9660 image (2048-byte
// sectors) or a folder holding the disc's files. Both expose
//   - the disc's own files, as stored ("MUSIC/F/FC3DB2E8.IMF", "SOUNDS/SFX.WAD");
//   - every DATAP.WAD member by its DATAP.HED path ("pak/qb.pak.ps2",
//     "songs/slowride.pak.ps2") [C: docs/ps2-survey.md, tools/ps2/hed.py].
// A folder may also hold the members as loose files (extract_wad.py's output).
// Paths are case-insensitive; '/' and '\' are equal; a leading slash is optional.
// Nothing on the PS2 disc is compressed: read() == readRaw().
// Reads go through one shared file handle per backing file, serialised by a
// mutex, so the audio thread's readRange may run beside the game thread.
class Disc {
public:
    // A disc image or a folder; nullptr and `error` when neither works.
    static std::unique_ptr<Disc> open(const std::string& path, std::string& error);
    ~Disc();
    Disc(const Disc&) = delete;
    Disc& operator=(const Disc&) = delete;

    bool exists(const std::string& path) const;
    // The file's bytes. Throws std::runtime_error when the file is missing or unreadable.
    Bytes read(const std::string& path) const;
    // The stored bytes (the same as read() on the PS2).
    Bytes readRaw(const std::string& path) const;
    // Size of the stored file, or nullopt.
    std::optional<uint64_t> size(const std::string& path) const;
    // Every file on the disc ('/'-separated, as stored), sorted.
    std::vector<std::string> list() const;
    // Fills qbkey::names() from the file names and the debug pak.
    void loadNames() const;
    const std::string& path() const { return path_; }

    // Reads part of a stored file (streams: the song audio). Thread-safe.
    void readRange(const std::string& path, uint64_t offset, void* dst, size_t size) const;

private:
    Disc() = default;
    struct Entry {
        std::string path;     // as stored, '/'-separated
        uint32_t backing = 0; // index into backing_
        uint64_t offset = 0;  // in the backing file
        uint64_t size = 0;
    };
    struct Backing {
        std::string realPath;
        // Opened lazily (folder mode), kept open; 0: closed. A FILE* on desktop; on the Vita an sceIo
        // descriptor + 1 (its newlib's off_t is 32-bit, and the PS2 image is 4.3 GB).
        intptr_t f = 0;
        uint64_t lastUse = 0;
    };
    const Entry* find(const std::string& path, bool logMissing = true) const;
    const Entry* findExact(const std::string& normalised) const;
    const Entry* translate(const std::string& normalised) const;  // a gd04 (360) path -> the PS2 file
    void add(Entry e);
    bool openImage(std::string& error);
    bool openFolder(std::string& error);
    bool addHed(const Bytes& hed, uint32_t wadBacking, uint64_t wadOffset, uint64_t wadSize, std::string& error);
    void readBacking(uint32_t backing, uint64_t offset, void* dst, size_t size) const;

    std::string path_;
    std::vector<Entry> entries_;
    std::unordered_map<std::string, size_t> index_;  // normalised path -> entries_
    std::unordered_map<std::string, size_t> byName_; // normalised file name -> entries_ (SIZE_MAX: not unique)
    mutable std::vector<Backing> backing_;
    mutable std::mutex mutex_;
    mutable uint64_t useClock_ = 0;
};
