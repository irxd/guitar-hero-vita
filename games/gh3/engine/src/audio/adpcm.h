// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Sony PS-ADPCM ("VAG") decoding: 16-byte frames of 28 4-bit samples. Byte 0: filter (high nibble)
// and shift (low nibble); byte 1: flags (ignored here: MSVp streams have none); bytes 2..15: the
// nibbles, low nibble first. Same arithmetic as tools/ps2/msv.py (results match sample for sample).
#pragma once

#include <cstddef>
#include <cstdint>

namespace psadpcm {

constexpr size_t kFrameBytes = 16;
constexpr size_t kFrameSamples = 28;

// The decoder history of one channel.
struct State {
    int h1 = 0;
    int h2 = 0;
};

// Decodes one frame into out[0], out[stride], ..., out[27 * stride].
void decodeFrame(const uint8_t* frame, State& state, int16_t* out, size_t stride);

}  // namespace psadpcm
