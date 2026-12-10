// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: the menu screens' files parsed ahead on a worker thread.
//
// A screen's panel file is read and decoded (its textures too) when the
// screen first opens: 130-300 ms on the game thread for the song list and
// the difficulty screen, a visible freeze (hardware, 2026-12-10). UiSystem
// hands the list over once at startup; the worker parses the files one by
// one while the menus run, and Panel takes the result instead of parsing.
// Scene parsing touches no GL; the disc reads are positional (patch 0020).
#pragma once

#include <memory>
#include <string>
#include <vector>

class GameData;
class Scene;

namespace vita {

// Starts parsing `paths` (disc files), in order. `data` must outlive it (stopScenePreload).
void startScenePreload(const GameData& data, std::vector<std::string> paths);
// The parsed scene of `path`, waiting when it is the one being parsed; null
// when it is not ready (the caller parses it itself, the worker then skips it).
std::unique_ptr<Scene> takePreloadedScene(const std::string& path);
// Stops the worker (after the file in hand) and drops what nobody took.
void stopScenePreload();
// The directory Scene::loadExternalTextures looks in for a panel file.
std::string panelTextureDir(const std::string& path);

}  // namespace vita
