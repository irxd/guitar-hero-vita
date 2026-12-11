# SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
# Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#
# gh3_shell_sources(<out var> ENGINE <engine dir> UP <gd04 src dir> BINARY <build dir>
#                   [UPSTREAM_SOURCES <files gh3core already compiles>...]
#                   [OVERRIDE_DIR <dir>] [DROP <rel paths>...])
#
# gd04's own source list (read from its CMakeLists.txt: target_sources(gd04 PRIVATE ...)), with:
#   1. OVERRIDE_DIR/<rel> when it exists (the Vita build's own versions of gd04 files);
#   2. else engine/src/<rel>: ours replaces gd04's (compiled in gh3core, not listed here);
#   3. else engine/shell/gd04/<rel>: a modified copy only the shell uses;
#   4. else gd04's file unchanged, or a verbatim copy in the build tree when a same-folder #include
#      would find an upstream header ours replaces (two Disc layouts in one program otherwise).
# Files gh3core compiles already (UPSTREAM_SOURCES) and DROP's are left out.
# Also sets <out var>_REPLACED and <out var>_COPIED (for the configure message).
function(gh3_shell_sources out)
  cmake_parse_arguments(A "" "ENGINE;UP;BINARY;OVERRIDE_DIR" "UPSTREAM_SOURCES;DROP" ${ARGN})
  set(upengine "${A_UP}/..")
  file(READ "${upengine}/CMakeLists.txt" gd04_cmake)
  string(REGEX MATCH "target_sources\\(gd04 PRIVATE([^)]*)\\)" _ "${gd04_cmake}")
  string(REGEX MATCHALL "src/[A-Za-z0-9_/]+\\.cpp" gd04_sources "${CMAKE_MATCH_1}")
  file(GLOB_RECURSE our_headers RELATIVE "${A_ENGINE}/src" CONFIGURE_DEPENDS "${A_ENGINE}/src/*.h")
  set(sources "")
  set(replaced "")
  set(copied "")
  foreach(s ${gd04_sources})
    string(REGEX REPLACE "^src/" "" rel "${s}")
    if(rel IN_LIST A_DROP)
      list(APPEND replaced "dropped:${rel}")
    elseif(A_OVERRIDE_DIR AND EXISTS "${A_OVERRIDE_DIR}/${rel}")
      list(APPEND sources "${A_OVERRIDE_DIR}/${rel}")
      list(APPEND replaced "override:${rel}")
    # src/tests/ holds our own test programs, never replacements of gd04's tests.
    elseif(EXISTS "${A_ENGINE}/src/${rel}" AND NOT rel MATCHES "^tests/")
      list(APPEND replaced "${rel}")
    elseif(EXISTS "${A_ENGINE}/shell/gd04/${rel}")
      list(APPEND sources "${A_ENGINE}/shell/gd04/${rel}")
      list(APPEND replaced "shell:${rel}")
    elseif(NOT "${A_UP}/${rel}" IN_LIST A_UPSTREAM_SOURCES)
      get_filename_component(dir "${rel}" DIRECTORY)
      set(shadowed FALSE)
      foreach(h ${our_headers})
        if(dir STREQUAL "")
          set(near "${A_UP}/${h}")
        else()
          set(near "${A_UP}/${dir}/${h}")
        endif()
        if(EXISTS "${near}")
          set(shadowed TRUE)
        endif()
      endforeach()
      if(shadowed)
        configure_file("${upengine}/${s}" "${A_BINARY}/gd04copy/${rel}" COPYONLY)
        list(APPEND sources "${A_BINARY}/gd04copy/${rel}")
        list(APPEND copied "${rel}")
      else()
        list(APPEND sources "${upengine}/${s}")
      endif()
    endif()
  endforeach()
  set(${out} "${sources}" PARENT_SCOPE)
  set(${out}_REPLACED "${replaced}" PARENT_SCOPE)
  set(${out}_COPIED "${copied}" PARENT_SCOPE)
endfunction()
