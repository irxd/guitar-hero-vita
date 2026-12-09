// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: the PS2 song audio (MUSIC/<k>/<KEY>.IMF,
// MSVp PS-ADPCM, docs/ps2-survey.md) in place of the 360's FSB/XMA bank; same public API.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "audio/audio_source.h"
#include "audio/msv.h"

class Disc;

// A song's audio for the mixer: the PS2 IMF's three stereo stems (stored guitar, song, rhythm),
// decoded while they play, as six channels: guitar L R, rhythm L R, song L R (Stem below), as gd04's
// mixer expects. A stream with other than 6 channels (none of the 89 songs) plays as the song stem.
// Decoding runs on the mixer's worker thread; the Disc must outlive the stream.
class SongStream : public AudioSource {
public:
    enum Stem { Guitar = 0, Rhythm = 1, Song = 2, StemCount = 3 };
    static std::unique_ptr<SongStream> open(const Disc& disc, const std::string& song, std::string& error);

    int channels() const override { return 2 * StemCount; }
    int sampleRate() const override { return rate_; }
    int decode(float* const* channelBuffers, int frames) override;
    // Frames of the stream.
    uint32_t length() const { return length_; }
    double durationMs() const override { return rate_ ? double(length_) * 1000.0 / rate_ : 0; }
    // Starts at song time `ms` instead of 0, before the first decode (a mid-song start).
    bool seek(double ms) override;
    const std::string& error() const { return error_; }

private:
    MsvStream msv_;
    std::array<int, 2 * StemCount> from_{};  // the IMF channel each output channel takes, -1: silence
    std::vector<int16_t> buf_;
    int rate_ = 44100;
    uint32_t length_ = 0;
    std::string error_;
};
