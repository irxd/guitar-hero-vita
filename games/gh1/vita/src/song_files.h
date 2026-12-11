// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: the files of one Clone Hero song, from a song folder or from a
// .sng package (one file holding the folder, as Clone Hero / YARG / Encore
// downloads ship them).
//
// The .sng layout (https://github.com/mdsitton/SngFileFormat, version 1, all
// little-endian): "SNGPKG", a uint32 version, a 16-byte XOR mask; then the
// metadata (uint64 section length, uint64 count, pairs of int32-length
// strings: song.ini's [song] keys, there is no song.ini file); the file index
// (uint64 length, uint64 count, per file a byte-length name, uint64 size and
// uint64 offset from the start of the package); then the masked file data.
// Byte i of a file (i counted from that file's start) is stored XOR
// mask[i % 16] XOR (i & 0xFF).
//
// openFile() gives every file as a stdio FILE*, a package's through
// fopencookie() unmasking as it reads, so the decoders (stb_vorbis, opusfile,
// dr_mp3, dr_wav) read both kinds the same way.
#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace ch {

class SongFiles {
public:
    // `path`: a song folder (ending in '/') or a .sng file. Null when the
    // folder cannot be listed or the package cannot be read (logged).
    static std::unique_ptr<SongFiles> open(const std::string& path);

    bool package() const { return package_; }
    const std::string& path() const { return path_; }

    // The file names, as stored (a package's may hold '/' for subfolders).
    const std::vector<std::string>& names() const { return names_; }
    // The stored name of `lowerName` (lower case), or "" when there is none.
    std::string find(const std::string& lowerName) const;

    // A whole file (at most `maxBytes`); false when it is missing or too big.
    bool read(const std::string& name, std::string& out, uint64_t maxBytes = 64u << 20) const;
    // A file to read with stdio (fread, fseek, ftell, fclose), with a
    // `buffer`-byte stdio buffer; null when it cannot be opened.
    std::FILE* openFile(const std::string& name, size_t buffer = 64 * 1024) const;
    uint64_t size(const std::string& name) const;
    // A file's identity for caches: its path, size and modification time
    // (a package's: the package's time), so a changed file is a new one.
    std::string stamp(const std::string& name) const;

    // song.ini's text: the folder's file, or a package's metadata as one.
    std::string iniText() const;

private:
    struct Entry {
        uint64_t size = 0, offset = 0;
    };
    std::string path_;
    bool package_ = false;
    std::vector<std::string> names_;
    std::vector<Entry> entries_;  // a package's, in names_ order
    std::vector<std::pair<std::string, std::string>> meta_;
    uint8_t mask_[16] = {};
    int index(const std::string& name) const;
};

}  // namespace ch
