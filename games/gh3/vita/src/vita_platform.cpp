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
//   vsnprintf, snprintf -> %zu, %td, %jd, %hhd rewritten for newlib without C99 formats
//   main              -> arguments from ux0:data/gh3vita/args.txt (the Vita has no argv)
//   SDL_GetBasePath   -> ux0:data/gh3vita/ (gd04 picks up the disc image there)
//   SDL_GetPrefPath   -> ux0:data/gh3vita/ (settings, saves)
//   SDL_CreateWindow  -> first adds a PS TV controller's L2 / R2 buttons to the triggers
//   SDL_SetLogOutputFunction -> the same function, run by a log writer thread
//   Mixer::frameTimeMs -> its steps measured for frameShown's line (GD04_PERF)
//   __cxa_throw       -> logs each C++ exception (bring-up aid)
#include "vita_platform.h"

#include <SDL3/SDL.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <vitaGL.h>

#include <malloc.h>
#include <strings.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <typeinfo>
#include <string>
#include <vector>

extern "C" {
// newlib's heap for the game's own allocations; vitaGL takes its pools from what is left (CDRAM first,
// then main RAM above kVglRamThreshold). The sister project's value; the PS2 data is much smaller than
// gd01's, to measure in P3.
int _newlib_heap_size_user = 224 * 1024 * 1024;
// The main thread's stack (the QScript VM recurses through script calls).
unsigned int sceUserMainThreadStackSize = 2 * 1024 * 1024;
// The real SDL function, behind -Wl,--wrap (the log writer below).
void __real_SDL_SetLogOutputFunction(SDL_LogOutputFunction callback, void* userdata);
}

namespace {

constexpr const char* kLogPath = "ux0:data/gh3vita/gh3vita.log";
constexpr const char* kArgsPath = "ux0:data/gh3vita/args.txt";
constexpr const char* kStderrPath = "ux0:data/gh3vita/stderr.log";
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

// Bring-up aid, GH3VITA_WATCHDOG=<seconds> (args.txt): when the log has not grown for that long, this
// thread faults on purpose, so the crash dump (tools/vita-loop.sh decodes it) shows where the main
// thread is stuck.
int watchdogThread(SceSize, void* argp) {
    const int limit = *static_cast<int*>(argp);
    SceOff last = -1;
    int still = 0;
    for (;;) {
        sceKernelDelayThread(1000 * 1000);
        SceIoStat st{};
        const SceOff size = sceIoGetstat(kLogPath, &st) < 0 ? -1 : st.st_size;
        still = size == last ? still + 1 : 0;
        last = size;
        if (still >= limit) {
            std::fprintf(stderr, "gh3vita: watchdog: the log has not grown for %d s; faulting for a crash dump\n", limit);
            *static_cast<volatile int*>(nullptr) = 0;
        }
    }
    return 0;
}

void startWatchdog() {
    static int seconds = 0;
    const char* v = std::getenv("GH3VITA_WATCHDOG");
    seconds = v ? std::atoi(v) : 0;
    if (seconds <= 0) return;
    const SceUID t = sceKernelCreateThread("gh3vita watchdog", watchdogThread, 64 /* highest user priority: busy workers must not starve it */, 0x4000, 0, 0, nullptr);
    if (t >= 0) sceKernelStartThread(t, sizeof seconds, &seconds);
}

// --- The log writer (from guitar-hero-vita) ------------------------------------------------------
// gd04's logToFile fflushes each line, and a write to the memory card blocks for 20-60 ms: on the game
// thread that lost a frame or more per line. Its function runs on this thread instead.
struct LogLine {
    int category;
    SDL_LogPriority priority;
    std::string message;
};
SDL_Mutex* gLogMutex = nullptr;
SDL_Condition* gLogWake = nullptr;     // a line queued
SDL_Condition* gLogDrained = nullptr;  // the queue emptied
std::deque<LogLine> gLogQueue;
bool gLogBusy = false;                 // the writer is writing a line
SDL_LogOutputFunction gLogInner = nullptr;
void* gLogInnerData = nullptr;
SDL_Thread* gLogThread = nullptr;
constexpr size_t kLogQueueMax = 2000;  // past it lines are dropped, and their number logged
unsigned gLogDropped = 0;

void asyncLogOutput(void*, int category, SDL_LogPriority priority, const char* message) {
    SDL_LockMutex(gLogMutex);
    if (gLogQueue.size() < kLogQueueMax) gLogQueue.push_back({category, priority, message ? message : ""});
    else ++gLogDropped;
    SDL_SignalCondition(gLogWake);
    SDL_UnlockMutex(gLogMutex);
}

int asyncLogThread(void*) {
    // Core 2, above the default priority: no busy thread may preempt it while it holds gLogMutex.
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_2);
    sceKernelChangeThreadPriority(0, sceKernelGetThreadCurrentPriority() - 9);
    SDL_LockMutex(gLogMutex);
    for (;;) {
        while (gLogQueue.empty()) {
            SDL_BroadcastCondition(gLogDrained);
            SDL_WaitCondition(gLogWake, gLogMutex);
        }
        LogLine line = std::move(gLogQueue.front());
        gLogQueue.pop_front();
        if (gLogDropped) line.message += " [" + std::to_string(gLogDropped) + " log lines dropped]", gLogDropped = 0;
        const SDL_LogOutputFunction out = gLogInner;
        void* data = gLogInnerData;
        gLogBusy = true;
        SDL_UnlockMutex(gLogMutex);
        if (out) out(data, line.category, line.priority, line.message.c_str());
        SDL_LockMutex(gLogMutex);
        gLogBusy = false;
    }
    return 0;
}

