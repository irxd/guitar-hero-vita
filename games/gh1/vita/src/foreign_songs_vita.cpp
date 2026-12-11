// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: upstream's additive-songs API (game/foreign_songs.h) for the Vita,
// in place of game/foreign_songs.cpp.
//
// Upstream fills it with the songs of other games' discs that its launcher
// shares (GH2, Rocks the 80s, GH3, Rock Band readers in gd-engine-core); the
// Vita has no launcher and does not compile those readers yet. Here it lists
// Clone Hero song folders from ux0:data/ghvita/songs/ instead (ch_songs.h,
// issue #5), so upstream's Custom Songs overlay, song loading and venue setup
// work for them unchanged.
#include "game/foreign_songs.h"

#include <SDL3/SDL.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <stdexcept>

#include "ch_songs.h"
#if defined(__vita__)
#include "vita_profile.h"
#endif

namespace {

std::string songsRoot() {
#if defined(__vita__)
    return "ux0:data/ghvita/songs/";
#else
    const char* dir = std::getenv("GHVITA_SONGS_DIR");
    std::string root = dir && *dir ? dir : "songs";
    return root.back() == '/' ? root : root + "/";
#endif
}

// A song with no audio that opens still plays its chart to the end, in silence.
struct SilentSource final : PcmSource {
    int ch;
    uint64_t frames;
    SilentSource(int channels, uint64_t length) : ch(channels), frames(length) {}
    int channels() const override { return ch; }
    int sampleRate() const override { return 44100; }
    uint64_t lengthFrames() const override { return frames; }
    void decode(float* const* out, int n) override {
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < n; ++i) out[c][i] = 0.0f;
    }
    void seek(uint64_t) override {}
};

[[noreturn]] void unsupported(const char* what) {
    SDL_Log("vita: STUB %s: not used on the PS Vita (song previews stream the song instead)", what);
    throw std::runtime_error("not supported on the PS Vita");
}

}  // namespace

std::vector<SongInfo> openForeignSongs(const std::vector<std::pair<std::string, std::string>>& extra, ForeignLibrary& lib) {
    lib = {};
    if (!extra.empty())
        SDL_Log("vita: STUB openForeignSongs: %u shared disc(s) ignored; other games' discs are not read on the PS Vita yet",
                unsigned(extra.size()));
    const std::string root = songsRoot();
#if defined(__vita__)
    mkdir(root.c_str(), 0777);  // shows the player where songs go (no-op when it exists)
    mkdir("ux0:data/ghvita/backgrounds", 0777);  // and the backgrounds they share (song_video.h)
    mkdir("ux0:data/ghvita/cache", 0777);
    ch::setCacheDir("ux0:data/ghvita/cache/");  // MP3 seek tables (a few KB a song)
    ch::setPeriodicLogs(vita::periodicReports());  // decode cost lines in measured runs only
#endif
    std::vector<SongInfo> songs = ch::scan(root);
    // App sets a venue, guitarist and band for foreign songs only when the
    // library holds a disc; the Clone Hero songs are disc 0, an empty entry
    // (no reader object: everything they need is in their SongInfo).
    if (!songs.empty()) lib.discs.emplace_back();
    return songs;
}

Song loadForeignChart(const ForeignLibrary&, const SongInfo& info) { return ch::loadSong(info); }

std::unique_ptr<PcmSource> openForeignAudioSource(const ForeignLibrary&, const SongInfo& info, float fallbackMs) {
    if (auto src = ch::openAudio(info)) return src;
    SDL_Log("ch: %s: no audio opened; the chart plays in silence", info.audioPath.c_str());
    return std::make_unique<SilentSource>(std::max<int>(2, int(info.pans.size())), uint64_t(std::max(0.0f, fallbackMs) * 44.1f));
}

Bytes loadForeignVgs(const ForeignLibrary&, const SongInfo&) { unsupported("loadForeignVgs"); }

Bytes loadForeignVgsWindow(const ForeignLibrary&, const SongInfo&, float, float) { unsupported("loadForeignVgsWindow"); }
