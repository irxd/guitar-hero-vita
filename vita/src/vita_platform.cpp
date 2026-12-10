// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita platform layer for gd01. The upstream sources stay unmodified: the
// linker redirects (-Wl,--wrap=<symbol>, see vita/CMakeLists.txt) the SDL
// calls listed below to the __wrap_ functions in this file.
//
//   SDL_CreateWindow         -> a plain 960x544 SDL window (vitaGL owns the display)
//   SDL_GL_CreateContext     -> vglInitExtended on first use, a dummy context handle
//   SDL_GL_DestroyContext    -> no-op (the vitaGL context lives for the whole run)
//   SDL_GL_MakeCurrent       -> no-op
//   SDL_GL_SwapWindow        -> vglSwapBuffers
//   SDL_GL_SetSwapInterval   -> accepted (vitaGL waits for vblank itself)
//   SDL_GL_GetProcAddress    -> vglGetProcAddress, plus stand-ins for the five
//                               functions vitaGL lacks (logged once each)
//   SDL_GL_ExtensionSupported-> vitaGL's GL_EXTENSIONS string
//   SDL_GetBasePath          -> ux0:data/ghvita/ (the ISO is picked up there)
//   SDL_GetPrefPath          -> ux0:data/ghvita/ (config, career, enhanced settings)
//   SDL_SetLogOutputFunction -> the same function, run by a log writer thread
//   sceCtrlPeekBufferPositive2 (SDL's Vita joystick driver) -> port 1 is read as port 0
//
// Before main: the data folder is created, GD01_LOG points the log at
// ux0:data/ghvita/ghvita.log (main.cpp's openLogFile), and the clocks go to max.
#include <vitaGL.h>

#include <SDL3/SDL.h>

#include <malloc.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

#include <algorithm>
#include <cstdarg>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "gl_thread.h"
#include "glsl_es100.h"
#include "texture_palette.h"
#include "vita_display.h"
#include "vita_profile.h"

// newlib heap for the game's own allocations. vitaGL takes its memory from
// separate pools (CDRAM first, then RAM above the threshold set at init).
// 192 MB ran out in the quick play character preview (hardware,
// 2026-11-10, before paletted textures); extended memory mode (ATTRIBUTE2=12
// in the SFO, vita/CMakeLists.txt) gives the room. 224 MB since 2026-12-08:
// vitaGL's RAM pool is the main RAM left after this heap (less a 16 MB
// threshold), and with the menus' panels loaded a venue song found it empty
// (free VRAM 0, RAM 0 at "song ready", an 8 s frame after). 256 MB left the
// pool ~37 MB; menus + a venue song peak at ~160 MB of heap (the old 229 MB
// peak was --song's next song with the venue kept, test path only).
extern "C" {
int _newlib_heap_size_user = 224 * 1024 * 1024;
// vitaGL internals (gxm.c, pinned vitaGL e1473ff; tools/build-vitagl.sh): its
// garbage collector's semaphores, [0] push (run a cycle), [1] pull (free
// slots), used by vita::flushGpuFrees. Recheck on a vitaGL update.
extern SceUID gc_mutex[2];
// The real SDL function, behind -Wl,--wrap (asynchronous log below).
void __real_SDL_SetLogOutputFunction(SDL_LogOutputFunction callback, void* userdata);
}

namespace {

constexpr const char* kDataDir = "ux0:data/ghvita/";
constexpr const char* kLogPath = "ux0:data/ghvita/ghvita.log";
constexpr const char* kArgsPath = "ux0:data/ghvita/args.txt";
constexpr int kScreenWidth = 960, kScreenHeight = 544;
constexpr int kVglRamThreshold = 16 * 1024 * 1024;
constexpr int kVglPhycontReserve = 8 * 1024 * 1024;  // the H.264 decoder library (song videos): 5.5 MB at 640x368, 4 refs
constexpr int kVglCdialogMem = 0x8C6000;  // vitaGL's SCE_KERNEL_MAX_MAIN_CDIALOG_MEM_SIZE (mem_utils.h, not exported)
constexpr int kVglPurgeFreq = 4;  // vitaGL's FRAME_PURGE_FREQ (shared.h): frame slots of deferred frees

bool gVglReady = false;
int gContextToken = 0;  // its address is the one SDL_GLContext handed out

// --- Memory diagnostics --------------------------------------------------
// A failed allocation is written to memory.log with its size. Nothing on
// that path allocates (fixed buffer, sceClib, sceIo), so it works when the
// heap is exhausted. It is a separate file: main.cpp's log FILE has its own
// write position and would overwrite lines appended behind its back.
constexpr const char* kMemoryLogPath = "ux0:data/ghvita/memory.log";
constexpr uint64_t kMemoryReportNs = 10'000'000'000ull;  // ghvita.log report every 10 s
uint64_t gNextMemoryReport = 0;
size_t gPeakHeapUsed = 0;
// The textures alive now (uploaded at level 0 and not deleted), for the memory
// line: their level-0 size (an RGBA texture's mip levels add up to a third
// more) and whether it is paletted (below). Until v0.2.2 the line counted
// every upload ever made, so a movie's frames or a freed venue kept adding.
struct LiveTexture {
    uint32_t bytes;
    uint32_t rgbaBytes;  // its size as RGBA8 (what paletting saved: rgbaBytes - bytes)
    bool paletted;
    uint16_t era;  // gTextureEra at its first upload
    uint16_t w, h;
};
std::unordered_map<GLuint, LiveTexture> gLiveTextures;
// Texture eras, for finding leaks across songs: 0 = boot and the menus before
// the first song; each song load / ready line starts the next (odd = loading a
// song, even = playing it and the menus after it).
uint16_t gTextureEra = 0;

// --- Frame statistics ------------------------------------------------------
// Every 5 s, ghvita.log gets the frame rate and, per frame, the CPU time
// between swaps (the game's own work), the time spent in vglSwapBuffers
// (waiting for the GPU / vblank: high when GPU bound), the draw calls and
// the vertex/index data uploaded. Hooks: glDrawArrays, glDrawElements,
// glBufferData, glBufferSubData.
constexpr bool kFrameStats = true;
constexpr uint64_t kFrameStatsNs = 5'000'000'000ull;
struct FrameStats {
    uint64_t frames = 0, cpuNs = 0, swapNs = 0, draws = 0, bufferBytes = 0, culled = 0;
    uint64_t maxFrameNs = 0, slowFrames = 0;  // frame interval (swap to swap); slow: over two vblanks
    uint64_t late60 = 0;                      // frames over 17 ms: one missed vblank at 60 FPS
    uint64_t gpuTailNs = 0, maxGpuTailNs = 0;  // GHVITA_GPUTIME: glFinish after the swap
};
FrameStats gFrame;
// GHVITA_GPUTIME=1 (args.txt, measuring only): glFinish right after each swap,
// timed. The GPU's tile (fragment) work starts when the scene ends at the
// swap, so this is about the GPU time a frame needs after the CPU is done:
// with it under ~16 ms the GPU leaves room for 60 FPS. It serialises CPU and
// GPU, so the fps of such a run is not the game's.
bool gGpuTime = false;
uint64_t gFrameStatsStart = 0, gLastSwapEnd = 0;

// Frame phases (vita_profile.h): time, draw calls and time inside vitaGL's
// draw calls per phase, summed over the report window.
struct PhaseStats {
    const char* name = nullptr;
    uint64_t ns = 0, draws = 0, submitNs = 0, readbacks = 0, readbackNs = 0;
};
constexpr int kMaxPhases = 32;
PhaseStats gPhases[kMaxPhases];
uint64_t gFrameNs[kMaxPhases];  // this frame's time per phase (slow frame reports)
int gSpikeReports = 0;          // slow frame lines in the current window
// Phase timing costs time itself: a clock read is 1.3 us on the Vita
// (hardware, 2026-11-11), and level 2 reads it 4 times per mesh draw (3-4 ms
// a song frame). GHVITA_PHASES (args.txt): 0 off (default: the fps line
// only), 1 frame phases, 2 also nested phases and per-draw vitaGL time.
int gPhaseLevel = 0;
int gPhaseCount = 0, gPhase = -1;
uint64_t gPhaseStart = 0;
const char* const kLoopPhase = "loop";

// The frame stats' and phases' clock, in ns: sceKernelGetProcessTimeLow costs
// 0.33 us a call, SDL_GetTicksNS 1.4 us (hardware, 2026-11-12), and level 2
// reads it around every draw. Its 32-bit microseconds wrap every 71 minutes:
// extended here (main thread only).
uint64_t phaseNow() {
    static uint32_t last = 0;
    static uint64_t high = 0;
    const uint32_t us = sceKernelGetProcessTimeLow();
    if (us < last) high += 1ull << 32;
    last = us;
    return (high + us) * 1000;
}

int phaseSlot(const char* name) {
    for (int i = 0; i < gPhaseCount; ++i)
        if (gPhases[i].name == name) return i;
    if (gPhaseCount == kMaxPhases) return kMaxPhases - 1;  // the last slot takes the overflow
    gPhases[gPhaseCount].name = name;
    return gPhaseCount++;
}

void switchPhase(const char* name, uint64_t now) {
    if (gPhase >= 0 && gPhaseStart) gPhases[gPhase].ns += now - gPhaseStart, gFrameNs[gPhase] += now - gPhaseStart;
    gPhase = name ? phaseSlot(name) : -1;
    gPhaseStart = now;
}

// A draw call: counted (and its vitaGL time added) to the current phase.
struct DrawTimer {
    uint64_t start = gPhaseLevel >= 2 ? phaseNow() : 0;
    ~DrawTimer() {
        if (gPhaseLevel < 1 || gPhase < 0) return;
        ++gPhases[gPhase].draws;  // counted from level 1 (free), timed from level 2
        if (gPhaseLevel >= 2) gPhases[gPhase].submitNs += phaseNow() - start;
    }
};

// A framebuffer readback (glReadPixels, glCopyTexSubImage2D,
// glBlitFramebuffer): on vitaGL these wait for the GPU to finish the frame so
// far, so their time is GPU time showing up on the CPU.
struct ReadbackTimer {
    uint64_t start = phaseNow();
    ~ReadbackTimer() {
        if (gPhase < 0) return;
        gPhases[gPhase].readbackNs += phaseNow() - start;
        ++gPhases[gPhase].readbacks;
    }
};

using ReadPixelsFn = void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
using CopyTexSubImage2DFn = void (*)(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei);
using BlitFramebufferFn = void (*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
ReadPixelsFn realReadPixels = nullptr;
CopyTexSubImage2DFn realCopyTexSubImage2D = nullptr;
BlitFramebufferFn realBlitFramebuffer = nullptr;

void hookReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void* pixels) {
    ReadbackTimer timer;
    realReadPixels(x, y, w, h, format, type, pixels);
}

void hookCopyTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h) {
    ReadbackTimer timer;
    realCopyTexSubImage2D(target, level, xo, yo, x, y, w, h);
}

void hookBlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1,
                         GLbitfield mask, GLenum filter) {
    ReadbackTimer timer;
    realBlitFramebuffer(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
}

void reportPhases(double frames) {
    if (gPhaseCount == 0) return;
    std::string line = "vita: phases (ms per frame: draws in ms | readbacks in ms):";
    char part[128];
    for (int i = 0; i < gPhaseCount; ++i) {
        const PhaseStats& ph = gPhases[i];
        int n = std::snprintf(part, sizeof part, " %s %.1f", ph.name, double(ph.ns) / 1e6 / frames);
        if (ph.draws)
            n += std::snprintf(part + n, sizeof part - n, " (%.0f draws %.1f)", double(ph.draws) / frames,
                               double(ph.submitNs) / 1e6 / frames);
        if (ph.readbacks)
            std::snprintf(part + n, sizeof part - n, " (%.1f readbacks %.1f)", double(ph.readbacks) / frames,
                          double(ph.readbackNs) / 1e6 / frames);
        line += part;
        line += ';';
        gPhases[i].ns = gPhases[i].draws = gPhases[i].submitNs = gPhases[i].readbacks = gPhases[i].readbackNs = 0;
    }
    SDL_Log("%s", line.c_str());
}

using DrawElementsFn = void (*)(GLenum, GLsizei, GLenum, const void*);
using BufferDataFn = void (*)(GLenum, GLsizeiptr, const void*, GLenum);
using BufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, const void*);
DrawElementsFn realDrawElements = nullptr;
BufferDataFn realBufferData = nullptr;
BufferSubDataFn realBufferSubData = nullptr;

void hookDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
    ++gFrame.draws;
    DrawTimer timer;
    realDrawElements(mode, count, type, indices);
}

void hookBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
    if (data) gFrame.bufferBytes += uint64_t(size);
    realBufferData(target, size, data, usage);
}

void hookBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
    gFrame.bufferBytes += uint64_t(size);
    realBufferSubData(target, offset, size, data);
}

void frameStatsSwap(uint64_t swapStart, uint64_t swapEnd) {
    switchPhase("swap", swapStart);
    switchPhase(kLoopPhase, swapEnd);
    if (gLastSwapEnd) {
        gFrame.cpuNs += swapStart - gLastSwapEnd;
        // A frame over 34 ms misses the 30 fps pair of vblanks and stays a
        // third one (20 fps for that frame): the dips a 5 s average hides.
        const uint64_t frameNs = swapEnd - gLastSwapEnd, cpuNs = swapStart - gLastSwapEnd;
        gFrame.maxFrameNs = std::max(gFrame.maxFrameNs, frameNs);
        if (frameNs > 34'000'000ull) ++gFrame.slowFrames;
        if (frameNs > 17'500'000ull) ++gFrame.late60;
        static const uint64_t spikeNs = [] {  // GHVITA_SPIKE_MS (args.txt): the slow frame report's threshold
            const char* e = std::getenv("GHVITA_SPIKE_MS");
            return uint64_t((e ? std::atof(e) : 34.0) * 1e6);
        }();
        if (gPhaseLevel > 0 && frameNs > spikeNs && gSpikeReports < 12) {
            ++gSpikeReports;
            std::string line;
            char part[96];
            for (int pass = 0; pass < 4; ++pass) {  // the four longest phases
                int best = -1;
                for (int i = 0; i < gPhaseCount; ++i)
                    if (gFrameNs[i] > 0 && (best < 0 || gFrameNs[i] > gFrameNs[best])) best = i;
                if (best < 0) break;
                std::snprintf(part, sizeof part, " %s %.1f;", gPhases[best].name, double(gFrameNs[best]) / 1e6);
                line += part;
                gFrameNs[best] = 0;
            }
            SDL_Log("vita: slow frame: %.1f ms, cpu %.1f ms, swap wait %.1f ms (frame %u in window), longest:%s",
                    double(frameNs) / 1e6, double(cpuNs) / 1e6, double(swapEnd - swapStart) / 1e6,
                    unsigned(gFrame.frames), line.c_str());
        }
    }
    for (uint64_t& ns : gFrameNs) ns = 0;
    gFrame.swapNs += swapEnd - swapStart;
    ++gFrame.frames;
    gLastSwapEnd = swapEnd;
    if (!gFrameStatsStart) {
        gFrameStatsStart = swapEnd;
        return;
    }
    if (swapEnd - gFrameStatsStart < kFrameStatsNs) return;
    if (gPhaseLevel == 0) {  // normal play: no periodic log line (see the memory report)
        gFrame = {};
        gFrameStatsStart = swapEnd;
        return;
    }
    const double seconds = double(swapEnd - gFrameStatsStart) / 1e9, f = double(gFrame.frames);
    SDL_Log("vita: perf: %.1f fps; per frame: cpu %.1f ms, swap wait %.1f ms, %.0f draws (%.0f culled), %.0f KB buffer uploads; "
            "slowest frame %.1f ms, %u over 17 ms, %u over 34 ms",
            f / seconds, double(gFrame.cpuNs) / 1e6 / f, double(gFrame.swapNs) / 1e6 / f, double(gFrame.draws) / f,
            double(gFrame.culled) / f, double(gFrame.bufferBytes) / 1024.0 / f, double(gFrame.maxFrameNs) / 1e6,
            unsigned(gFrame.late60), unsigned(gFrame.slowFrames));
    if (gGpuTime)
        SDL_Log("vita: gpu tail (glFinish after swap): %.1f ms a frame, max %.1f ms", double(gFrame.gpuTailNs) / 1e6 / f,
                double(gFrame.maxGpuTailNs) / 1e6);
    gSpikeReports = 0;
    if (gPhaseLevel > 0) reportPhases(f);
    vita::glthread::report(f);
    gFrame = {};
    gFrameStatsStart = swapEnd;
}

void rawLog(const char* path, const char* fmt, ...) {
    char line[256];
    va_list args;
    va_start(args, fmt);
    int n = sceClibVsnprintf(line, sizeof line - 1, fmt, args);
    va_end(args);
    if (n < 0) return;
    if (n > int(sizeof line) - 2) n = int(sizeof line) - 2;
    line[n++] = '\n';
    SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0) return;
    sceIoWrite(fd, line, SceSize(n));
    sceIoClose(fd);
}

void logAllocFailure(const char* what, size_t size) {
    const struct mallinfo mi = mallinfo();
    rawLog(kMemoryLogPath, "%s(%u) FAILED: heap in use %u KB, arena %u KB, heap size %u KB", what, unsigned(size),
           unsigned(mi.uordblks >> 10), unsigned(mi.arena >> 10), unsigned(_newlib_heap_size_user >> 10));
}

