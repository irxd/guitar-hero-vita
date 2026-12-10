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
// Each shown picture, from the device: with GD04_PERF, how evenly they and the song clock step (every 5 s).
void frameShown();
// With GH3VITA_MEMLOG: the memory in use, logged every 10 seconds (the device calls it each frame).
void logMemory();

}  // namespace vita
