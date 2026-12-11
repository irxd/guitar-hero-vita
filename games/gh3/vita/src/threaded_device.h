// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#pragma once

#include <memory>

#include "render/device.h"

namespace vita {

// `inner` with its drawing on a thread of its own (core 2). The game thread records a frame's calls
// and hands them over at endFrame, so it is at most one frame ahead. What makes, destroys or reads
// something waits until the thread is idle and runs on the caller's: `inner`, and vitaGL below it,
// are only ever used by one thread at a time. GH3VITA_GL_THREAD=0 (args.txt): `inner` itself.
std::unique_ptr<gfx::RenderDevice> threadedDevice(std::unique_ptr<gfx::RenderDevice> inner);

}  // namespace vita