void asyncLogDrain() {
    SDL_LockMutex(gLogMutex);
    while (!gLogQueue.empty() || gLogBusy) SDL_WaitCondition(gLogDrained, gLogMutex);
    SDL_UnlockMutex(gLogMutex);
}

void asyncLogInstall(SDL_LogOutputFunction callback, void* userdata) {
    if (!gLogMutex) {
        gLogMutex = SDL_CreateMutex();
        gLogWake = SDL_CreateCondition();
        gLogDrained = SDL_CreateCondition();
        gLogThread = gLogMutex && gLogWake && gLogDrained ? SDL_CreateThread(asyncLogThread, "gh3vita log", nullptr) : nullptr;
    }
    if (!gLogThread) return __real_SDL_SetLogOutputFunction(callback, userdata);  // synchronous, as upstream
    asyncLogDrain();  // lines queued for the previous function go to it (closeLogFile closes its file next)
    SDL_LockMutex(gLogMutex);
    gLogInner = callback, gLogInnerData = userdata;
    SDL_UnlockMutex(gLogMutex);
    __real_SDL_SetLogOutputFunction(asyncLogOutput, nullptr);
}

// --- Smoothness figures (GD04_PERF) ---------------------------------------------------------------
// gd04's perf line averages, and leaves out what happens between its frames. These are what the eye
// sees: the time from one picture to the next, and how far the song (the highway) moved in it.
bool perfOn() {
    static const bool on = std::getenv("GD04_PERF") != nullptr;
    return on;
}
struct Smoothness {
    uint64_t lastShown = 0, windowStart = 0;
    int frames = 0, late = 0;     // late: over 20 ms (a vertical blank missed)
    double worstMs = 0;
    uint64_t songWall = 0;        // the song clock's last reading: when, and what
    double songMs = 0;
    int steps = 0, jumps = 0;     // jumps: the song moved 4 ms more or less than a picture's time
    double worstStep = 0;
} gSmooth;

}  // namespace

