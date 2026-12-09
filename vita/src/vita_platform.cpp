// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita platform layer for gh3vita (the GH3 PS2 reimplementation). Based on guitar-hero-vita's
// vita/src/vita_platform.cpp, reduced to what gd04's engine needs: its render device is our own
// (vita/gd04/render/gl_device.cpp), so no GL calls are redirected here.
//
// Before main: the data folder ux0:data/gh3vita/ is made, GD04_LOG points gd04's log at
// ux0:data/gh3vita/gh3vita.log (main.cpp's openLogFile), GD04_WINDOW_SIZE asks for the Vita's screen,
// and the clocks go to their maximum.
// Linker redirects (-Wl,--wrap=<symbol>, vita/CMakeLists.txt):
//   main              -> arguments from ux0:data/gh3vita/args.txt (the Vita has no argv)
//   SDL_GetBasePath   -> ux0:data/gh3vita/ (gd04 picks up the disc image there)
//   SDL_GetPrefPath   -> ux0:data/gh3vita/ (settings, saves)
#include "vita_platform.h"

#include <SDL3/SDL.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/power.h>
#include <vitaGL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
// newlib's heap for the game's own allocations; vitaGL takes its pools from what is left (CDRAM first,
// then main RAM above kVglRamThreshold). The sister project's value; the PS2 data is much smaller than
// gd01's, to measure in P3.
int _newlib_heap_size_user = 224 * 1024 * 1024;
// The main thread's stack (the QScript VM recurses through script calls).
unsigned int sceUserMainThreadStackSize = 2 * 1024 * 1024;
}

namespace {

constexpr const char* kLogPath = "ux0:data/gh3vita/gh3vita.log";
constexpr const char* kArgsPath = "ux0:data/gh3vita/args.txt";
constexpr int kVglRamThreshold = 16 * 1024 * 1024;
bool gVglReady = false;

__attribute__((constructor)) void vitaEarlyInit() {
    sceIoMkdir("ux0:data/gh3vita", 0777);
    setenv("GD04_LOG", kLogPath, 0);
    setenv("GD04_WINDOW_SIZE", "960x544", 0);
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
}

}  // namespace

namespace vita {

void initVitaGl() {
    if (gVglReady) return;
    vglInitExtended(0, kScreenWidth, kScreenHeight, kVglRamThreshold, SCE_GXM_MULTISAMPLE_NONE);
    gVglReady = true;
    SDL_Log("vita: vitaGL ready: %s / %s; free VRAM %u KB, RAM %u KB", reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
            reinterpret_cast<const char*>(glGetString(GL_VERSION)), unsigned(vglMemFree(VGL_MEM_VRAM) >> 10),
            unsigned(vglMemFree(VGL_MEM_RAM) >> 10));
}

}  // namespace vita

extern "C" {

// One-shot command line: ux0:data/gh3vita/args.txt (whitespace separated, e.g. "--walktest quickplay")
// is read and deleted, so the next normal start is unaffected. NAME=value words set environment
// variables instead (GD04_FLOWLOG=1, ...).
int __real_main(int argc, char** argv);

int __wrap_main(int argc, char** argv) {
    static std::vector<std::string> words;
    static std::vector<char*> args;
    args.push_back(argc > 0 ? argv[0] : const_cast<char*>("gh3vita"));
    if (std::FILE* f = std::fopen(kArgsPath, "r")) {
        char word[512];
        while (std::fscanf(f, "%511s", word) == 1) {
            if (const char* eq = std::strchr(word, '='); eq && word[0] != '-') {
                setenv(std::string(word, size_t(eq - word)).c_str(), eq + 1, 1);
                continue;
            }
            words.emplace_back(word);
        }
        std::fclose(f);
        sceIoRemove(kArgsPath);
    }
    for (std::string& w : words) args.push_back(w.data());
    args.push_back(nullptr);
    return __real_main(int(args.size() - 1), args.data());
}

const char* __wrap_SDL_GetBasePath(void) { return vita::kDataDir; }

char* __wrap_SDL_GetPrefPath(const char* /*org*/, const char* /*app*/) { return SDL_strdup(vita::kDataDir); }

}  // extern "C"
