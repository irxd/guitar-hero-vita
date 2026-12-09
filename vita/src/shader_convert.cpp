// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "shader_convert.h"

#include <algorithm>
#include <regex>

#include "glsl_es100.h"

namespace vita {
namespace {

bool kindOf(const std::string& type, UKind& k) {
    static const std::pair<const char*, UKind> kTypes[] = {
        {"float", UKind::F1}, {"vec2", UKind::F2}, {"vec3", UKind::F3}, {"vec4", UKind::F4}, {"int", UKind::I1},
        {"ivec2", UKind::I2}, {"ivec3", UKind::I3}, {"ivec4", UKind::I4}, {"bool", UKind::I1}, {"mat3", UKind::M3},
        {"mat4", UKind::M4}};
    for (const auto& [name, kind] : kTypes)
        if (type == name) return k = kind, true;
    return false;
}

// std140: a member's base alignment and size (not an array); an array's elements are 16-aligned with a
// stride of the size rounded up to 16.
void std140(UKind k, size_t& align, size_t& size) {
    switch (k) {
    case UKind::F1: case UKind::I1: align = 4, size = 4; break;
    case UKind::F2: case UKind::I2: align = 8, size = 8; break;
    case UKind::F3: case UKind::I3: align = 16, size = 12; break;
    case UKind::F4: case UKind::I4: align = 16, size = 16; break;
    case UKind::M3: align = 16, size = 48; break;
    case UKind::M4: align = 16, size = 64; break;
    }
}

// Replaces every `layout(std140) uniform Name { members };` with plain uniform declarations (on one
// line, so line numbers in compiler messages still match); new blocks go to `blocks`.
bool flattenBlocks(std::string& src, std::vector<UniformBlock>& blocks, std::string& error) {
    static const std::regex kBlock(R"(layout\s*\(\s*std140\s*\)\s*uniform\s+(\w+)\s*\{([^}]*)\}\s*;)");
    static const std::regex kMember(R"(^\s*(?:(?:highp|mediump|lowp)\s+)?(\w+)\s+(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*$)");
    std::string out;
    auto begin = src.cbegin();
    std::smatch m;
    while (std::regex_search(begin, src.cend(), m, kBlock)) {
        out.append(begin, m[0].first);
        const std::string name = m[1];
        std::string body = m[2];
        for (size_t c = body.find("//"); c != std::string::npos; c = body.find("//")) {
            const size_t eol = body.find('\n', c);
            body.erase(c, eol == std::string::npos ? std::string::npos : eol - c);
        }
        UniformBlock block;
        block.name = name;
        size_t off = 0;
        std::string decls;
        size_t start = 0;
        for (size_t semi = body.find(';'); semi != std::string::npos; start = semi + 1, semi = body.find(';', start)) {
            const std::string piece = body.substr(start, semi - start);
            if (piece.find_first_not_of(" \t\r\n") == std::string::npos) continue;
            std::smatch d;
            if (!std::regex_match(piece, d, kMember)) {
                error = "uniform block " + name + ": cannot read '" + piece + "'";
                return false;
            }
            UniformMember u;
            if (!kindOf(d[1], u.kind)) {
                error = "uniform block " + name + ": type " + d[1].str() + " not handled";
                return false;
            }
            u.name = d[2];
            u.array = d[3].matched;
            u.count = u.array ? std::max(1, std::stoi(d[3].str())) : 1;
            size_t align = 0, size = 0;
            std140(u.kind, align, size);
            if (u.array) align = 16, size = (size + 15) / 16 * 16 * size_t(u.count);
            off = (off + align - 1) / align * align;
            u.offset = off;
            off += size;
            decls += "uniform " + d[1].str() + " " + u.name + (u.array ? "[" + d[3].str() + "]" : "") + ";";
            block.members.push_back(u);
        }
        block.size = (off + 15) / 16 * 16;
        out += decls;
        if (std::none_of(blocks.begin(), blocks.end(), [&](const UniformBlock& b) { return b.name == name; })) blocks.push_back(std::move(block));
        begin = m[0].second;
    }
    out.append(begin, src.cend());
    src = std::move(out);
    return true;
}

}  // namespace

bool convertProgram(const std::string& vertex, const std::string& fragment, const std::string& defines, ConvertedProgram& out,
                    std::string& error) {
    out = {};
    std::string vs = vertex, fs = fragment;
    if (!flattenBlocks(vs, out.blocks, error) || !flattenBlocks(fs, out.blocks, error)) return false;
    // As gd04's device builds them (#version, precision, the program's #defines, the stage), in the
    // ES 3.00 form the rewrite takes (its #version line becomes "#version 100").
    const std::string common = "#version 300 es\nprecision highp float;\n" + defines;
    Es100Result v = toGlslEs100(common + "#define GD_VERTEX 1\n" + vs, ShaderStage::Vertex);
    Es100Result f = toGlslEs100(common + "#define GD_FRAGMENT 1\n" + fs, ShaderStage::Fragment);
    out.vertex = std::move(v.source);
    out.fragment = std::move(f.source);
    out.attributes = std::move(v.attributes);
    out.usesVertexId = v.usesVertexId;
    for (std::string& n : v.notes) out.notes.push_back("vertex: " + n);
    for (std::string& n : f.notes) out.notes.push_back("fragment: " + n);
    return true;
}

}  // namespace vita
