// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "scene_preloader.h"

#include <SDL3/SDL.h>
#include <psp2/kernel/threadmgr.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <utility>

#include "data/game_data.h"
#include "scene/scene.h"
#include "texture_palette.h"

namespace vita {
namespace {

std::mutex gLock;
std::condition_variable gDone;  // the file in hand is parsed
// Under gLock:
std::deque<std::string> gWaiting;
std::string gInHand;
std::map<std::string, std::unique_ptr<Scene>> gReady;
bool gQuit = false;

const GameData* gData = nullptr;
SDL_Thread* gThread = nullptr;

std::unique_ptr<Scene> parse(const std::string& path) {
    try {
        auto scene = std::make_unique<Scene>(gData->read(path));
        scene->loadExternalTextures(*gData, panelTextureDir(path));
        for (SceneObject& o : scene->objects())
            if (o.tex) makePalettes(o.tex->image);
        return scene;
    } catch (const std::exception& ex) {
        SDL_Log("vita: screen %s not parsed ahead: %s", path.c_str(), ex.what());
        return nullptr;
    }
}

int SDLCALL threadMain(void*) {
    // Core 2, below the GL thread: core 0 is the game thread's, core 1 the movie's.
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_2);
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    const uint64_t t0 = SDL_GetTicksNS();
    int parsed = 0;
    std::unique_lock<std::mutex> lock(gLock);
    while (!gQuit && !gWaiting.empty()) {
        gInHand = gWaiting.front();
        gWaiting.pop_front();
        const std::string path = gInHand;
        lock.unlock();
        std::unique_ptr<Scene> scene = parse(path);
        lock.lock();
        if (scene) gReady[path] = std::move(scene), ++parsed;
        gInHand.clear();
        gDone.notify_all();
    }
    lock.unlock();
    SDL_Log("vita: %d menu screens parsed ahead in %.0f ms", parsed, double(SDL_GetTicksNS() - t0) / 1e6);
    return 0;
}

}  // namespace

std::string panelTextureDir(const std::string& path) { return path.substr(0, path.find('/')); }

void startScenePreload(const GameData& data, std::vector<std::string> paths) {
    stopScenePreload();
    if (paths.empty()) return;
    gData = &data;
    gWaiting.assign(paths.begin(), paths.end());
    gThread = SDL_CreateThread(threadMain, "ghvita screens", nullptr);
    if (!gThread) {
        SDL_Log("vita: no screen loading thread (%s)", SDL_GetError());
        gWaiting.clear();
    }
}

std::unique_ptr<Scene> takePreloadedScene(const std::string& path) {
    std::unique_lock<std::mutex> lock(gLock);
    if (auto it = std::find(gWaiting.begin(), gWaiting.end(), path); it != gWaiting.end()) {
        gWaiting.erase(it);
        return nullptr;
    }
    gDone.wait(lock, [&] { return gInHand != path; });
    auto it = gReady.find(path);
    if (it == gReady.end()) return nullptr;
    std::unique_ptr<Scene> scene = std::move(it->second);
    gReady.erase(it);
    return scene;
}

void stopScenePreload() {
    if (!gThread) return;
    {
        std::lock_guard<std::mutex> lock(gLock);
        gQuit = true;
    }
    SDL_WaitThread(gThread, nullptr);
    gThread = nullptr;
    gQuit = false;
    gWaiting.clear();
    gReady.clear();
}

}  // namespace vita