// vitaGL's free memory (vglMemFree) walks its heaps: the two calls took 7-15 ms,
// after a drain of up to 17 ms for the render thread to go idle; every 10 s
// that made a 45-63 ms frame in measured runs (hardware, 2026-11-17). So the
// periodic report has the heap only, unless GHVITA_GPU_MEMORY=1 (args.txt).
void reportMemory(const char* when, bool gpu) {
    const struct mallinfo mi = mallinfo();
    if (size_t(mi.uordblks) > gPeakHeapUsed) gPeakHeapUsed = size_t(mi.uordblks);
    char gpuPart[64] = "";
    if (gpu) {
        vita::glthread::Direct direct;
        std::snprintf(gpuPart, sizeof gpuPart, "; vitaGL free VRAM %u MB, RAM %u MB", unsigned(vglMemFree(VGL_MEM_VRAM) >> 20),
                      unsigned(vglMemFree(VGL_MEM_RAM) >> 20));
    }
    unsigned paletted = 0, rgba = 0;
    uint64_t palettedBytes = 0, rgbaBytes = 0, savedBytes = 0;
    for (const auto& [tex, t] : gLiveTextures) {
        if (t.paletted) ++paletted, palettedBytes += t.bytes, savedBytes += t.rgbaBytes - t.bytes;
        else ++rgba, rgbaBytes += t.bytes;
    }
    SDL_Log("vita: memory [%s]: heap %u / %u MB (peak %u MB)%s; live textures: %u paletted (%u MB, %u MB saved), %u RGBA (%u MB)",
            when, unsigned(mi.uordblks >> 20), unsigned(_newlib_heap_size_user >> 20), unsigned(gPeakHeapUsed >> 20), gpuPart,
            paletted, unsigned(palettedBytes >> 20), unsigned(savedBytes >> 20), rgba, unsigned(rgbaBytes >> 20));
}

// --- Stand-ins for GL functions vitaGL does not have ---------------------
// Fence sync objects: vitaGL has none. gd01 only uses them in
// Renderer::endFrame, to keep at most two frames in flight, which vitaGL's
// triple-buffered swap chain already bounds. So a fence is always
// "signalled", with no wait. (A glFinish here made the CPU wait for the GPU
// to finish every frame right after the swap: CPU and GPU never overlapped,
// 22-25 ms of each song frame, hardware 2026-11-10.)
constexpr unsigned kGlAlreadySignaled = 0x911A;
void* standinFenceSync(unsigned /*condition*/, unsigned /*flags*/) { return reinterpret_cast<void*>(uintptr_t(1)); }
unsigned standinClientWaitSync(void* /*sync*/, unsigned /*flags*/, uint64_t /*timeout*/) { return kGlAlreadySignaled; }
void standinDeleteSync(void* /*sync*/) {}
// GPU timer queries (performance overlay only): no timings on Vita, 0 ns.
void standinQueryCounter(unsigned /*id*/, unsigned /*target*/) {}
void standinGetQueryObjectui64v(unsigned /*id*/, unsigned /*pname*/, uint64_t* params) {
    if (params) *params = 0;
}

struct Standin {
    const char* name;
    SDL_FunctionPointer fn;
    bool logged;
};
Standin gStandins[] = {
    {"glFenceSync", reinterpret_cast<SDL_FunctionPointer>(standinFenceSync), false},
    {"glClientWaitSync", reinterpret_cast<SDL_FunctionPointer>(standinClientWaitSync), false},
    {"glDeleteSync", reinterpret_cast<SDL_FunctionPointer>(standinDeleteSync), false},
    {"glQueryCounter", reinterpret_cast<SDL_FunctionPointer>(standinQueryCounter), false},
    {"glGetQueryObjectui64v", reinterpret_cast<SDL_FunctionPointer>(standinGetQueryObjectui64v), false},
};

// --- Shader hooks ----------------------------------------------------------
// 1. GLSL ES 3.00 -> 1.00 rewrite (glsl_es100.cpp): vitaGL's translator
//    turns gd01's 3.00 sources into null GXM programs and glLinkProgram
//    crashes (hardware, 2026-11-10). The layout(location) inputs become
//    attributes bound with glBindAttribLocation just before the link.
// 2. Tracing (bring-up aid): every compile/link is logged with its status,
//    info log and free memory; sources go to ux0:data/ghvita/shaders/
//    (<id>.orig.glsl as gd01 sent it, <id>.glsl as vitaGL got it).
constexpr bool kRewriteToEs100 = true;
constexpr bool kTraceShaders = true;
constexpr const char* kShaderDir = "ux0:data/ghvita/shaders";

using CreateShaderFn = GLuint (*)(GLenum);
using AttachShaderFn = void (*)(GLuint, GLuint);
using ShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
using CompileShaderFn = void (*)(GLuint);
using LinkProgramFn = void (*)(GLuint);
CreateShaderFn realCreateShader = nullptr;
AttachShaderFn realAttachShader = nullptr;
ShaderSourceFn realShaderSource = nullptr;
CompileShaderFn realCompileShader = nullptr;
LinkProgramFn realLinkProgram = nullptr;

struct ShaderInfo {
    vita::ShaderStage stage = vita::ShaderStage::Unknown;
    std::vector<std::pair<int, std::string>> attributes;
    bool usesVertexId = false;
};
std::map<GLuint, ShaderInfo> gShaders;
std::map<GLuint, std::vector<GLuint>> gProgramShaders;

// --- Paletted textures -----------------------------------------------------
// gd01 uploads every texture as RGBA8 (the PS2's 4/8-bit palettes expanded),
// and a venue overflowed the video memory: vitaGL then keeps textures in
// main RAM and the frame rate fell to 8-15 (hardware, 2026-11-10). Uploads
// of at most 256 colours become GL_PALETTE8_RGBA8_OES (texture_palette.cpp):
// lossless, a quarter of the size. Those textures keep no mip levels (the
// mipmapped filters fall back to their base filter): a Vita deviation.
constexpr bool kPaletteTextures = true;
using vita::kPaletteMinTexels;  // smaller ones are not worth the CPU time

using BindTextureFn = void (*)(GLenum, GLuint);
using ActiveTextureFn = void (*)(GLenum);
using TexImage2DFn = void (*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
using GenerateMipmapFn = void (*)(GLenum);
using TexParameteriFn = void (*)(GLenum, GLenum, GLint);
using DeleteTexturesFn = void (*)(GLsizei, const GLuint*);
BindTextureFn realBindTexture = nullptr;
ActiveTextureFn realActiveTexture = nullptr;
TexImage2DFn realTexImage2D = nullptr;
GenerateMipmapFn realGenerateMipmap = nullptr;
TexParameteriFn realTexParameteri = nullptr;
DeleteTexturesFn realDeleteTextures = nullptr;

GLuint gBoundTexture2D[32] = {};
int gActiveUnit = 0;
std::unordered_set<GLuint> gPaletted;
// Each texture's GL_TEXTURE_MIN_FILTER as gd01 set it (vitaGL has no
// glGetTexParameteriv); absent = the GL default, a mipmapped filter.
std::unordered_map<GLuint, GLint> gMinFilter;
// Textures whose level 0 was uploaded before: re-uploaded ones are dynamic
// (the movie picture, every frame) and stay RGBA8, as scanning and packing
// them each frame cost the main thread time for nothing.
std::unordered_set<GLuint> gUploadedOnce;
bool gPaletteDisabled = false;  // set if vitaGL ever rejects a paletted upload

GLuint boundTexture2D() { return gBoundTexture2D[gActiveUnit & 31]; }

GLint baseFilter(GLint filter) {
    switch (filter) {
        case GL_NEAREST_MIPMAP_NEAREST:
        case GL_NEAREST_MIPMAP_LINEAR: return GL_NEAREST;
        case GL_LINEAR_MIPMAP_NEAREST:
        case GL_LINEAR_MIPMAP_LINEAR: return GL_LINEAR;
        default: return filter;
    }
}

void hookBindTexture(GLenum target, GLuint texture) {
    if (target == GL_TEXTURE_2D) gBoundTexture2D[gActiveUnit & 31] = texture;
    realBindTexture(target, texture);
}

void hookActiveTexture(GLenum unit) {
    gActiveUnit = int(unit - GL_TEXTURE0);
    realActiveTexture(unit);
}

bool uploadPaletted(GLenum target, GLsizei w, GLsizei h, const void* pixels) {
    static std::vector<uint8_t> blob;  // reused: no allocation churn per upload
    const std::vector<uint8_t>* ahead = vita::paletteMadeAhead(pixels);
    if (!ahead && !vita::paletteRgba8(static_cast<const uint8_t*>(pixels), w, h, blob)) return false;
    const std::vector<uint8_t>& data = ahead ? *ahead : blob;
    // The first upload runs directly and checks vitaGL's answer; once that
    // worked, uploads are queued to the GL thread like glTexImage2D. Direct,
    // each one waited for the render thread (~10 ms mid-song, hardware 2026-11-17).
    static bool accepted = false;
    if (accepted) {
        vita::glthread::compressedTexImage2D(target, 0, GL_PALETTE8_RGBA8_OES, w, h, GLsizei(data.size()), data.data());
    } else {
        vita::glthread::Direct direct;
        while (glGetError() != GL_NO_ERROR) {}
        glCompressedTexImage2D(target, 0, GL_PALETTE8_RGBA8_OES, w, h, 0, GLsizei(data.size()), data.data());
        if (const GLenum err = glGetError(); err != GL_NO_ERROR) {
            SDL_Log("vita: paletted upload %dx%d rejected (GL error 0x%x): paletted textures off", w, h, err);
            gPaletteDisabled = true;
            return false;
        }
        accepted = true;
    }
    const auto it = gMinFilter.find(boundTexture2D());
    const GLint minFilter = it != gMinFilter.end() ? it->second : GL_NEAREST_MIPMAP_LINEAR;
    if (baseFilter(minFilter) != minFilter) realTexParameteri(target, GL_TEXTURE_MIN_FILTER, baseFilter(minFilter));
    return true;
}

void hookTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                    GLenum type, const void* pixels) {
    const GLuint tex = boundTexture2D();
    if (target == GL_TEXTURE_2D && tex) {
        if (level > 0 && gPaletted.count(tex)) return;  // a paletted texture keeps no mip levels
        if (level == 0) {
            gPaletted.erase(tex);
            const bool dynamic = !gUploadedOnce.insert(tex).second;
            const bool eligible = kPaletteTextures && !gPaletteDisabled && !dynamic && pixels && border == 0 && format == GL_RGBA &&
                                  type == GL_UNSIGNED_BYTE && (internal == GL_RGBA || internal == GL_RGBA8) &&
                                  w * h >= kPaletteMinTexels;
            const uint32_t texels = uint32_t(w) * uint32_t(h);
            const auto old = gLiveTextures.find(tex);
            const uint16_t era = old != gLiveTextures.end() ? old->second.era : gTextureEra;  // a re-upload keeps its era
            if (eligible && uploadPaletted(target, w, h, pixels)) {
                gPaletted.insert(tex);
                gLiveTextures[tex] = {texels + uint32_t(vita::kPalette8Bytes), texels * 4, true, era, uint16_t(w), uint16_t(h)};
                return;
            }
            // Also render targets (no pixels); other formats as 4 bytes a texel.
            gLiveTextures[tex] = {texels * 4, texels * 4, false, era, uint16_t(w), uint16_t(h)};
        }
    }
    realTexImage2D(target, level, internal, w, h, border, format, type, pixels);
}

