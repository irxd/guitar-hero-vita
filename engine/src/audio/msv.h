// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// MSVp streams (GH3 PS2 .IMF / .ISF / .MSV) [C: docs/ps2-survey.md, tools/ps2/msv.py]:
//   - every channel starts with a 0x40-byte big-endian header: "MSVp", version (0x20) at 0x04,
//     ADPCM bytes per channel at 0x0C, sample rate at 0x10, name[16] at 0x20;
//   - then PS-ADPCM frames (no end flags; the file is zero-padded to whole blocks);
//   - several channels interleave 0x20000-byte blocks: channel k owns blocks k, k+n, k+2n, ...
//     (its header is at the start of block k). The channel count is the number of leading blocks
//     that start with "MSVp".
// Streaming decoder: reads 32 KB per channel at a time, so memory stays ~200 KB for 6 channels.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "audio/adpcm.h"

// Where the stream's bytes come from (the disc, or a test's own reader). read() throws on failure.
struct MsvSource {
    std::string name;  // for messages
    uint64_t size = 0;
    std::function<void(uint64_t offset, void* dst, size_t size)> read;
};

class MsvStream {
public:
    static constexpr uint32_t kBlock = 0x20000;
    static constexpr uint32_t kHeader = 0x40;
    static constexpr uint32_t kChunk = 0x8000;  // bytes per channel per read; divides kBlock
    static constexpr int kMaxChannels = 8;
    // Frames decoded (and thrown away) before a seek target, to settle the predictor history.
    static constexpr uint64_t kPrerollFrames = 64;

    // Parses the headers; false and `error` when the file is not a usable MSVp stream.
    bool open(MsvSource source, std::string& error);

    int channels() const { return channels_; }
    int rate() const { return rate_; }
    uint64_t samples() const { return frames_ * psadpcm::kFrameSamples; }  // per channel
    const std::string& channelName(int k) const { return names_[size_t(k)]; }

    // The next read() starts at `sample` (clamped to the end).
    void seek(uint64_t sample);
    // Decodes up to `frames` sample frames, interleaved (channels() int16 each). Returns fewer only at
    // the end of the stream. Throws what the source throws.
    size_t read(int16_t* out, size_t frames);
    uint64_t position() const { return position_; }
    bool eof() const { return position_ >= samples(); }

private:
    uint64_t fileOffset(int channel, uint64_t streamOffset) const;
    void loadChunk(uint64_t chunk);
    void decodeNextFrame();

    MsvSource src_;
    int channels_ = 0;
    int rate_ = 0;
    uint64_t dataBytes_ = 0;  // ADPCM bytes of the longest channel
    uint64_t channelBytes_[kMaxChannels] = {};  // each channel's own
    uint64_t frames_ = 0;     // ADPCM frames per channel
    std::vector<std::string> names_;

    std::vector<uint8_t> chunks_;  // channels_ * kChunk
    uint64_t loadedChunk_ = UINT64_MAX;
    psadpcm::State state_[kMaxChannels];
    uint64_t nextFrame_ = 0;    // ADPCM frame decoded next
    int16_t stage_[psadpcm::kFrameSamples * kMaxChannels];
    size_t stagePos_ = 0, stageLen_ = 0;
    uint64_t discard_ = 0;      // samples still to skip after a seek
    uint64_t position_ = 0;     // sample index of the next sample read() returns
};
