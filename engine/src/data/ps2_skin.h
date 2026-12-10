// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// GH3 PS2 skinned models (.skin: characters, instruments). See docs/ps2-models.md "Skins".
#pragma once

#include <cstddef>
#include <cstdint>

#include "data/scene.h"

namespace ps2skin {

bool isSkin(const uint8_t* data, size_t size);

// As gd04's scene. One material per mesh, its fields used so:
//   textures[0]  the texture's key in the pak's .stex       d8  0 opaque, 1 add, 3 blend
//   d4           the blend's fixed alpha (-1: the source's)  cc  1: the texture clamps
//   e8           the alpha test's reference (0: none; 128 = opaque)
// Throws std::runtime_error on a malformed file.
scene::Scene parse(const uint8_t* data, size_t size);

}  // namespace ps2skin
