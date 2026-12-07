// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: Custom Songs (gd01 1.1.16, game/foreign_songs.cpp) left out.
// Upstream's reader needs gd-engine-core's GH2 / Rocks the 80s / GH3 / Rock
// Band readers (and FFmpeg for GH3 audio), which the Vita build does not
// compile. The discs come from the launcher (--extra-disc), which the Vita
// does not have, so the song list simply gets no foreign songs. Anything
// that still asks for a foreign song's chart or audio fails loudly.
#include "game/foreign_songs.h"

#include <SDL3/SDL.h>

#include <stdexcept>

namespace {
[[noreturn]] void unsupported(const char* what) {
    SDL_Log("vita: STUB %s: Custom Songs (foreign discs) are not in the PS Vita build", what);
    throw std::runtime_error("Custom Songs are not supported on the PS Vita");
}
}  // namespace

std::vector<SongInfo> openForeignSongs(const std::vector<std::pair<std::string, std::string>>& extra, ForeignLibrary& lib) {
    lib = {};
    if (!extra.empty())
        SDL_Log("vita: STUB openForeignSongs: %zu shared disc(s) ignored; Custom Songs are not in the PS Vita build", extra.size());
    return {};
}

Song loadForeignChart(const ForeignLibrary&, const SongInfo&) { unsupported("loadForeignChart"); }

std::unique_ptr<PcmSource> openForeignAudioSource(const ForeignLibrary&, const SongInfo&, float) {
    unsupported("openForeignAudioSource");
}

Bytes loadForeignVgs(const ForeignLibrary&, const SongInfo&) { unsupported("loadForeignVgs"); }

Bytes loadForeignVgsWindow(const ForeignLibrary&, const SongInfo&, float, float) { unsupported("loadForeignVgsWindow"); }