void hookGenerateMipmap(GLenum target) {
    if (target == GL_TEXTURE_2D && gPaletted.count(boundTexture2D())) return;
    realGenerateMipmap(target);
}

void hookTexParameteri(GLenum target, GLenum pname, GLint param) {
    if (target == GL_TEXTURE_2D && pname == GL_TEXTURE_MIN_FILTER) {
        const GLuint tex = boundTexture2D();
        gMinFilter[tex] = param;
        if (gPaletted.count(tex)) param = baseFilter(param);
    }
    realTexParameteri(target, pname, param);
}

void hookDeleteTextures(GLsizei n, const GLuint* textures) {
    for (GLsizei i = 0; i < n; ++i)
        gPaletted.erase(textures[i]), gMinFilter.erase(textures[i]), gUploadedOnce.erase(textures[i]), gLiveTextures.erase(textures[i]);
    realDeleteTextures(n, textures);
}

// --- gl_VertexID emulation -------------------------------------------------
// Programs whose vertex shader read gl_VertexID (glsl_es100.cpp turned it
// into the vita_VertexID attribute). glDrawArrays feeds that attribute from
// a small buffer of 0, 1, 2, ... while such a program is current.
using UseProgramFn = void (*)(GLuint);
using DrawArraysFn = void (*)(GLenum, GLint, GLsizei);
UseProgramFn realUseProgram = nullptr;
DrawArraysFn realDrawArrays = nullptr;
std::map<GLuint, bool> gProgramUsesVertexId;
GLuint gCurrentProgram = 0;
GLuint gVertexIdBuffer = 0;
constexpr GLsizei kVertexIdCount = 256;
GLuint gVertexIdLocation = 15;

// Uniform lookups: a name the program does not have is logged (once each).
using GetUniformLocationFn = GLint (*)(GLuint, const GLchar*);
GetUniformLocationFn realGetUniformLocation = nullptr;
GLint hookGetUniformLocation(GLuint program, const GLchar* name) {
    const GLint at = realGetUniformLocation(program, name);
    static std::unordered_set<std::string> missing;
    if (at < 0 && name && missing.insert(name).second) SDL_Log("vita: program %u has no uniform %s", program, name);
    return at;
}

void hookUseProgram(GLuint program) {
    gCurrentProgram = program;
    realUseProgram(program);
}

void drawArraysImpl(GLenum mode, GLint first, GLsizei count);

void hookDrawArrays(GLenum mode, GLint first, GLsizei count) {
    ++gFrame.draws;
    DrawTimer timer;
    drawArraysImpl(mode, first, count);
}

void drawArraysImpl(GLenum mode, GLint first, GLsizei count) {
    auto it = gProgramUsesVertexId.find(gCurrentProgram);
    if (it == gProgramUsesVertexId.end() || !it->second) {
        realDrawArrays(mode, first, count);
        return;
    }
    if (first < 0 || first + count > kVertexIdCount) {
        SDL_Log("vita: glDrawArrays(%d, %d) needs more vertex ids than %d; not drawn", first, count, kVertexIdCount);
        return;
    }
    vita::glthread::Direct direct;  // the calls below go straight to vitaGL
    if (!gVertexIdBuffer) {
        float ids[kVertexIdCount];
        for (GLsizei i = 0; i < kVertexIdCount; ++i) ids[i] = float(i);
        glGenBuffers(1, &gVertexIdBuffer);
        GLint previous = 0;
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previous);
        glBindBuffer(GL_ARRAY_BUFFER, gVertexIdBuffer);
        glBufferData(GL_ARRAY_BUFFER, sizeof ids, ids, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, GLuint(previous));
    }
    GLint previous = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previous);
    glBindBuffer(GL_ARRAY_BUFFER, gVertexIdBuffer);
    glVertexAttribPointer(gVertexIdLocation, 1, GL_FLOAT, GL_FALSE, 0, nullptr);
    glEnableVertexAttribArray(gVertexIdLocation);
    realDrawArrays(mode, first, count);
    glDisableVertexAttribArray(gVertexIdLocation);
    glBindBuffer(GL_ARRAY_BUFFER, GLuint(previous));
}

void saveText(const char* path, const std::string& text) {
    if (SDL_IOStream* out = SDL_IOFromFile(path, "wb")) {
        SDL_WriteIO(out, text.data(), text.size());
        SDL_CloseIO(out);
    }
}

GLuint hookCreateShader(GLenum type) {
    const GLuint shader = realCreateShader(type);
    gShaders[shader] = ShaderInfo{};
    gShaders[shader].stage = type == GL_VERTEX_SHADER     ? vita::ShaderStage::Vertex
                             : type == GL_FRAGMENT_SHADER ? vita::ShaderStage::Fragment
                                                          : vita::ShaderStage::Unknown;
    return shader;
}

void hookAttachShader(GLuint program, GLuint shader) {
    gProgramShaders[program].push_back(shader);
    realAttachShader(program, shader);
}

void logMemory(const char* when) {
    vita::glthread::Direct direct;
    SDL_Log("vita:   [%s] free VRAM %u KB, RAM %u KB, phycont %u KB, newlib %u KB", when,
            unsigned(vglMemFree(VGL_MEM_VRAM) >> 10), unsigned(vglMemFree(VGL_MEM_RAM) >> 10),
            unsigned(vglMemFree(VGL_MEM_PHYCONT) >> 10), unsigned(vglMemFree(VGL_MEM_EXTERNAL) >> 10));
}

