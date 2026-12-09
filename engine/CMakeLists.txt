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

file(GLOB TEST_SOURCES CONFIGURE_DEPENDS src/tests/*.cpp)
foreach(t ${TEST_SOURCES})
  get_filename_component(name "${t}" NAME_WE)
  add_executable(${name} "${t}")
  target_link_libraries(${name} PRIVATE gh3core)
  target_compile_options(${name} PRIVATE -Wall -Wextra)
endforeach()
