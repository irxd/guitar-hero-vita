// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "audio/msv.h"

#include <algorithm>
#include <cstring>
#include <exception>

namespace {
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
}  // namespace

bool MsvStream::open(MsvSource source, std::string& error) {
    src_ = std::move(source);
    try {
        if (src_.size < kHeader) {
            error = src_.name + ": too small for an MSVp header";
            return false;
        }
        uint8_t h[kHeader];
        src_.read(0, h, kHeader);
        if (std::memcmp(h, "MSVp", 4) != 0) {
            error = src_.name + ": not an MSVp stream";
            return false;
        }
        dataBytes_ = be32(h + 0x0C);
        rate_ = int(be32(h + 0x10));
        if (rate_ < 4000 || rate_ > 96000 || dataBytes_ == 0 || dataBytes_ % psadpcm::kFrameBytes != 0) {
            error = src_.name + ": bad MSVp header (rate " + std::to_string(rate_) + ", size " +
                    std::to_string(dataBytes_) + ")";
            return false;
        }
        int n = 1;
        if (src_.size > kBlock) {
            while (n < kMaxChannels && uint64_t(n + 1) * kBlock <= src_.size) {
                uint8_t m[4];
                src_.read(uint64_t(n) * kBlock, m, 4);
                if (std::memcmp(m, "MSVp", 4) != 0) break;
                ++n;
            }
        }
        channels_ = n;
        names_.clear();
        // Channels may differ in length (8 of the 89 song IMFs: a stem up to ~4 s shorter). The
        // interleave keeps every channel's blocks (zero blocks after a short one ends), so the
        // stream runs to the longest and a shorter channel plays silence past its own end.
        for (int k = 0; k < n; ++k) {
            uint8_t hk[kHeader];
            src_.read(uint64_t(k) * kBlock, hk, kHeader);
            const uint32_t bytes = be32(hk + 0x0C);
            if (int(be32(hk + 0x10)) != rate_ || bytes == 0 || bytes % psadpcm::kFrameBytes != 0) {
                error = src_.name + ": channel " + std::to_string(k) + " differs in rate or has a bad size";
                return false;
            }
            channelBytes_[k] = bytes;
            dataBytes_ = std::max<uint64_t>(dataBytes_, bytes);
            names_.emplace_back(reinterpret_cast<const char*>(hk + 0x20), strnlen(reinterpret_cast<const char*>(hk + 0x20), 16));
        }
        frames_ = dataBytes_ / psadpcm::kFrameBytes;
        for (int k = 0; k < n; ++k) {
            if (fileOffset(k, kHeader + channelBytes_[k] - 1) >= src_.size) {
                error = src_.name + ": truncated (channel " + std::to_string(k) + ")";
                return false;
            }
        }
    } catch (const std::exception& e) {
        error = src_.name + ": " + e.what();
        return false;
    }
    chunks_.assign(size_t(channels_) * kChunk, 0);
    seek(0);
    return true;
}

uint64_t MsvStream::fileOffset(int channel, uint64_t streamOffset) const {
    return ((streamOffset / kBlock) * uint64_t(channels_) + uint64_t(channel)) * kBlock + streamOffset % kBlock;
}

void MsvStream::seek(uint64_t sample) {
    sample = std::min(sample, samples());
    const uint64_t frame = sample / psadpcm::kFrameSamples;
    const uint64_t first = frame > kPrerollFrames ? frame - kPrerollFrames : 0;
    for (auto& s : state_) s = {};
    nextFrame_ = first;
    stagePos_ = stageLen_ = 0;
    discard_ = sample - first * psadpcm::kFrameSamples;
    position_ = sample;
}

void MsvStream::loadChunk(uint64_t chunk) {
    const uint64_t begin = chunk * kChunk;
    for (int k = 0; k < channels_; ++k) {
        // Past a channel's own end: zeros (an all-zero PS-ADPCM frame decodes to silence).
        uint8_t* dst = chunks_.data() + size_t(k) * kChunk;
        const uint64_t end = std::min<uint64_t>(begin + kChunk, kHeader + channelBytes_[k]);
        const size_t n = end > begin ? size_t(end - begin) : 0;
        if (n) src_.read(fileOffset(k, begin), dst, n);
        std::memset(dst + n, 0, kChunk - n);
    }
    loadedChunk_ = chunk;
}

void MsvStream::decodeNextFrame() {
    const uint64_t at = kHeader + nextFrame_ * psadpcm::kFrameBytes;
    const uint64_t chunk = at / kChunk;
    if (chunk != loadedChunk_) loadChunk(chunk);
    const size_t off = size_t(at - chunk * kChunk);
    for (int k = 0; k < channels_; ++k)
        psadpcm::decodeFrame(chunks_.data() + size_t(k) * kChunk + off, state_[k], stage_ + k, size_t(channels_));
    ++nextFrame_;
    stagePos_ = 0;
    stageLen_ = psadpcm::kFrameSamples;
}

size_t MsvStream::read(int16_t* out, size_t frames) {
    size_t done = 0;
    const size_t nch = size_t(channels_);
    while (done < frames) {
        if (stagePos_ == stageLen_) {
            if (nextFrame_ >= frames_) break;
            decodeNextFrame();
            if (discard_) {
                const size_t skip = size_t(std::min<uint64_t>(discard_, stageLen_));
                stagePos_ = skip;
                discard_ -= skip;
            }
            continue;
        }
        const size_t n = std::min(frames - done, stageLen_ - stagePos_);
        std::memcpy(out + done * nch, stage_ + stagePos_ * nch, n * nch * sizeof(int16_t));
        stagePos_ += n;
        done += n;
    }
    position_ += done;
    return done;
}