// Bone palette for merged character meshes (patch 0019): renderer.cpp's
// vertex shader skins with `mat4 uBones[4]`, bone i for weight i. Here it
// takes `vec4 uBoneRows[24]` (8 affine bones, 3 rows each); uSkin 1 keeps
// bone i for weight i, uSkin 2 reads each weight's palette index from the
// vertex colour bytes (skinned meshes have white vertex colours, which the
// shader then substitutes). All three texts must match, else the shader is
// left as is and Renderer finds no uBoneRows (merging stays off).
bool applyBonePalette(std::string& src) {
    struct Edit {
        const char* from;
        std::string to;
    };
    // No array index that varies per vertex: indexed by each vertex's own
    // palette index, the Vita's shader compiler skinned some vertices with the
    // wrong bone (hardware, 2026-11-11); a loop with equal() crashed it. Each
    // slot k, unrolled with constant indices, adds its rows weighted by the
    // vertex's weights on k: the blended matrix sum(w_i * P[idx_i]), applied once.
    std::string skin =
        "        vec4 p1 = vec4(aPos, 1.0);\n"
        "        vec4 bi = uSkin == 2 ? floor(aColor * 255.0 + 0.5) : vec4(0.0, 1.0, 2.0, 3.0);\n"
        "        vec4 m0 = vec4(0.0);\n"
        "        vec4 m1 = vec4(0.0);\n"
        "        vec4 m2 = vec4(0.0);\n"
        "        float wk;\n";
    for (int k = 0; k < 8; ++k) {
        char line[320];
        SDL_snprintf(line, sizeof line,
                     "        wk = dot(aWeights, vec4(1.0) - step(vec4(0.5), abs(bi - vec4(%d.0))));\n"
                     "        m0 += wk * uBoneRows[%d];\n"
                     "        m1 += wk * uBoneRows[%d];\n"
                     "        m2 += wk * uBoneRows[%d];\n",
                     k, 3 * k, 3 * k + 1, 3 * k + 2);
        skin += line;
    }
    skin += "        pos.xyz = vec3(dot(m0, p1), dot(m1, p1), dot(m2, p1));\n"
            "        normal = vec3(dot(m0.xyz, aNormal), dot(m1.xyz, aNormal), dot(m2.xyz, aNormal));\n";
    const Edit kEdits[] = {
        {"uniform mat4 uBones[4];", "uniform vec4 uBoneRows[24];  // PS Vita: bone palette, 3 rows per bone"},
        {"        for (int i = 0; i < 4; ++i) {\n"
         "            pos += aWeights[i] * (uBones[i] * vec4(aPos, 1.0));\n"
         "            normal += aWeights[i] * (mat3(uBones[i]) * aNormal);\n"
         "        }\n",
         skin},
        {"uTint : aColor * uTint, vec4(1.0));", "uTint : (uSkin == 2 ? vec4(1.0) : aColor) * uTint, vec4(1.0));"},
    };
    if (src.find("uniform mat4 uBones[4];") == std::string::npos) return false;  // not the scene shader
    // Off unless GHVITA_MERGE=1 (args.txt): libshacccg crashed compiling
    // this blended form, and the per-vertex-index form it did compile skinned
    // some band members wrongly (hardware, 2026-11-11). Without the rewrite
    // the shader is upstream's and characters draw piece by piece.
    const char* merge = std::getenv("GHVITA_MERGE");
    if (!(merge && merge[0] == '1')) return false;
    std::string out = src;
    for (const Edit& e : kEdits) {
        const size_t at = out.find(e.from);
        if (at == std::string::npos || out.find(e.from, at + 1) != std::string::npos) {
            SDL_Log("vita: bone palette: shader text not found, merged character meshes OFF: %.40s", e.from);
            return false;
        }
        out.replace(at, std::strlen(e.from), e.to);
    }
    src = std::move(out);
    SDL_Log("vita: bone palette: scene shader skins with uBoneRows[24]");
    return true;
}

void hookShaderSource(GLuint shader, GLsizei count, const GLchar* const* strings, const GLint* lengths) {
    std::string src;
    for (GLsizei i = 0; i < count; ++i)
        src.append(strings[i], lengths && lengths[i] >= 0 ? size_t(lengths[i]) : std::strlen(strings[i]));
    ShaderInfo& info = gShaders[shader];
    char path[128];
    if (kTraceShaders) {
        SDL_snprintf(path, sizeof path, "%s/%u.orig.glsl", kShaderDir, shader);
        saveText(path, src);
    }
    applyBonePalette(src);
    if (kRewriteToEs100) {
        vita::Es100Result es = vita::toGlslEs100(src, info.stage);
        info.attributes = std::move(es.attributes);
        info.usesVertexId = es.usesVertexId;
        if (es.usesVertexId) SDL_Log("vita: shader %u: gl_VertexID -> attribute %s", shader, vita::kVertexIdAttribute);
        for (const std::string& note : es.notes) SDL_Log("vita: shader %u: %s", shader, note.c_str());
        src = std::move(es.source);
    }
    if (kTraceShaders) {
        SDL_snprintf(path, sizeof path, "%s/%u.glsl", kShaderDir, shader);
        saveText(path, src);
        SDL_Log("vita: glShaderSource shader %u (%s): %u bytes, %u attributes -> %s", shader,
                info.stage == vita::ShaderStage::Vertex ? "vertex" : info.stage == vita::ShaderStage::Fragment ? "fragment" : "?",
                unsigned(src.size()), unsigned(info.attributes.size()), path);
    }
    const GLchar* p = src.c_str();
    realShaderSource(shader, 1, &p, nullptr);
}

void hookCompileShader(GLuint shader) {
    vita::glthread::Direct direct;  // vglUseLowPrecision and the status queries call vitaGL directly
    if (kTraceShaders) {
        SDL_Log("vita: glCompileShader shader %u ...", shader);
        logMemory("before");
    }
    // Half precision for fragment shaders (vitaGL's vglUseLowPrecision: float
    // -> half while it translates the GLSL, here only for that shader). The
    // frame is fragment bound at 60 FPS (2026-11-16: drawing more pixels made
    // it slower); vertex shaders keep full precision for positions.
    static const bool lowpFrag = [] {
        const char* e = std::getenv("GHVITA_LOWP_FRAG");
        return e && std::atoi(e) != 0;
    }();
    const bool lowp = lowpFrag && gShaders[shader].stage == vita::ShaderStage::Fragment;
    if (lowp) vglUseLowPrecision(GL_TRUE);
    realCompileShader(shader);
    if (lowp) vglUseLowPrecision(GL_FALSE);
    if (!kTraceShaders) return;
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    char log[1024] = {};
    glGetShaderInfoLog(shader, sizeof log - 1, nullptr, log);
    // vitaGL reported "ok" for sources that came out as null programs, so the
    // info log is printed whatever the status says.
    SDL_Log("vita: glCompileShader shader %u: %s%s%s", shader, ok ? "ok" : "FAILED", log[0] ? "; info log: " : "", log);
}

void hookLinkProgram(GLuint program) {
    vita::glthread::Direct direct;  // glBindAttribLocation and the status query call vitaGL directly
    bool usesVertexId = false;
    for (GLuint shader : gProgramShaders[program]) {
        for (const auto& [location, name] : gShaders[shader].attributes) {
            glBindAttribLocation(program, GLuint(location), name.c_str());
            if (kTraceShaders) SDL_Log("vita:   bind attribute %d = %s", location, name.c_str());
        }
        usesVertexId = usesVertexId || gShaders[shader].usesVertexId;
    }
    gProgramUsesVertexId[program] = usesVertexId;
    if (usesVertexId) {
        glBindAttribLocation(program, gVertexIdLocation, vita::kVertexIdAttribute);
        if (kTraceShaders) SDL_Log("vita:   bind attribute %u = %s", gVertexIdLocation, vita::kVertexIdAttribute);
    }
    if (kTraceShaders) SDL_Log("vita: glLinkProgram program %u ...", program);
    realLinkProgram(program);
    if (!kTraceShaders) return;
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    SDL_Log("vita: glLinkProgram program %u: %s", program, ok ? "ok" : "FAILED");
    logMemory("after link");
}

void initVitaGl() {
    if (gVglReady) return;
    // Tuning for experiments (GD01_VITA_* from args.txt, see __wrap_main):
    // scenes in flight per render target (display, FBOs) and the GXM
    // parameter buffer. 0 keeps vitaGL's default.
    auto envInt = [](const char* name, int fallback) {
        const char* v = std::getenv(name);
        return v && *v ? std::atoi(v) : fallback;
    };
    // FBOs default to 4 scenes in flight (vitaGL's is 1): with one, starting
    // a scene on a render target waited for the GPU to finish its last one,
    // so the six crowd impostors stalled the CPU up to 7 ms a frame in busy
    // shots (hardware, 2026-11-11).
    const int displayScenes = envInt("GHVITA_DISPLAY_SCENES", 0), fboScenes = envInt("GHVITA_FBO_SCENES", 4);
    const int paramMb = envInt("GHVITA_PARAM_MB", 0);
    gPhaseLevel = envInt("GHVITA_PHASES", 0);
    gGpuTime = envInt("GHVITA_GPUTIME", 0) != 0;
    if (gGpuTime) SDL_Log("vita: GHVITA_GPUTIME: glFinish after every swap (measuring only; serialises CPU and GPU)");
    {
        // What one clock read costs (the phase timer's overhead per call).
        constexpr int kReads = 2000;
        const uint64_t t0 = SDL_GetTicksNS();
        uint64_t sink = 0;
        for (int i = 0; i < kReads; ++i) sink += phaseNow();
        const uint64_t t1 = SDL_GetTicksNS();
        SDL_Log("vita: frame phases level %d (GHVITA_PHASES); the phase clock (sceKernelGetProcessTimeLow) costs %.2f us a call%s", gPhaseLevel,
                double(t1 - t0) / 1e3 / kReads, sink ? "" : ".");
    }
    if (displayScenes > 0 || fboScenes > 0)
        vglSetupRenderTargetScenesNum(uint8_t(displayScenes > 0 ? displayScenes : 1), uint8_t(fboScenes > 0 ? fboScenes : 1));
    if (paramMb > 0) vglSetParamBufferSize(uint32_t(paramMb) << 20);
    SDL_Log("vita: GH Vita %s (gd01 %s)", GHVITA_VERSION, GD01_VERSION);
    // As vglInitExtended, but kVglPhycontReserve of the physically contiguous
    // memory is left out of vitaGL's pools: the hardware H.264 decoder's
    // library (Clone Hero song videos, song_video.cpp) allocates its own there
    // (with none left: SCE_KERNEL_ERROR_NO_FREE_PHYSICAL_PAGE).
    const int phycontMb = envInt("GHVITA_PHYCONT_RESERVE_MB", kVglPhycontReserve >> 20);
    SDL_Log("vita: vglInitWithCustomThreshold(%dx%d, RAM threshold %d MB, phycont reserve %d MB; scenes display %d, fbo %d; parameter buffer %s)",
            kScreenWidth, kScreenHeight, kVglRamThreshold >> 20, phycontMb, displayScenes > 0 ? displayScenes : 1,
            fboScenes > 0 ? fboScenes : 1, paramMb > 0 ? (std::to_string(paramMb) + " MB").c_str() : "default");
    vglInitWithCustomThreshold(0, kScreenWidth, kScreenHeight, kVglRamThreshold, 0, phycontMb << 20,
                               kVglCdialogMem, SCE_GXM_MULTISAMPLE_NONE);
    gVglReady = true;
    // Test only: GHVITA_EAT_VRAM_MB=N (args.txt) keeps N MB of vitaGL's VRAM
    // allocated for the whole run, to reproduce a late career session's
    // memory pressure on a fresh start (issue #6). Never freed.
    if (const int eatMb = envInt("GHVITA_EAT_VRAM_MB", 0); eatMb > 0) {
        void* eaten = vglAlloc(uint32_t(eatMb) << 20, VGL_MEM_VRAM);
        SDL_Log("vita: GHVITA_EAT_VRAM_MB: %d MB of VRAM held (test only): %s; free VRAM now %u MB", eatMb, eaten ? "ok" : "FAILED",
                unsigned(vglMemFree(VGL_MEM_VRAM) >> 20));
    }
    GLint maxAttribs = 0;
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &maxAttribs);
    if (maxAttribs > 0) gVertexIdLocation = GLuint(maxAttribs - 1);  // gd01 uses 0..4
    SDL_Log("vita: %d vertex attributes; %s at %u", maxAttribs, vita::kVertexIdAttribute, gVertexIdLocation);
    SDL_Log("vita: vitaGL ready: %s / %s; free VRAM %u KB, RAM %u KB",
            reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
            reinterpret_cast<const char*>(glGetString(GL_VERSION)),
            unsigned(vglMemFree(VGL_MEM_VRAM) >> 10), unsigned(vglMemFree(VGL_MEM_RAM) >> 10));
    vita::glthread::start();  // from here on, vitaGL is called through the proxies or under a Direct
}

