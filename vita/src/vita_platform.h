// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The Vita platform layer (vita_platform.cpp): the data folder, vitaGL start-up and the screen size.
#pragma once

namespace vita {

inline constexpr const char* kDataDir = "ux0:data/gh3vita/";
inline constexpr int kScreenWidth = 960, kScreenHeight = 544;

// Starts vitaGL once (the render device calls it when it is made); later calls do nothing.
void initVitaGl();

}  // namespace vita