namespace vita {

void frameShown() {
    if (!perfOn()) return;
    Smoothness& s = gSmooth;
    const uint64_t now = SDL_GetTicksNS();
    if (s.lastShown) {
        const double ms = double(now - s.lastShown) / 1e6;
        ++s.frames;
        if (ms > 20) ++s.late;
        s.worstMs = std::max(s.worstMs, ms);
    }
    s.lastShown = now;
    if (!s.windowStart) s.windowStart = now;
    if (now - s.windowStart < 5'000'000'000ull) return;
    SDL_Log("vita: smoothness: %d pictures, %d late (worst gap %.1f ms); song clock: %d steps, %d off by over 4 ms (worst %+.1f ms)",
            s.frames, s.late, s.worstMs, s.steps, s.jumps, s.worstStep);
    s.windowStart = now, s.frames = s.late = s.steps = s.jumps = 0, s.worstMs = s.worstStep = 0;
}

void initVitaGl() {
    if (gVglReady) return;
    vglInitExtended(0, kScreenWidth, kScreenHeight, kVglRamThreshold, SCE_GXM_MULTISAMPLE_NONE);
    gVglReady = true;
    SDL_Log("vita: vitaGL ready: %s / %s; free VRAM %u KB, RAM %u KB", reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
            reinterpret_cast<const char*>(glGetString(GL_VERSION)), unsigned(vglMemFree(VGL_MEM_VRAM) >> 10),
            unsigned(vglMemFree(VGL_MEM_RAM) >> 10));
}

void logMemory() {
    // Its own switch: asking vitaGL and malloc for these can itself cost a frame.
    static const bool on = SDL_getenv("GH3VITA_MEMLOG") != nullptr;
    static uint64_t nextMs = 0;
    if (!on || SDL_GetTicks() < nextMs) return;
    nextMs = SDL_GetTicks() + 10000;
    const struct mallinfo m = mallinfo();
    SDL_Log("vita: memory: heap %u KB in use, %u KB peak, of %u KB; vitaGL free: VRAM %u KB, RAM %u KB", unsigned(m.uordblks) >> 10,
            unsigned(m.arena) >> 10, unsigned(_newlib_heap_size_user) >> 10, unsigned(vglMemFree(VGL_MEM_VRAM) >> 10),
            unsigned(vglMemFree(VGL_MEM_RAM) >> 10));
}

}  // namespace vita

extern "C" {

// One-shot command line: ux0:data/gh3vita/args.txt (whitespace separated, e.g. "--walktest quickplay")
// is read and deleted, so the next normal start is unaffected. NAME=value words set environment
// variables instead (GD04_FLOWLOG=1, ...).
int __real_main(int argc, char** argv);

// The first .iso in the data folder, found with sceIo: gd04 looks for one next to the program
// (platform/disc_picker.cpp, std::filesystem), but stat() with newlib's 32-bit off_t cannot describe
// a 4.3 GB file, so it is skipped there and gd04 waits on its "choose your disc" screen.
static std::string findDataIso() {
    const SceUID d = sceIoDopen("ux0:data/gh3vita");
    if (d < 0) return {};
    std::string found;
    SceIoDirent e{};
    while (found.empty() && sceIoDread(d, &e) > 0) {
        const size_t n = std::strlen(e.d_name);
        if (n > 4 && SCE_S_ISREG(e.d_stat.st_mode) && strcasecmp(e.d_name + n - 4, ".iso") == 0)
            found = std::string(vita::kDataDir) + e.d_name;
    }
    sceIoDclose(d);
    return found;
}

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
    // The disc image as the first argument (a path in args.txt, later, still wins).
    if (std::string iso = findDataIso(); !iso.empty()) words.insert(words.begin(), iso);
    for (std::string& w : words) args.push_back(w.data());
    args.push_back(nullptr);
    // gd04 prints its fatal errors (no window, no renderer) to stderr: kept in a file.
    std::freopen(kStderrPath, "w", stderr);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    startWatchdog();
    for (size_t i = 1; i + 1 < args.size(); ++i) std::fprintf(stderr, "gh3vita: argument %u: %s\n", unsigned(i), args[i]);
    const int code = __real_main(int(args.size() - 1), args.data());
    std::fprintf(stderr, "gh3vita: main returned %d\n", code);
    // Out explicitly: returning from main has left the process running (SDL's shutdown with vitaGL
    // owning the display) [verify which part].
    sceKernelExitProcess(code);
    return code;
}

const char* __wrap_SDL_GetBasePath(void) { return vita::kDataDir; }

char* __wrap_SDL_GetPrefPath(const char* /*org*/, const char* /*app*/) { return SDL_strdup(vita::kDataDir); }

// A PS TV controller's digital L2 / R2 (joystick b12 / b13) added to the triggers, for Button Layout 3
// (from guitar-hero-vita) [verify on a PS TV]. The handheld has neither. Done when the window is made:
// SDL_Init has opened the gamepads by then. All Vita pads share one GUID.
static void addTriggerButtons() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    if (!ids || count == 0) {
        SDL_free(ids);
        SDL_Log("vita: no joystick yet; L2 / R2 buttons not added to the triggers");
        return;
    }
    const SDL_GUID guid = SDL_GetJoystickGUIDForID(ids[0]);
    SDL_free(ids);
    char* mapping = SDL_GetGamepadMappingForGUID(guid);
    if (!mapping) {
        SDL_Log("vita: no gamepad mapping for the Vita pad (%s); L2 / R2 buttons not added", SDL_GetError());
        return;
    }
    std::string m = mapping;
    SDL_free(mapping);
    if (m.find("lefttrigger:b12") != std::string::npos) return;
    if (!m.empty() && m.back() != ',') m += ',';
    m += "lefttrigger:b12,righttrigger:b13,";
    if (SDL_AddGamepadMapping(m.c_str()) < 0) SDL_Log("vita: L2 / R2 mapping refused: %s", SDL_GetError());
}

