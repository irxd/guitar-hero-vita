// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: Vita build. Songs from other games'
// discs (GH1, GH2, Rocks the 80s, RB1 through gd-engine-core's readers) are not in the Vita build:
// no discs are opened, and a request for one is logged.
#include "game/foreign_songs.h"

#include <SDL3/SDL.h>

#include "audio/audio_source.h"

ForeignLibrary& foreignLibrary() {
    static ForeignLibrary lib;
    return lib;
}

std::vector<SongInfo> openForeignSongs(const std::vector<std::pair<std::string, std::string>>& extra, ForeignLibrary&) {
    if (!extra.empty()) SDL_Log("custom songs: %zu other disc(s) given; other games' discs are not in the Vita build", extra.size());
    return {};
}

Chart loadForeignChart(const ForeignLibrary&, const SongInfo& info) {
    SDL_Log("custom songs: %s: other games' discs are not in the Vita build", info.name.c_str());
    return {};
}

std::unique_ptr<AudioSource> loadForeignAudio(const ForeignLibrary&, const SongInfo& info) {
    SDL_Log("custom songs: %s: other games' discs are not in the Vita build", info.name.c_str());
    return nullptr;
}

std::vector<uint8_t> loadForeignMidi(const ForeignLibrary&, const SongInfo&) { return {}; }
