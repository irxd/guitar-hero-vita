// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: the Vita build has one graphics
// backend, gd04's "local" device (ours on vitaGL, vita/gd04/render/gl_device.cpp); gd-engine-core's
// render backends (OpenGL 3, SDL GPU, Vulkan) are not built.
#include "render/core_backend.h"

#include <SDL3/SDL.h>

namespace gfx {

const char* backendId(Backend b) {
    switch (b) {
    case Backend::Local: return "local";
    case Backend::OpenGL3: return "opengl3";
    case Backend::Sdl3: return "sdl3";
    case Backend::Vulkan: return "vulkan";
    }
    return "local";
}

Backend chosenBackend(const std::string& saved) {
    if (!saved.empty() && saved != "local") SDL_Log("graphics backend: %s: not in the Vita build; using local", saved.c_str());
    return Backend::Local;
}

SDL_WindowFlags prepareWindowFor(Backend) { return prepareWindow(); }

namespace {
Backend g_renderer = Backend::Local;
}  // namespace

void setRendererBackend(Backend b) { g_renderer = b; }
Backend rendererBackend() { return g_renderer; }

std::unique_ptr<RenderDevice> createCoreDevice(Backend b, SDL_Window*, std::string& error) {
    error = std::string("graphics backend ") + backendId(b) + ": not in the Vita build";
    SDL_Log("%s", error.c_str());
    return nullptr;
}

}  // namespace gfx
