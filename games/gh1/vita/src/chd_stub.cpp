// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: CHD disc images (gd01 1.1.14, #112) left out for now. Upstream's
// data/iso9660.cpp opens a .chd through gd-engine-core's platform library and
// libchdr (lzma / zstd / miniz); the Vita build does not compile them yet, and
// decompressing hunks on the Cortex-A9 while a song streams is unmeasured.
// A .chd is still recognised by its signature, so the player gets a clear
// error in the log instead of "not a disc image"; a plain .iso works as before.
#include <SDL3/SDL.h>

#include <cstring>

#include "gd/core/platform/chd.h"
#include "gd/core/platform/file.h"

namespace gd::core::platform {

bool isChdSignature(const void* bytes, size_t n) {
    return n >= kChdSignatureBytes && std::memcmp(bytes, "MComprHD", kChdSignatureBytes) == 0;
}

// Only reached for a file that starts with the CHD signature (iso9660.cpp).
std::unique_ptr<RandomAccessFile> RandomAccessFile::open(const std::string& path, std::string* error) {
    SDL_Log("vita: STUB RandomAccessFile::open %s: CHD images are not supported on the PS Vita; use an .iso", path.c_str());
    if (error) *error = "CHD images are not supported on the PS Vita (use an .iso)";
    return nullptr;
}

}  // namespace gd::core::platform