// --- Asynchronous log (see __wrap_SDL_SetLogOutputFunction) ----------------
struct LogLine {
    int category;
    SDL_LogPriority priority;
    std::string message;
};
SDL_Mutex* gLogMutex = nullptr;
SDL_Condition* gLogWake = nullptr;      // a line queued
SDL_Condition* gLogDrained = nullptr;   // the queue emptied
std::deque<LogLine> gLogQueue;
bool gLogBusy = false;                  // the writer is outputting a line
SDL_LogOutputFunction gLogInner = nullptr;
void* gLogInnerData = nullptr;
SDL_Thread* gLogThread = nullptr;
constexpr size_t kLogQueueMax = 2000;   // past it, lines are dropped (counted)
unsigned gLogDropped = 0;

void asyncLogOutput(void*, int category, SDL_LogPriority priority, const char* message) {
    SDL_LockMutex(gLogMutex);
    if (gLogQueue.size() < kLogQueueMax) gLogQueue.push_back({category, priority, message ? message : ""});
    else ++gLogDropped;
    SDL_SignalCondition(gLogWake);
    SDL_UnlockMutex(gLogMutex);
}

int asyncLogThread(void*) {
    // Core 2, one step above the GL render thread (default - 8, gl_thread.cpp):
    // below it, the render thread could preempt the writer while it held
    // gLogMutex, and the game thread's next SDL_Log then waited out the
    // render thread's replay, up to ~10 ms (hardware, 2026-11-17). The writer
    // mostly sleeps in card writes, so the render thread loses little.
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
        gLogThread = gLogMutex && gLogWake && gLogDrained ? SDL_CreateThread(asyncLogThread, "ghvita log", nullptr) : nullptr;
    }
    if (!gLogThread) return __real_SDL_SetLogOutputFunction(callback, userdata);  // synchronous, as upstream
    asyncLogDrain();  // lines queued for the previous function go to it
    SDL_LockMutex(gLogMutex);
    gLogInner = callback, gLogInnerData = userdata;
    SDL_UnlockMutex(gLogMutex);
    __real_SDL_SetLogOutputFunction(asyncLogOutput, nullptr);
}

// config.txt keeps the disc image as a full path (app.cpp rememberPath), and
// a remembered path wins over the .iso search: after the folder move it still
// named ux0:data/gd01/. Rewrites that prefix in place; the file is one line.
void fixOldConfigPath() {
    constexpr const char* kConfig = "ux0:data/ghvita/config.txt";
    constexpr const char* kOld = "ux0:data/gd01/";
    constexpr const char* kNew = "ux0:data/ghvita/";
    char in[2048], out[4096];
    SceUID fd = sceIoOpen(kConfig, SCE_O_RDONLY, 0);
    if (fd < 0) return;
    int n = sceIoRead(fd, in, sizeof(in) - 1);
    sceIoClose(fd);
    if (n <= 0 || n >= int(sizeof(in)) - 1) return;  // empty, or too big to be ours
    in[n] = '\0';
    if (!std::strstr(in, kOld)) return;
    const size_t oldLen = std::strlen(kOld), newLen = std::strlen(kNew);
    size_t o = 0;
    for (const char* p = in; *p;) {
        if (std::strncmp(p, kOld, oldLen) == 0) {
            std::memcpy(out + o, kNew, newLen), o += newLen, p += oldLen;
        } else {
            out[o++] = *p++;
        }
    }
    fd = sceIoOpen(kConfig, SCE_O_WRONLY | SCE_O_TRUNC, 0666);
    if (fd < 0) return;
    sceIoWrite(fd, out, o);
    sceIoClose(fd);
}

__attribute__((constructor)) void vitaEarlyInit() {
    // The data folder used to be ux0:data/gd01: move an old one over (fails
    // harmlessly when it is missing or ghvita already exists).
    sceIoRename("ux0:data/gd01", "ux0:data/ghvita");
    sceIoMkdir("ux0:data/ghvita", 0777);
    fixOldConfigPath();
    sceIoRemove("ux0:data/ghvita/gd01.log");  // the log's old name
    sceIoRemove(kMemoryLogPath);  // one run per file, like ghvita.log
    setenv("GD01_LOG", kLogPath, 0);  // main.cpp opens it before anything logs
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
}

}  // namespace

namespace vita {

namespace {
int gSwapInterval = -1;  // vitaGL starts at 1
}  // namespace

int swapInterval() { return gSwapInterval < 0 ? 1 : gSwapInterval; }

void setSwapInterval(int vblanks) {
    int& current = gSwapInterval;
    if (vblanks == current) return;
    current = vblanks;
    glthread::Direct direct;
    eglSwapInterval(nullptr, vblanks);  // vitaGL: sceDisplayWaitVblankStartMulti(vblanks) after each frame
    SDL_Log("vita: display paced at %d vblank(s) a frame (%s)", vblanks,
            vblanks == 2 ? "30 fps" : vblanks == 1 ? "up to 60 fps" : "no vertical sync");
}

void countCulledDraw() { ++gFrame.culled; }

void reportSongLoadMemory(const char* stage, const char* song) {
    char when[96];
    std::snprintf(when, sizeof when, "song %s: %s", stage, song ? song : "?");
    ::reportMemory(when, true);
    // At a song load: the live textures by the era they were made in, and the
    // commonest sizes among those left from earlier songs (eras 1 .. now - 1:
    // with the last venue freed, these should be few).
    if (std::strcmp(stage, "load") == 0) {
        std::map<uint16_t, std::pair<unsigned, uint64_t>> byEra;
        std::map<std::pair<uint16_t, uint16_t>, unsigned> leftSizes;
        for (const auto& [tex, t] : gLiveTextures) {
            auto& e = byEra[t.era];
            ++e.first, e.second += t.bytes;
            if (t.era >= 1) ++leftSizes[{t.w, t.h}];
        }
        std::string line;
        for (const auto& [era, e] : byEra) line += " " + std::to_string(era) + ":" + std::to_string(e.first) + "/" + std::to_string(e.second >> 10) + "K";
        SDL_Log("vita: live textures by era (era:count/size; now era %u):%s", unsigned(gTextureEra) + 1, line.c_str());
        std::vector<std::pair<unsigned, std::pair<uint16_t, uint16_t>>> top;
        for (const auto& [size, n] : leftSizes) top.push_back({n, size});
        std::sort(top.rbegin(), top.rend());
        line.clear();
        for (size_t i = 0; i < top.size() && i < 8; ++i)
            line += " " + std::to_string(top[i].second.first) + "x" + std::to_string(top[i].second.second) + ":" + std::to_string(top[i].first);
        if (!line.empty()) SDL_Log("vita: textures left from earlier songs, commonest sizes:%s", line.c_str());
    }
    ++gTextureEra;
}

void flushGpuFrees() {
    const uint64_t t0 = SDL_GetTicksNS();
    vita::glthread::Direct direct;  // the GL thread drained and idle
    const unsigned before = unsigned(vglMemFree(VGL_MEM_VRAM) >> 20);
    glFinish();  // the GPU done with everything released: safe to free it all
    // vitaGL's own swap handshake (gxm.c, vglSwapBuffers), once per frame slot:
    // take a free slot (pull), ask for a cycle (push). Then wait until every
    // cycle has run (all slots free again) and give the slots back.
    for (int i = 0; i < kVglPurgeFreq; ++i) {
        sceKernelWaitSema(gc_mutex[1], 1, nullptr);
        sceKernelSignalSema(gc_mutex[0], 1);
    }
    sceKernelWaitSema(gc_mutex[1], kVglPurgeFreq, nullptr);
    sceKernelSignalSema(gc_mutex[1], kVglPurgeFreq);
    const unsigned after = unsigned(vglMemFree(VGL_MEM_VRAM) >> 20);
    SDL_Log("vita: GPU frees flushed before the song load (venue dropped with no frames between): free VRAM %u -> %u MB in %.1f ms",
            before, after, double(SDL_GetTicksNS() - t0) / 1e6);
}

bool periodicReports() { return gPhaseLevel > 0; }

void profilePhase(const char* name) {
    if (kFrameStats && gPhaseLevel >= 1) switchPhase(name, phaseNow());
}

namespace {
const char* gPhaseStack[8];
int gPhaseDepth = 0;
}  // namespace

void profilePush(const char* name) {
    if (!kFrameStats || gPhaseLevel < 2) return;
    if (gPhaseDepth < 8) gPhaseStack[gPhaseDepth] = gPhase >= 0 ? gPhases[gPhase].name : nullptr;
    ++gPhaseDepth;
    switchPhase(name, phaseNow());
}

void profilePop() {
    if (!kFrameStats || gPhaseLevel < 2 || gPhaseDepth == 0) return;
    --gPhaseDepth;
    switchPhase(gPhaseDepth < 8 ? gPhaseStack[gPhaseDepth] : nullptr, phaseNow());
}

}  // namespace vita

