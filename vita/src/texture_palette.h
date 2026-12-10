// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// RGBA8 -> 8-bit paletted texture (GL_OES_compressed_paletted_texture,
// GL_PALETTE8_RGBA8_OES) for the Vita's video memory. gd01 expands the PS2's
// 4/8-bit paletted textures to RGBA8; a venue then needs well over the
// Vita's ~80 MB of free VRAM (hardware, 2026-11-10). Re-packing any image of
// at most 256 distinct colours is lossless and a quarter of the size.
#pragma once

#include <cstdint>
#include <vector>

struct Image;

namespace vita {

// Builds the GL_PALETTE8_RGBA8_OES data for one level: 256 RGBA8 palette
// entries (1024 bytes, unused ones zero) followed by one index byte per
// texel, rows top to bottom as given. Returns false (and leaves `out`
// unspecified) when the image has more than 256 distinct colours.
bool paletteRgba8(const uint8_t* rgba, int width, int height, std::vector<uint8_t>& out, int* colorsUsed = nullptr);

inline constexpr int kPalette8Bytes = 256 * 4;
inline constexpr int kPaletteMinTexels = 32 * 32;

// The paletted data of an image made ahead, on any thread: of the image as it
// is and as bleedTransparent leaves it (the menus draw both). Left empty for
// images that stay RGBA8.
void makePalettes(Image& image);
// Game thread: the next upload of `pixels` uses `made` (null: none).
void setPaletteMadeAhead(const void* pixels, const std::vector<uint8_t>* made);
const std::vector<uint8_t>* paletteMadeAhead(const void* pixels);

}  // namespace vita
