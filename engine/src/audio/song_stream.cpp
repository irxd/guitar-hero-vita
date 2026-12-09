// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: rewritten for the PS2 song audio
// (MSVp IMF through audio/msv); same public API as gd04's FSB/XMA SongStream.
#include "audio/song_stream.h"

#include <algorithm>
#include <exception>

#include "audio/song_player.h"  // songAudioSource: the song's IMF on the disc
#include "data/disc.h"

std::unique_ptr<SongStream> SongStream::open(const Disc& disc, const std::string& song, std::string& error) {
    MsvSource src;
    if (!songAudioSource(disc, song, SongAudio::Kind::Song, src, error)) return nullptr;
    std::unique_ptr<SongStream> s(new SongStream());
    if (!s->msv_.open(std::move(src), error)) return nullptr;
    const int n = s->msv_.channels();
    if (n == 6) {
        // IMF: guitar L R, song L R, rhythm L R [C: docs/ps2-survey.md] -> guitar, rhythm, song.
        s->from_ = {0, 1, 4, 5, 2, 3};
    } else {
        s->from_ = {-1, -1, -1, -1, 0, n > 1 ? 1 : 0};
    }
    s->rate_ = s->msv_.rate();
    s->length_ = uint32_t(s->msv_.samples());
    return s;
}

bool SongStream::seek(double ms) {
    if (ms < 0) return false;
    const uint64_t sample = uint64_t(ms * rate_ / 1000.0);
    if (sample >= msv_.samples()) return false;
    msv_.seek(sample);
    return true;
}

int SongStream::decode(float* const* out, int frames) {
    if (frames <= 0) return 0;
    const int n = msv_.channels();
    buf_.resize(size_t(frames) * size_t(n));
    size_t got = 0;
    try {
        got = msv_.read(buf_.data(), size_t(frames));
    } catch (const std::exception& e) {
        error_ = e.what();  // a read error ends the song's audio
    }
    constexpr float kScale = 1.0f / 32768.0f;
    for (int c = 0; c < 2 * StemCount; ++c) {
        float* o = out[c];
        const int k = from_[size_t(c)];
        if (k < 0) {
            std::fill(o, o + got, 0.0f);
            continue;
        }
        for (size_t i = 0; i < got; ++i) o[i] = float(buf_[i * size_t(n) + size_t(k)]) * kScale;
    }
    return int(got);
}
