// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Desktop check of the Vita shader conversion (vita/src/shader_convert.cpp), no Vita needed:
//   shader_convert_check <out dir> <gd04 source file>...
// Every raw-string shader stage in the given files (`name = R"(...)"` with gl_Position: vertex; with a
// fragment output: fragment) goes through the conversion; the GLSL ES 1.00 result is written to
// <out dir>/<file>_<name>.<vert|frag> with the blocks' std140 layout and the notes printed.
// tools/check-vita-shaders.sh then validates the outputs with glslangValidator.
#include <cstdio>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>

#include "shader_convert.h"

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <out dir> <gd04 source>...\n", argv[0]);
        return 2;
    }
    const std::string outDir = argv[1];
    // What the callers always define at run time: enhanced_fx.cpp sets every PASS_* switch and GD_HDR
    // (all 0 is its copy pass; the enhancements are off on the Vita, so one variant is enough here).
    static const char* kDefines =
        "#define PASS_DOWN 0\n#define PASS_UP 0\n#define PASS_AO 0\n#define PASS_COMPOSITE 0\n#define PASS_STARBLUR 0\n"
        "#define PASS_TAA 0\n#define PASS_FXAA 0\n#define PASS_DOWNSAMPLE 0\n#define PASS_EASU 0\n#define PASS_RCAS 0\n"
        "#define PASS_FINISH 0\n#define PASS_LUM 0\n#define PASS_ADAPT 0\n#define GD_HDR 0\n";
    static const std::regex kRaw(R"re((\w+)\s*=\s*R"\(([\s\S]*?)\)")re");
    int written = 0, failed = 0;
    for (int a = 2; a < argc; ++a) {
        std::ifstream in(argv[a]);
        if (!in) {
            std::fprintf(stderr, "cannot read %s\n", argv[a]);
            return 2;
        }
        std::stringstream buf;
        buf << in.rdbuf();
        const std::string text = buf.str();
        std::string file = argv[a];
        file = file.substr(file.find_last_of('/') + 1);
        file = file.substr(0, file.find('.'));
        for (std::sregex_iterator it(text.begin(), text.end(), kRaw), end; it != end; ++it) {
            const std::string name = (*it)[1], src = (*it)[2];
            const bool vertex = src.find("gl_Position") != std::string::npos;
            const bool fragment = !vertex && (src.find("out vec4") != std::string::npos || src.find("gl_FragColor") != std::string::npos);
            if (!vertex && !fragment) continue;  // a helper snippet, not a stage
            vita::ConvertedProgram p;
            std::string error;
            if (!vita::convertProgram(vertex ? src : "", vertex ? "" : src, kDefines, p, error)) {
                std::printf("FAIL %s %s: %s\n", file.c_str(), name.c_str(), error.c_str());
                ++failed;
                continue;
            }
            const std::string path = outDir + "/" + file + "_" + name + (vertex ? ".vert" : ".frag");
            std::ofstream(path) << (vertex ? p.vertex : p.fragment);
            std::printf("%s %s -> %s\n", file.c_str(), name.c_str(), path.c_str());
            for (const vita::UniformBlock& b : p.blocks) {
                std::printf("  block %s (%zu bytes):", b.name.c_str(), b.size);
                for (const vita::UniformMember& m : b.members) std::printf(" %s@%zu%s", m.name.c_str(), m.offset, m.array ? "[]" : "");
                std::printf("\n");
            }
            for (const auto& [loc, attr] : p.attributes) std::printf("  attribute %d = %s\n", loc, attr.c_str());
            for (const std::string& n : p.notes) std::printf("  note: %s\n", n.c_str());
            ++written;
        }
    }
    std::printf("%d stage(s) converted, %d failed\n", written, failed);
    return failed ? 1 : 0;
}
