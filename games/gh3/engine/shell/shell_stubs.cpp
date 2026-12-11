// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// gh3shell only: symbols gd04's own build generates. The window icon is gd04's branding, which
// this project doesn't use (CLAUDE.md rule 5); an empty icon makes platform/app_icon.cpp skip it.
// Our own icon comes with the Vita LiveArea art.
#include <cstddef>
#include <cstdlib>

extern const unsigned char kGd04IconPng[] = {0};
extern const unsigned char kGd04IconSmallPng[] = {0};
extern const std::size_t kGd04IconPngSize = 0;
extern const std::size_t kGd04IconSmallPngSize = 0;

// The PS2's characters cast no dynamic shadow here: no shadow maps (they cost memory and a pass).
static const int gNoShadows = setenv("GD04_NO_SHADOWS", "1", 0);
