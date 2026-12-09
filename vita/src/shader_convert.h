// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// gd04's shader programs (render/device.h: GLSL bodies in the 330 / 300 es subset, std140 uniform blocks,
// samplers in fixed slots) as GLSL ES 1.00 for vitaGL. No GL calls: the Vita render device
// (vita/gd04/render/gl_device.cpp) uses it, and vita/tests/shader_convert_check.cpp runs it on the desktop.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vita {

// A uniform block member, a plain uniform after the conversion.
enum class UKind : uint8_t { F1, F2, F3, F4, I1, I2, I3, I4, M3, M4 };
struct UniformMember {
    UKind kind = UKind::F4;
    int count = 1;      // array length (1: not an array)
    bool array = false;
    size_t offset = 0;  // in the block's std140 bytes
    std::string name;
};
struct UniformBlock {
    std::string name;
    std::vector<UniformMember> members;
    size_t size = 0;  // std140, rounded to 16
};

struct ConvertedProgram {
    std::string vertex, fragment;                           // GLSL ES 1.00
    std::vector<UniformBlock> blocks;                       // every block either stage declares
    std::vector<std::pair<int, std::string>> attributes;    // (location, name): glBindAttribLocation before linking
    std::vector<std::string> notes;                         // what the rewrite dropped or could not convert
    bool usesVertexId = false;
};

// False (and `error`) on a uniform block member this does not handle.
bool convertProgram(const std::string& vertex, const std::string& fragment, const std::string& defines, ConvertedProgram& out,
                    std::string& error);

}  // namespace vita
