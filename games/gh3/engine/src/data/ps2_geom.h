// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// GH3 PS2 scene geometry (.geom: venues; .mdl: props). See docs/ps2-models.md, tools/ps2/geom.py.
#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ps2geom {

struct Vertex {
    float pos[3];
    float uv[2];
    uint8_t rgba[4];  // PS2 scale: 128 = 1.0, colour and alpha
};

// One leaf batch: a triangle strip list with one set of GS registers.
struct Mesh {
    uint32_t object = 0;  // the name key of the object node it is under
    std::array<float, 3> centre{};
    float radius = 0;
    uint32_t flags = 0;   // the leaf's flags
    int group = -1;       // the texture group (index into the dictionary's groups; -1: untextured)
    bool textured = false;
    uint64_t tex0 = 0, alpha = 0, test = 0, clamp = 0;  // GS registers
    uint32_t firstVertex = 0, vertexCount = 0;
    uint32_t firstIndex = 0, indexCount = 0;  // triangles; indices count from firstVertex
};

// A quad that always faces the camera.
struct Sprite {
    Mesh mesh;  // its object and GS registers; no vertices
    float centre[3];
    float half[2];
    float uv[4][2];      // corners: left bottom, left top, right bottom, right top (I: the order)
    uint8_t rgba[4][4];
};

// One person of the crowd: an upright picture that faces the camera, showing one of the crowd's
// dancers (the game draws each into a viewport texture).
struct CrowdCard {
    uint32_t object = 0;  // the name key of its object
    uint8_t view = 0;     // which dancer: the crowd models' order
    float centre[3];
    float half[2];
    uint8_t rgb[4][3];    // corners: two at the top, two at the bottom (I); 128 = 1.0
};

struct Geom {
    std::vector<Sprite> sprites;
    std::vector<CrowdCard> crowd;
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<Mesh> meshes;
    uint32_t objects = 0, skipped = 0;  // skipped: batches of a kind not read
};

// Throws std::runtime_error on a malformed file.
Geom parse(const uint8_t* data, size_t size);

// A v6 texture dictionary's records by (group index, TEX0): the index of the texture in
// gh3tex::decodeTexDict's result.
uint64_t texKey(int group, uint64_t tex0);
std::unordered_map<uint64_t, uint32_t> texIndex(const uint8_t* data, size_t size);

}  // namespace ps2geom