extern "C" {

// One-shot command line: ux0:data/ghvita/args.txt (whitespace separated, e.g.
// "--song <id> --autoplay", written by tools/vita-loop.sh --args) is read and
// deleted, so the next normal start is unaffected. The Vita has no argv.
// NAME=value words set environment variables instead (GD01_FRAMELOG=1, the
// GD01_VITA_* tuning read by initVitaGl).
int __real_main(int argc, char** argv);

int __wrap_main(int argc, char** argv) {
    static std::vector<std::string> words;
    static std::vector<char*> args;
    args.push_back(argc > 0 ? argv[0] : const_cast<char*>("ghvita"));
    if (FILE* f = std::fopen(kArgsPath, "r")) {
        char word[512];
        while (std::fscanf(f, "%511s", word) == 1) {
            // NAME=value (no leading '-'): an environment variable, not an argument.
            if (const char* eq = std::strchr(word, '='); eq && word[0] != '-') {
                const std::string name(word, size_t(eq - word));
                setenv(name.c_str(), eq + 1, 1);
                SDL_setenv_unsafe(name.c_str(), eq + 1, 1);  // SDL_getenv reads a copy made before this
                SDL_Log("vita: %s from %s", word, kArgsPath);
                continue;
            }
            words.emplace_back(word);
        }
        std::fclose(f);
        sceIoRemove(kArgsPath);
        std::string joined;
        for (const std::string& w : words) joined += " " + w;
        SDL_Log("vita: arguments from %s:%s", kArgsPath, joined.c_str());
    }
    for (std::string& w : words) args.push_back(w.data());
    args.push_back(nullptr);
    return __real_main(int(args.size() - 1), args.data());
}

SDL_Window* __real_SDL_CreateWindow(const char* title, int w, int h, SDL_WindowFlags flags);

// L2 / R2 of a DualShock 3 / 4 on a PS TV (issue #2). SDL's Vita joystick
// driver reads them twice: as buttons 12 / 13 (SCE_CTRL_L2 / R2) and as the
// trigger axes 4 / 5 (SceCtrlData lt / rt). Its gamepad mapping ("PSVita
// Controller", SDL 3.4.16) uses only the axes, which sceCtrlPeekBufferPositive2
// may leave at 0 [verify on a PS TV]: the reporter could not bind L2 / R2.
// The buttons are added to the triggers, so either one presses them (SDL
// keeps both bindings; a button sets the trigger to 0 or full). The Vita
// handheld has neither, and nothing changes there. Called once SDL_Init has
// opened the gamepad subsystem (the game creates its window after that); all
// Vita pads share one GUID, so the mapping covers every port.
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
    if (m.find("lefttrigger:b12") == std::string::npos) {
        if (!m.empty() && m.back() != ',') m += ',';
        m += "lefttrigger:b12,righttrigger:b13,";
        if (SDL_AddGamepadMapping(m.c_str()) < 0) SDL_Log("vita: L2 / R2 mapping refused: %s", SDL_GetError());
        else SDL_Log("vita: L2 / R2 buttons added to the triggers (DualShock on a PS TV)");
    }
}

SDL_Window* __wrap_SDL_CreateWindow(const char* title, int w, int h, SDL_WindowFlags flags) {
    addTriggerButtons();
    const SDL_WindowFlags dropped = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Log("vita: SDL_CreateWindow(%dx%d, flags 0x%llx) -> %dx%d, flags 0x%llx", w, h,
            static_cast<unsigned long long>(flags), kScreenWidth, kScreenHeight,
            static_cast<unsigned long long>(flags & ~dropped));
    SDL_Window* window = __real_SDL_CreateWindow(title, kScreenWidth, kScreenHeight, flags & ~dropped);
    if (!window) SDL_Log("vita: SDL_CreateWindow failed: %s", SDL_GetError());
    return window;
}

SDL_GLContext __wrap_SDL_GL_CreateContext(SDL_Window* /*window*/) {
    initVitaGl();
    return reinterpret_cast<SDL_GLContext>(&gContextToken);
}

bool __wrap_SDL_GL_DestroyContext(SDL_GLContext /*context*/) { return true; }

bool __wrap_SDL_GL_MakeCurrent(SDL_Window* /*window*/, SDL_GLContext /*context*/) { return true; }

bool __wrap_SDL_GL_SwapWindow(SDL_Window* /*window*/) {
    // Debug screenshots: GHVITA_SHOT=<frame>,<frame>,... (args.txt) writes
    // those frames' screen as raw RGBA, bottom row first, to
    // ux0:data/ghvita/shot_<frame>.rgba (960x544). Off unless asked for.
    static unsigned frame = 0;
    static const std::vector<unsigned> shots = [] {
        std::vector<unsigned> v;
        if (const char* e = std::getenv("GHVITA_SHOT"))
            for (const char* q = e; *q;) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(q, &end, 10);
                if (end == q) break;
                v.push_back(unsigned(n));
                q = *end ? end + 1 : end;
            }
        return v;
    }();
    if (std::find(shots.begin(), shots.end(), ++frame) != shots.end()) {
        vita::glthread::Direct direct;
        GLint fb = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        std::vector<uint8_t> px(size_t(kScreenWidth) * kScreenHeight * 4);
        glReadPixels(0, 0, kScreenWidth, kScreenHeight, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fb));
        char path[64];
        SDL_snprintf(path, sizeof path, "%sshot_%u.rgba", kDataDir, frame);
        const SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (fd >= 0) {
            sceIoWrite(fd, px.data(), SceSize(px.size()));
            sceIoClose(fd);
        }
        SDL_Log("vita: screenshot frame %u -> %s", frame, path);
    }
    const uint64_t swapStart = phaseNow();
    vita::glthread::swap();  // vglSwapBuffers (queued to the GL thread when it runs)
    if (gGpuTime) {
        const uint64_t t0 = phaseNow();
        vita::glthread::Direct direct;
        glFinish();
        const uint64_t tail = phaseNow() - t0;
        gFrame.gpuTailNs += tail;
        gFrame.maxGpuTailNs = std::max(gFrame.maxGpuTailNs, tail);
    }
    const uint64_t now = phaseNow();
    if (kFrameStats) frameStatsSwap(swapStart, now);
    // Periodic reports only in measured runs (GHVITA_PHASES >= 1): even
    // queued to the log thread, a write to the memory card made the next
    // frame 16-19 ms late (hardware, 2026-11-11). The first frame's report stays.
    if (now >= gNextMemoryReport && (gNextMemoryReport == 0 || gPhaseLevel > 0)) {
        static const bool gpuPeriodic = [] {
            const char* e = std::getenv("GHVITA_GPU_MEMORY");
            return e && std::atoi(e) != 0;
        }();
        const bool first = gNextMemoryReport == 0;
        reportMemory(first ? "first frame" : "periodic", first || gpuPeriodic);
        gNextMemoryReport = now + kMemoryReportNs;
    }
    return true;
}

void* __real_malloc(size_t size);
void* __real_calloc(size_t count, size_t size);
void* __real_realloc(void* ptr, size_t size);
void* __real_memalign(size_t alignment, size_t size);

void* __wrap_malloc(size_t size) {
    void* p = __real_malloc(size);
    if (!p && size) logAllocFailure("malloc", size);
    return p;
}

