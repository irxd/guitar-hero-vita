# SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
# Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#
# GH3 PS2 reimplementation (desktop build; the Vita build comes in Phase P3).
#
# Layout:
#   src/data, src/script, src/game, src/audio  -> gh3core (static library)
#     Our PS2 versions of gd04's data layer. Our include dir comes BEFORE upstream's, so
#     "data/disc.h" etc. resolve to ours where we have one, else to gd04's header.
#   upstream gd04 files compiled unchanged     -> also in gh3core (list below)
#   src/app/*.cpp                              -> gh3ps2 (the game)
#   src/tests/<name>.cpp                       -> one executable per file (each has its own main)
cmake_minimum_required(VERSION 3.20)
project(gh3ps2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(UP "${CMAKE_CURRENT_SOURCE_DIR}/../upstream/gd-game-04/engine/src")
if(NOT EXISTS "${UP}/game/match.cpp")
  message(FATAL_ERROR "upstream not found at ${UP}: clone it (see docs/port-plan.md)")
endif()

find_package(SDL3 REQUIRED CONFIG)

# gd04 files we compile unchanged (gameplay rules, scoring, battle, tuning, song list, QB keys).
set(UPSTREAM_SOURCES
  ${UP}/data/qbkey.cpp
  ${UP}/script/pc_strings.cpp
  ${UP}/game/note_track.cpp
  ${UP}/game/player.cpp
  ${UP}/game/match.cpp
  ${UP}/game/tuning.cpp
  ${UP}/game/song_db.cpp)

file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS
  src/data/*.cpp src/script/*.cpp src/game/*.cpp src/audio/*.cpp)

add_library(gh3core STATIC ${CORE_SOURCES} ${UPSTREAM_SOURCES})
target_include_directories(gh3core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${UP}")
target_link_libraries(gh3core PUBLIC SDL3::SDL3)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  # Our own files: full warnings. Upstream files keep their own warning level.
  set_source_files_properties(${CORE_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
endif()

file(GLOB APP_SOURCES CONFIGURE_DEPENDS src/app/*.cpp)
if(APP_SOURCES)
  add_executable(gh3ps2 ${APP_SOURCES})
  target_link_libraries(gh3ps2 PRIVATE gh3core)
  target_compile_options(gh3ps2 PRIVATE -Wall -Wextra)
endif()

# --- gh3shell (Phase P2): ALL of gd04's engine (scripts, menus, 2D highway / HUD, ...) on our PS2
# data layer. Every gd04 source file is compiled unchanged, except where engine/src has a file at
# the same relative path (ours replaces it) or gh3core already compiles it. Built only with
# -DGH3_SHELL=ON: it pulls in gd-engine-core as gd04's own build does.
option(GH3_SHELL "Build gh3shell: gd04's whole engine on the PS2 data layer" OFF)
if(GH3_SHELL)
  set(UPENGINE "${UP}/..")
  # gd04's own source list, read from its CMakeLists.txt (target_sources(gd04 PRIVATE ...)).
  file(READ "${UPENGINE}/CMakeLists.txt" gd04_cmake)
  string(REGEX MATCH "target_sources\\(gd04 PRIVATE([^)]*)\\)" _ "${gd04_cmake}")
  string(REGEX MATCHALL "src/[A-Za-z0-9_/]+\\.cpp" gd04_sources "${CMAKE_MATCH_1}")
  # The upstream headers ours replace (data/disc.h, ...).
  file(GLOB_RECURSE our_headers RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/src" CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")
  set(SHELL_SOURCES "")
  set(SHELL_REPLACED "")
  set(SHELL_COPIED "")
  foreach(s ${gd04_sources})
    string(REGEX REPLACE "^src/" "" rel "${s}")
    # src/tests/ holds our own test programs, never replacements of gd04's tests.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/${rel}" AND NOT rel MATCHES "^tests/")
      list(APPEND SHELL_REPLACED "${rel}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/shell/gd04/${rel}")
      # A modified copy of a gd04 file that only the shell uses (its walk test's PS2 boot, ...).
      list(APPEND SHELL_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/shell/gd04/${rel}")
      list(APPEND SHELL_REPLACED "shell:${rel}")
    elseif(NOT "${UP}/${rel}" IN_LIST UPSTREAM_SOURCES)
      # A quoted #include looks in the including file's own folder before the include path, so
      # src/app.cpp's "data/disc.h" would find upstream's header, not ours (two Disc layouts in
      # one program). Such a file is compiled from a verbatim copy in the build tree instead.
      get_filename_component(dir "${rel}" DIRECTORY)
      set(shadowed FALSE)
      foreach(h ${our_headers})
        if(dir STREQUAL "")
          set(near "${UP}/${h}")
        else()
          set(near "${UP}/${dir}/${h}")
        endif()
        if(EXISTS "${near}")
          set(shadowed TRUE)
        endif()
      endforeach()
      if(shadowed)
        configure_file("${UPENGINE}/${s}" "${CMAKE_CURRENT_BINARY_DIR}/gd04copy/${rel}" COPYONLY)
        list(APPEND SHELL_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/gd04copy/${rel}")
        list(APPEND SHELL_COPIED "${rel}")
      else()
        list(APPEND SHELL_SOURCES "${UPENGINE}/${s}")
      endif()
    endif()
  endforeach()
  list(LENGTH SHELL_SOURCES n_shell)
  message(STATUS "gh3shell: ${n_shell} gd04 files unchanged; ours replace: ${SHELL_REPLACED}")
  message(STATUS "gh3shell: compiled from a copy (they would see an upstream header ours replace): ${SHELL_COPIED}")

  add_executable(gh3shell ${SHELL_SOURCES} shell/shell_stubs.cpp shell/ps2_natives.cpp shell/ps2_sound.cpp)
  # gd04's natives_flow.cpp, unchanged, defines gd04_addFlowNatives; shell/ps2_natives.cpp's
  # addFlowNatives calls it and adds the PS2 scripts' natives. The same for the sound natives and
  # the song preview's (shell/ps2_sound.cpp).
  set_source_files_properties("${UPENGINE}/src/ui/natives_flow.cpp" PROPERTIES COMPILE_DEFINITIONS "addFlowNatives=gd04_addFlowNatives")
  set_source_files_properties("${UPENGINE}/src/ui/natives_sound.cpp" PROPERTIES COMPILE_DEFINITIONS "addSoundNatives=gd04_addSoundNatives")
  set_source_files_properties("${UPENGINE}/src/ui/song_preview.cpp" PROPERTIES COMPILE_DEFINITIONS "addSongPreviewNatives=gd04_addSongPreviewNatives")
  target_link_libraries(gh3shell PRIVATE gh3core)
  set(GDCORE_LAUNCHER_MODULE OFF)
  add_subdirectory("${UPENGINE}/../../gd-engine-core" "${CMAKE_CURRENT_BINARY_DIR}/gd-engine-core")
  target_link_libraries(gh3shell PRIVATE gdcore)
  find_package(Threads REQUIRED)
  target_link_libraries(gh3shell PRIVATE Threads::Threads m)
  add_subdirectory("${UPENGINE}/third_party/rtmidi" "${CMAKE_CURRENT_BINARY_DIR}/rtmidi")
  target_link_libraries(gh3shell PRIVATE gd_rtmidi)
  target_compile_definitions(gh3shell PRIVATE GD04_VERSION="gh3ps2-p2" GD04_RUNTIME_SPIRV=0 GD04_VIDEO=0)
endif()

file(GLOB TEST_SOURCES CONFIGURE_DEPENDS src/tests/*.cpp)
foreach(t ${TEST_SOURCES})
  get_filename_component(name "${t}" NAME_WE)
  add_executable(${name} "${t}")
  target_link_libraries(${name} PRIVATE gh3core)
  target_compile_options(${name} PRIVATE -Wall -Wextra)
endforeach()