SDL_Window* __real_SDL_CreateWindow(const char* title, int w, int h, SDL_WindowFlags flags);

SDL_Window* __wrap_SDL_CreateWindow(const char* title, int w, int h, SDL_WindowFlags flags) {
    addTriggerButtons();
    return __real_SDL_CreateWindow(title, w, h, flags);
}

// VitaSDK's newlib is built without C99 formats (_WANT_IO_C99_FORMATS unset): %zu, %td, %jd and %hhd
// print literally and leave their argument for the next specifier, which then reads the wrong one.
// SDL_Log reaches newlib through vsnprintf; gd04 also calls snprintf with %zx. Both get the format
// rewritten: z and t dropped (size_t and ptrdiff_t are 32-bit here), j -> ll, hh -> h.
int __real_vsnprintf(char* buf, size_t size, const char* fmt, va_list ap);

static const char* c99Format(const char* fmt, char* out, size_t outSize) {
    bool changed = false;
    size_t o = 0;
    for (const char* p = fmt; *p && o + 3 < outSize; ++p) {
        out[o++] = *p;
        if (*p != '%') continue;
        if (p[1] == '%') {
            out[o++] = *++p;
            continue;
        }
        while (p[1] && o + 3 < outSize && std::strchr("-+ #0123456789.*", p[1])) out[o++] = *++p;
        if (p[1] == 'z' || p[1] == 't') ++p, changed = true;
        else if (p[1] == 'j') ++p, out[o++] = 'l', out[o++] = 'l', changed = true;
        else if (p[1] == 'h' && p[2] == 'h') ++p, changed = true;
    }
    if (!changed || o + 3 >= outSize) return fmt;  // nothing to do, or too long: as given
    out[o] = 0;
    return out;
}

int __wrap_vsnprintf(char* buf, size_t size, const char* fmt, va_list ap) {
    char fixed[1024];
    return __real_vsnprintf(buf, size, c99Format(fmt, fixed, sizeof fixed), ap);
}

int __wrap_snprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char fixed[1024];
    const int n = __real_vsnprintf(buf, size, c99Format(fmt, fixed, sizeof fixed), ap);
    va_end(ap);
    return n;
}

void __wrap_SDL_SetLogOutputFunction(SDL_LogOutputFunction callback, void* userdata) { asyncLogInstall(callback, userdata); }

// Mixer::frameTimeMs (audio/mixer.h), the clock the highway is drawn by.
double __real__ZN5Mixer11frameTimeMsEv(void* mixer);
double __wrap__ZN5Mixer11frameTimeMsEv(void* mixer) {
    const double ms = __real__ZN5Mixer11frameTimeMsEv(mixer);
    if (!perfOn()) return ms;
    Smoothness& s = gSmooth;
    const uint64_t now = SDL_GetTicksNS();
    // Steps of a playing song only: not across a pause or a new song.
    if (const double wall = double(now - s.songWall) / 1e6, step = ms - s.songMs; s.songWall && wall < 200 && step > 0 && step < 1000) {
        ++s.steps;
        // Against the screen's whole refreshes, not the wall clock: what shows as a jerk.
        const double off = step - std::max(1.0, std::round(wall / 16.683)) * 16.683;
        if (std::fabs(off) > 4) ++s.jumps;
        if (std::fabs(off) > std::fabs(s.worstStep)) s.worstStep = off;
    }
    s.songWall = now, s.songMs = ms;
    return ms;
}

// Bring-up aid: every C++ exception thrown, with its type and message, in the log (gd04 catches
// some and only shows them on screen). GH3VITA_TRACE=0 turns it off.
[[noreturn]] void __real___cxa_throw(void* thrown, std::type_info* type, void (*destroy)(void*));

[[noreturn]] void __wrap___cxa_throw(void* thrown, std::type_info* type, void (*destroy)(void*)) {
    static const bool on = [] {
        const char* v = std::getenv("GH3VITA_TRACE");
        return !v || std::strcmp(v, "0") != 0;
    }();
    if (on) {
        void* obj = thrown;
        const char* what = typeid(std::exception).__do_catch(type, &obj, 1) ? static_cast<std::exception*>(obj)->what() : "";
        SDL_Log("vita trace: C++ exception %s: %s", type->name(), what);
    }
    __real___cxa_throw(thrown, type, destroy);
}

}  // extern "C"
