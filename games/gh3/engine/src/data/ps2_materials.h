// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#pragma once

#include <cstdint>

// A small pak member of our own (not on the disc): material -> texture links that gd04 learns from a
// 360 scene's materials and that the PS2 data gives another way. data/pak.cpp adds it to a pak as a
// ".scn" member; data/scene.cpp's parse() returns its links as materials (no geometry).
// Layout, little-endian: the 8 bytes kPs2MaterialsMagic, u32 count, then count x (u32 material key,
// u32 texture key).
namespace ps2mat {
inline constexpr char kMagic[8] = {'G', 'H', '3', 'P', 'S', '2', 'M', 'T'};
}  // namespace ps2mat
