# SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
# Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#
# GH3 PS2 reimplementation for PS Vita (Phase P3): gh3shell (gd04's engine on our PS2 data layer,
# engine/) built with the VitaSDK. The same sources as the desktop shell, except:
#   vita/gd04/<path>  replaces gd04's file at <path> (the render device on vitaGL, stubs for what the
#                     Vita build leaves out: other discs' songs, MIDI, gd-engine-core's render backends);
#   vita/src/         the platform layer (paths, log, vitaGL start-up, arguments).
# tools/build-vita.sh configures and builds it in WSL.
cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()

project(gh3vita VERSION 0.0.1 LANGUAGES C CXX)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

# Placeholders (CLAUDE.md: the name is not final).
set(VITA_APP_NAME "GH3 PS2 Vita")
set(VITA_TITLEID  "GHPV00001")
set(VITA_VERSION  "00.01")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/..")         # games/gh3
set(ROOT "${REPO}/../..")                       # the repository
set(SHARED "${ROOT}/shared/vita")               # code the games share
set(ENGINE "${REPO}/engine")
set(UP "${ROOT}/upstream/gd-game-04/engine/src")
set(GDCORE "${ROOT}/upstream/gd-engine-core")
if(NOT EXISTS "${UP}/game/match.cpp")
  message(FATAL_ERROR "upstream not found at ${UP}: clone it (see docs/port-plan.md)")
endif()

find_package(SDL3 REQUIRED CONFIG)

