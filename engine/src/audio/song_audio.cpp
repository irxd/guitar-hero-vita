// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "audio/song_audio.h"

#include <cstdio>

#include "audio/song_player.h"
#include "data/disc.h"
#include "data/qbkey.h"

bool songAudioSource(const Disc& disc, const std::string& songId, SongAudio::Kind kind, MsvSource& src, std::string& error) {
    char name[16];
    std::snprintf(name, sizeof name, "%08X", unsigned(qbkey::key(songId)));
    const std::string path = std::string("MUSIC/") + name[0] + "/" + name + (kind == SongAudio::Kind::Song ? ".IMF" : ".ISF");
    const auto size = disc.size(path);
    if (!size) {
        error = "song audio for '" + songId + "' not on the disc (" + path + ")";
        return false;
    }
    src.name = path;
    src.size = *size;
    src.read = [&disc, path](uint64_t offset, void* dst, size_t n) { disc.readRange(path, offset, dst, n); };
    return true;
}

// The Disc must outlive the SongAudio (the stream reads from it on the worker thread).
std::unique_ptr<SongAudio> SongAudio::open(const Disc& disc, const std::string& songId, Kind kind, std::string& error) {
    MsvSource src;
    if (!songAudioSource(disc, songId, kind, src, error)) return nullptr;
    return SongPlayer::create(std::move(src), kind, true, error);
}