void* __wrap_calloc(size_t count, size_t size) {
    void* p = __real_calloc(count, size);
    if (!p && count && size) logAllocFailure("calloc", count * size);
    return p;
}

void* __wrap_realloc(void* ptr, size_t size) {
    void* p = __real_realloc(ptr, size);
    if (!p && size) logAllocFailure("realloc", size);
    return p;
}

void* __wrap_memalign(size_t alignment, size_t size) {
    void* p = __real_memalign(alignment, size);
    if (!p && size) logAllocFailure("memalign", size);
    return p;
}

// The log, written by a thread on core 2. main.cpp's log output fflushes
// ghvita.log after every line, and SDL's own output follows: on the memory card
// that blocked the game 20-60 ms a line (hardware, 2026-11-11: a hitch at
// every 5 s perf line). The game's output function now runs on the writer
// thread; the caller only queues the message. Restoring another function
// (main.cpp at exit) first waits for the queue to empty.
void __wrap_SDL_SetLogOutputFunction(SDL_LogOutputFunction callback, void* userdata) {
    asyncLogInstall(callback, userdata);
}

bool __wrap_SDL_GL_SetSwapInterval(int interval) {
    SDL_Log("vita: SDL_GL_SetSwapInterval(%d) accepted (vitaGL syncs to vblank)", interval);
    return true;
}

SDL_FunctionPointer __wrap_SDL_GL_GetProcAddress(const char* name) {
    if (!name) return nullptr;
    for (Standin& s : gStandins) {
        if (std::strcmp(name, s.name) == 0) {
            if (!s.logged) SDL_Log("vita: GL %s is a stand-in (vitaGL lacks it)", name);
            s.logged = true;
            return s.fn;
        }
    }
    auto fn = reinterpret_cast<SDL_FunctionPointer>(vglGetProcAddress(name));
    if (!fn) {
        SDL_Log("vita: GL %s is missing from vitaGL", name);
        return fn;
    }
    // The GL thread's proxy (gl_thread.h); the hooks below call it as "real".
    fn = vita::glthread::proxy(name, fn);
    struct Hook {
        const char* name;
        void** real;
        SDL_FunctionPointer hook;
    };
    if (kFrameStats) {
        const Hook hooks[] = {
            {"glDrawElements", reinterpret_cast<void**>(&realDrawElements), reinterpret_cast<SDL_FunctionPointer>(hookDrawElements)},
            {"glBufferData", reinterpret_cast<void**>(&realBufferData), reinterpret_cast<SDL_FunctionPointer>(hookBufferData)},
            {"glBufferSubData", reinterpret_cast<void**>(&realBufferSubData), reinterpret_cast<SDL_FunctionPointer>(hookBufferSubData)},
            {"glReadPixels", reinterpret_cast<void**>(&realReadPixels), reinterpret_cast<SDL_FunctionPointer>(hookReadPixels)},
            {"glCopyTexSubImage2D", reinterpret_cast<void**>(&realCopyTexSubImage2D), reinterpret_cast<SDL_FunctionPointer>(hookCopyTexSubImage2D)},
            {"glBlitFramebuffer", reinterpret_cast<void**>(&realBlitFramebuffer), reinterpret_cast<SDL_FunctionPointer>(hookBlitFramebuffer)},
        };
        for (const Hook& h : hooks) {
            if (std::strcmp(name, h.name) == 0) {
                *h.real = reinterpret_cast<void*>(fn);
                return h.hook;
            }
        }
    }
    if (kPaletteTextures) {
        const Hook hooks[] = {
            {"glBindTexture", reinterpret_cast<void**>(&realBindTexture), reinterpret_cast<SDL_FunctionPointer>(hookBindTexture)},
            {"glActiveTexture", reinterpret_cast<void**>(&realActiveTexture), reinterpret_cast<SDL_FunctionPointer>(hookActiveTexture)},
            {"glTexImage2D", reinterpret_cast<void**>(&realTexImage2D), reinterpret_cast<SDL_FunctionPointer>(hookTexImage2D)},
            {"glGenerateMipmap", reinterpret_cast<void**>(&realGenerateMipmap), reinterpret_cast<SDL_FunctionPointer>(hookGenerateMipmap)},
            {"glTexParameteri", reinterpret_cast<void**>(&realTexParameteri), reinterpret_cast<SDL_FunctionPointer>(hookTexParameteri)},
            {"glDeleteTextures", reinterpret_cast<void**>(&realDeleteTextures), reinterpret_cast<SDL_FunctionPointer>(hookDeleteTextures)},
        };
        for (const Hook& h : hooks) {
            if (std::strcmp(name, h.name) == 0) {
                *h.real = reinterpret_cast<void*>(fn);
                return h.hook;
            }
        }
    }
    if (kRewriteToEs100 || kTraceShaders) {
        if (std::strcmp(name, "glCreateShader") == 0) {
            realCreateShader = reinterpret_cast<CreateShaderFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookCreateShader);
        }
        if (std::strcmp(name, "glAttachShader") == 0) {
            realAttachShader = reinterpret_cast<AttachShaderFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookAttachShader);
        }
        if (std::strcmp(name, "glShaderSource") == 0) {
            realShaderSource = reinterpret_cast<ShaderSourceFn>(fn);
            if (kTraceShaders) sceIoMkdir(kShaderDir, 0777);
            return reinterpret_cast<SDL_FunctionPointer>(hookShaderSource);
        }
        if (std::strcmp(name, "glCompileShader") == 0) {
            realCompileShader = reinterpret_cast<CompileShaderFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookCompileShader);
        }
        if (std::strcmp(name, "glLinkProgram") == 0) {
            realLinkProgram = reinterpret_cast<LinkProgramFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookLinkProgram);
        }
        if (std::strcmp(name, "glUseProgram") == 0) {
            realUseProgram = reinterpret_cast<UseProgramFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookUseProgram);
        }
        if (std::strcmp(name, "glGetUniformLocation") == 0) {
            realGetUniformLocation = reinterpret_cast<GetUniformLocationFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookGetUniformLocation);
        }
        if (std::strcmp(name, "glDrawArrays") == 0) {
            realDrawArrays = reinterpret_cast<DrawArraysFn>(fn);
            return reinterpret_cast<SDL_FunctionPointer>(hookDrawArrays);
        }
    }
    return fn;
}

bool __wrap_SDL_GL_ExtensionSupported(const char* extension) {
    if (!gVglReady || !extension) return false;
    vita::glthread::Direct direct;
    const char* all = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (!all) return false;
    const size_t n = std::strlen(extension);
    for (const char* p = std::strstr(all, extension); p; p = std::strstr(p + 1, extension))
        if ((p == all || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return true;
    return false;
}

// SDL's first controller reads port 1 and falls back to port 0 (the Vita's own
// buttons) only when port 1 does not exist. With ds34vita a DualShock or
// DualSense takes port 1, so the Vita's buttons stopped working (hardware,
// 2026-11-16). Port 0 carries the Vita's buttons plus, under ds34vita, the first
// external controller's, as other games read it. A second external controller
// stays on port 2 (SDL's second controller: player 2). On a PS TV ports 0 and 1
// are the same controller.
int __real_sceCtrlPeekBufferPositive2(int port, SceCtrlData* pad, int count);
int __wrap_sceCtrlPeekBufferPositive2(int port, SceCtrlData* pad, int count) {
    const int ret = __real_sceCtrlPeekBufferPositive2(port == 1 ? 0 : port, pad, count);
    // GD01_PADLOG=1: each port's button changes and read errors, for controller reports.
    static int log = -1;
    if (log < 0) log = SDL_getenv("GD01_PADLOG") ? 1 : 0;
    if (log && port >= 0 && port < 5) {
        static unsigned last[5] = {0, 0, 0, 0, 0};
        static int lastRet[5] = {0, 0, 0, 0, 0};
        const unsigned b = ret >= 0 && pad ? pad->buttons : 0;
        if (b != last[port] || (ret < 0) != (lastRet[port] < 0))
            SDL_Log("vita: pad port %d (read %d): buttons %08x, ret %08x", port, port == 1 ? 0 : port, b, unsigned(ret));
        last[port] = b, lastRet[port] = ret;
        // With port 2 (SDL's second controller): the raw ports 1-4 as the system has them.
        if (port == 2) {
            static unsigned rawLast[5] = {0, 0, 0, 0, 0};
            static int rawRet[5] = {0, 0, 0, 0, 0};
            for (int p = 1; p <= 4; ++p) {
                if (p == 2) continue;
                SceCtrlData d{};
                const int r = __real_sceCtrlPeekBufferPositive2(p, &d, 1);
                const unsigned rb = r >= 0 ? d.buttons : 0;
                if (rb != rawLast[p] || (r < 0) != (rawRet[p] < 0))
                    SDL_Log("vita: raw port %d: buttons %08x, ret %08x", p, rb, unsigned(r));
                rawLast[p] = rb, rawRet[p] = r;
            }
        }
    }
    return ret;
}

const char* __wrap_SDL_GetBasePath(void) { return kDataDir; }

char* __wrap_SDL_GetPrefPath(const char* /*org*/, const char* /*app*/) { return SDL_strdup(kDataDir); }

}  // extern "C"