# --- gh3core: our PS2 data layer and the gd04 files it compiles unchanged (as engine/CMakeLists.txt) ---
set(UPSTREAM_SOURCES
  ${UP}/data/qbkey.cpp ${UP}/script/pc_strings.cpp ${UP}/game/note_track.cpp
  ${UP}/game/match.cpp ${UP}/game/tuning.cpp ${UP}/game/song_db.cpp)
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS
  ${ENGINE}/src/data/*.cpp ${ENGINE}/src/script/*.cpp ${ENGINE}/src/game/*.cpp ${ENGINE}/src/audio/*.cpp)

# --- gd04's engine: its own source list with ours, the shell's and the Vita's replacements ---
include("${ENGINE}/cmake/gh3_shell_sources.cmake")
gh3_shell_sources(SHELL_SOURCES ENGINE "${ENGINE}" UP "${UP}" BINARY "${CMAKE_CURRENT_BINARY_DIR}"
                  UPSTREAM_SOURCES ${UPSTREAM_SOURCES}
                  OVERRIDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/gd04"
                  # gd04's OpenGL loader (only its own GL device used it) and gd-engine-core's device
                  # (createCoreDevice: vita/gd04/render/core_backend.cpp).
                  DROP render/gl_api.cpp render/core_device.cpp)
list(LENGTH SHELL_SOURCES n_shell)
message(STATUS "gh3vita: ${n_shell} gd04 files; replaced: ${SHELL_SOURCES_REPLACED}")
message(STATUS "gh3vita: compiled from a copy: ${SHELL_SOURCES_COPIED}")

add_executable(gh3vita
  ${CORE_SOURCES} ${UPSTREAM_SOURCES} ${SHELL_SOURCES}
  ${ENGINE}/shell/shell_stubs.cpp ${ENGINE}/shell/ps2_natives.cpp ${ENGINE}/shell/ps2_sound.cpp
  src/vita_platform.cpp ${SHARED}/glsl_es100.cpp src/shader_convert.cpp src/threaded_device.cpp
  # gd-engine-core's audio output (gd04's audio device opens it), SDL backend only.
  ${GDCORE}/audio/src/output.cpp)
set_source_files_properties("${UP}/ui/natives_flow.cpp" PROPERTIES COMPILE_DEFINITIONS "addFlowNatives=gd04_addFlowNatives")
set_source_files_properties("${UP}/ui/natives_sound.cpp" PROPERTIES COMPILE_DEFINITIONS "addSoundNatives=gd04_addSoundNatives")
set_source_files_properties("${UP}/ui/song_preview.cpp" PROPERTIES COMPILE_DEFINITIONS "addSongPreviewNatives=gd04_addSongPreviewNatives")
# Our include folder first (data/disc.h is ours), then gd04's; the Vita layer; gd-engine-core's headers
# gd04 includes (audio output, platform file for data/random_file.h); dlfcn.h for output.cpp.
target_include_directories(gh3vita PRIVATE
  ${ENGINE}/src ${UP} ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${GDCORE}/audio/include ${GDCORE}/platform/include ${SHARED} ${SHARED}/compat)
target_compile_definitions(gh3vita PRIVATE
  GD04_VERSION="gh3vita-${PROJECT_VERSION}" GD04_RUNTIME_SPIRV=0 GD04_VIDEO=0 GDCORE_HAS_AUDIO=1
  GH3VITA_VERSION="${PROJECT_VERSION}")

# vitaGL: our build (tools/build-vitagl.sh) when given, else the SDK's.
set(VITAGL_DIR "" CACHE PATH "Folder with a libvitaGL.a + vitaGL.h")
if(VITAGL_DIR)
  set(GH3_VITAGL "${VITAGL_DIR}/libvitaGL.a")
  target_include_directories(gh3vita BEFORE PRIVATE ${VITAGL_DIR})
  message(STATUS "vitaGL: ${GH3_VITAGL}")
else()
  set(GH3_VITAGL vitaGL)
endif()
target_link_libraries(gh3vita PRIVATE
  SDL3::SDL3
  ${GH3_VITAGL} vitashark SceShaccCgExt mathneon taihen_stub kubridge_stub
  SceShaccCg_stub SceGxm_stub SceDisplay_stub SceSysmodule_stub SceKernelDmacMgr_stub
  SceAppMgr_stub SceAppUtil_stub SceCommonDialog_stub SceIme_stub
  SceCtrl_stub SceTouch_stub SceMotion_stub SceHid_stub ScePower_stub
  SceAudio_stub SceAudioIn_stub
  # libpthread whole: libstdc++ takes threads as on only when its weak reference to pthread_cancel
  # resolves, which a weak reference alone never pulls from the archive (std::thread and std::async
  # then throw "Enable multithreading to use std::thread", hardware 2026-12-09).
  -Wl,--whole-archive pthread -Wl,--no-whole-archive z m stdc++)

# One-shot arguments from ux0:data/gh3vita/args.txt (src/vita_platform.cpp); the Vita has no argv.
target_link_options(gh3vita PRIVATE "-Wl,--wrap=main")
# The data folder for gd04's base path (the disc image is found there) and pref path (settings, saves).
target_link_options(gh3vita PRIVATE "-Wl,--wrap=SDL_GetBasePath" "-Wl,--wrap=SDL_GetPrefPath")
# A PS TV controller's L2 / R2 buttons on the triggers (vita_platform.cpp).
target_link_options(gh3vita PRIVATE "-Wl,--wrap=SDL_CreateWindow")
# newlib without C99 printf formats: %zu and friends rewritten (vita_platform.cpp).
target_link_options(gh3vita PRIVATE "-Wl,--wrap=vsnprintf" "-Wl,--wrap=snprintf")
# gd04 flushes its log to the memory card on every line: done on a writer thread (vita_platform.cpp).
target_link_options(gh3vita PRIVATE "-Wl,--wrap=SDL_SetLogOutputFunction")
# GD04_PERF: the song clock's steps against the wall clock's, Mixer::frameTimeMs (vita_platform.cpp).
target_link_options(gh3vita PRIVATE "-Wl,--wrap=_ZN5Mixer11frameTimeMsEv")
# Bring-up aid: C++ exceptions logged as they are thrown (vita_platform.cpp).
target_link_options(gh3vita PRIVATE "-Wl,--wrap=__cxa_throw")
# The SDK's linker script reserves __sce_headroom bytes before the data segment (the sister
# project's fix for "segment 1 overlaps" when the code ends just under a 64 KiB boundary).
target_link_options(gh3vita PRIVATE "-Wl,--defsym=__sce_headroom=0x2000")

# Extended memory mode (ATTRIBUTE2=12): about 100 MB more main RAM for the app.
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")

vita_create_self(eboot.bin gh3vita UNSAFE)
vita_create_vpk(gh3vita.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME "${VITA_APP_NAME}"
  # Placeholder art, our own (tools/make-livearea-art.py).
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../sce_sys/icon0.png sce_sys/icon0.png
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)

# Our own Vita files: full warnings (gd04's keep its own build's level).
file(GLOB_RECURSE VITA_OWN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/gd04/*.cpp")
set_source_files_properties(${VITA_OWN_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
