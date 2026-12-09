// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "audio/adpcm.h"

namespace psadpcm {

namespace {
// Prediction filters (coefficients / 64). Filters 5..15 are invalid; treated as filter 0.
constexpr int kCoef[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
}  // namespace

void decodeFrame(const uint8_t* frame, State& state, int16_t* out, size_t stride) {
    const int shift = frame[0] & 15;
    const int filter = frame[0] >> 4;
    const int c1 = filter < 5 ? kCoef[filter][0] : 0;
    const int c2 = filter < 5 ? kCoef[filter][1] : 0;
    int h1 = state.h1, h2 = state.h2;
    for (size_t j = 0; j < kFrameSamples; ++j) {
        int nib = (frame[2 + j / 2] >> ((j & 1) * 4)) & 15;
        if (nib >= 8) nib -= 16;
        // C++20: << and >> on negative ints are defined (arithmetic), as Python's floor shifts.
        int s = ((nib << 12) >> shift) + ((h1 * c1 + h2 * c2) >> 6);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        out[j * stride] = int16_t(s);
        h2 = h1;
        h1 = s;
    }
    state.h1 = h1;
    state.h2 = h2;
}

}  // namespace psadpcm
