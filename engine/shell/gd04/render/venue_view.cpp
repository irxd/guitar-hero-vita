// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-10: a PS2 venue. Vertex colours
// (baked lighting) times texture, with each mesh's own GS blend, alpha test and wrap.
#include "render/venue_view.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <exception>

#include "data/disc.h"
#include "data/pak.h"
#include "data/ps2_geom.h"
#include "data/qbkey.h"
#include "data/texture.h"
#include "render/camera.h"
#include "render/rmath.h"

namespace {

constexpr uint32_t K(const char* s) { return qbkey::key(s); }

const char* kVertex = R"(
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUv;
layout(std140) uniform GdVenueFrame {
    mat4 uViewProj;
};
out vec4 vColor;
out vec2 vUv;
void main() {
    vColor = aColor * 1.9921875;  // PS2 colours: 128 is 1.0
    vUv = aUv;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

// The plain one, and with the alpha test (a discard is slow on the Vita's GPU).
const char* kFragment = R"(
in vec4 vColor;
in vec2 vUv;
uniform sampler2D sDiffuse;
out vec4 fragColor;
void main() {
    fragColor = texture(sDiffuse, vUv) * vColor;
}
)";

const char* kCutFragment = R"(
in vec4 vColor;
in vec2 vUv;
layout(std140) uniform GdVenueMat {
    vec4 uMat;      // x: alpha reference, y: fixed alpha (< 0: the source's), z: 1 the colour is the alpha (brighten)
};
uniform sampler2D sDiffuse;
out vec4 fragColor;
void main() {
    vec4 c = texture(sDiffuse, vUv) * vColor;
    if (c.a < uMat.x) discard;
    if (uMat.y >= 0.0) c.a = uMat.y;
    if (uMat.z > 0.5) c.rgb = vec3(c.a);
    fragColor = c;
}
)";

struct FrameUniforms {
    float viewProj[16];
};
struct MatUniforms {
    float mat[4];
};

const gfx::VertexLayout& layout() {
    static const gfx::VertexLayout l = [] {
        gfx::VertexLayout v;
        v.stride = sizeof(ps2geom::Vertex);
        v.attribs[0] = {gfx::kAttribPos, 3, gfx::AttribType::Float, offsetof(ps2geom::Vertex, pos)};
        v.attribs[1] = {gfx::kAttribUv, 2, gfx::AttribType::Float, offsetof(ps2geom::Vertex, uv)};
        v.attribs[2] = {gfx::kAttribColor, 4, gfx::AttribType::UNorm8, offsetof(ps2geom::Vertex, rgba)};
        return v;
    }();
    return l;
}

}  // namespace

VenueView::VenueView() = default;
VenueView::~VenueView() { shutdown(); }

gfx::ProgramDesc VenueView::programDesc() {
    gfx::ProgramDesc d;
    d.name = "venue";
    d.vertex = kVertex;
    d.fragment = kFragment;
    d.uniformBlocks = {"GdVenueFrame"};
    d.samplers = {"sDiffuse"};
    return d;
}

static gfx::ProgramDesc cutProgramDesc() {
    gfx::ProgramDesc d = VenueView::programDesc();
    d.name = "venue cut";
    d.fragment = kCutFragment;
    d.uniformBlocks = {"GdVenueFrame", "GdVenueMat"};
    return d;
}

void VenueView::setOverride(uint32_t, gfx::TextureId) {}
void VenueView::drawVolumes(const venue::CamPose&, const venue::LightShow&) {}
void VenueView::drawRaytraced(const venue::CamPose&, const venue::LightShow&, gfx::TextureId) {}
void VenueView::drawProjectors(const venue::CamPose&, const venue::LightShow&) {}

void VenueView::shutdown() {
    if (!dev_) return;
    if (program_) dev_->destroyProgram(program_);
    if (vb_) dev_->destroyBuffer(vb_);
    if (ib_) dev_->destroyBuffer(ib_);
    if (white_) dev_->destroyTexture(white_);
    if (cutProgram_) dev_->destroyProgram(cutProgram_);
    cutProgram_ = {}, program_ = {}, vb_ = {}, ib_ = {}, white_ = {};
    for (gfx::TextureId t : textures_) dev_->destroyTexture(t);
    textures_.clear();
    items_.clear();
    dev_ = nullptr;
}

bool VenueView::init(gfx::RenderDevice& dev, const Disc& disc, const venue::Venue& v, const std::vector<uint32_t>&, std::string& error) {
    shutdown();
    dev_ = &dev;
    v_ = &v;
    program_ = dev.createProgram(programDesc(), error);
    if (program_) cutProgram_ = dev.createProgram(cutProgramDesc(), error);
    if (!cutProgram_) return false;
    stats_ = Stats{};
    const uint32_t whitePixel = 0xFFFFFFFFu;
    gfx::TextureDesc wd;
    wd.width = wd.height = 1;
    const gfx::TexLevel wl{&whitePixel, 4};
    white_ = dev.createTexture(wd, &wl, error);

    // The zone's dictionaries: each one's textures by (group, TEX0).
    std::vector<std::unordered_map<uint64_t, gfx::TextureId>> dicts;
    const std::string pakPath = "DATA/COMPRESSED/ZONES/" + v.zone + ".pak.xen";
    try {
        const auto pak = Pak::shared(disc, pakPath);
        for (const PakEntry& e : pak->entries()) {
            if (e.type != K(".tex")) continue;
            auto [p, size] = pak->data(e);
            const auto index = ps2geom::texIndex(p, size);
            std::vector<gfx::TextureId> ids;
            for (const gh3tex::Texture& t : gh3tex::decodeTexDict(p, size)) {
                std::string err;
                gfx::TextureId id;
                if (t.supported && !t.levels.empty()) {
                    auto levels = t.texLevels();
                    id = dev.createTexture(t.desc(), levels.data(), err);
                    if (id) textures_.push_back(id);
                }
                ids.push_back(id);
            }
            auto& d = dicts.emplace_back();
            for (const auto& [k, i] : index)
                if (i < ids.size()) d.emplace(k, ids[i]);
        }
    } catch (const std::exception& ex) {
        error = pakPath + ": " + ex.what();
        return false;
    }
    stats_.textures = textures_.size();

    std::vector<ps2geom::Vertex> verts;
    std::vector<uint16_t> idx;
    size_t noNode = 0, skipped = 0;
    for (const venue::Part& part : v.parts) {
        if (!part.geom) continue;
        const ps2geom::Geom& g = *part.geom;
        skipped += g.skipped;
        const uint32_t vBase = uint32_t(verts.size()), iBase = uint32_t(idx.size());
        verts.insert(verts.end(), g.vertices.begin(), g.vertices.end());
        idx.insert(idx.end(), g.indices.begin(), g.indices.end());
        for (const ps2geom::Mesh& m : g.meshes) {
            Item it;
            it.first = iBase + m.firstIndex, it.count = m.indexCount, it.vertexBase = vBase + m.firstVertex;
            it.object = m.object, it.center = m.centre, it.radius = m.radius;
            if (auto n = v.nodeIndex.find(m.object); n != v.nodeIndex.end()) it.node = int(n->second);
            else ++noNode;
            if (m.textured && part.dict >= 0 && size_t(part.dict) < dicts.size()) {
                const auto& d = dicts[size_t(part.dict)];
                if (auto t = d.find(ps2geom::texKey(m.group, m.tex0)); t != d.end()) it.diffuse = t->second;
                if (!it.diffuse) ++stats_.missingTextures;
            }
            it.sampler.wrap = (m.clamp & 3) ? gfx::Wrap::Clamp : gfx::Wrap::Repeat;
            // ALPHA_1: colour = (A - B) x C + D, A / B / D: 0 source, 1 destination, 2 none; C: 0 source
            // alpha, 1 destination alpha, 2 the fixed alpha in the register's high word.
            const unsigned a = unsigned(m.alpha), A = a & 3, B = (a >> 2) & 3, C = (a >> 4) & 3, D = (a >> 6) & 3;
            if (A == B) it.mode = Mode::Opaque;
            else if (A == 0 && B == 1) it.mode = Mode::Blend;
            else if (A == 0 && B == 2 && D == 1) it.mode = Mode::Add;
            else if (A == 2 && B == 0 && D == 1) it.mode = Mode::Subtract;
            else if (A == 1 && B == 2) it.mode = Mode::Brighten;
            if (it.mode != Mode::Opaque && C == 2) it.fixAlpha = float((m.alpha >> 32) & 0xFF) / 128.0f;
            // TEST_1: bit 0 the alpha test, 1..3 its function (5: >=), 4..11 its reference; 17..18 the
            // depth test (1: always, 2: >=).
            if ((m.test & 1) && ((m.test >> 1) & 7) >= 5) it.alphaRef = (float((m.test >> 4) & 0xFF) - 0.5f) / 128.0f;
            it.depthTest = ((m.test >> 17) & 3) != 1;
            stats_.triangles += it.count / 3;
            ++stats_.meshes;
            items_.push_back(it);
        }
    }
    if (verts.empty()) {
        error = v.zone + ": no geometry";
        return false;
    }
    // Opaque meshes by state, so neighbours can share a draw; the indices in that order, and
    // counted from the first vertex while 16 bits hold them all (every venue does).
    std::stable_sort(items_.begin(), items_.end(), [](const Item& a, const Item& b) { return a.stateKey() < b.stateKey(); });
    {
        const bool flat = verts.size() <= 0x10000;
        std::vector<uint16_t> sorted;
        sorted.reserve(idx.size());
        for (Item& it : items_) {
            const uint32_t first = uint32_t(sorted.size());
            for (uint32_t k = 0; k < it.count; ++k) sorted.push_back(uint16_t(idx[it.first + k] + (flat ? it.vertexBase : 0)));
            it.first = first;
            if (flat) it.vertexBase = 0;
        }
        idx = std::move(sorted);
    }
    vb_ = dev.createBuffer(gfx::BufferKind::Vertex, verts.size() * sizeof(ps2geom::Vertex), verts.data(), false);
    ib_ = dev.createBuffer(gfx::BufferKind::Index, idx.size() * sizeof(uint16_t), idx.data(), false);
    using ull = unsigned long long;
    SDL_Log("venue %s: %llu meshes, %llu triangles, %llu vertices, %llu textures (%llu meshes miss theirs), %llu meshes without a node, "
            "%llu sprite batches left out, %llu lights",
            v.zone.c_str(), ull(stats_.meshes), ull(stats_.triangles), ull(verts.size()), ull(stats_.textures),
            ull(stats_.missingTextures), ull(noNode), ull(skipped), ull(v.lights.size()));
    return true;
}

void VenueView::cameraGlobals(const venue::CamPose& cam, bool clipZeroToOne, double seconds, gh3shader::Globals& g, gfx::Mat4* viewProjOut,
                              float aspect, bool flipY, gfx::Mat4* viewOut) {
    (void)clipZeroToOne;
    // Direct3D conventions as GH3's shaders expect them: view space x right,
    // y up, z forward (the camera's +z), projection to depth 0..1 (the
    // shaders' clip depth is converted to OpenGL's when exported).
    const venue::Vec3 fwd = venue::rotate(cam.rot, {0, 0, 1});
    const venue::Vec3 up = venue::rotate(cam.rot, {0, 1, 0});
    const venue::Vec3 right = venue::rotate(cam.rot, {-1, 0, 0});
    gfx::Mat4 view;
    const venue::Vec3 rows[3] = {right, up, fwd};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) view.at(r, c) = rows[r][size_t(c)];
        view.at(r, 3) = -(rows[r][0] * cam.pos[0] + rows[r][1] * cam.pos[1] + rows[r][2] * cam.pos[2]);
    }
    gfx::Mat4 inv;  // camera to world
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) inv.at(r, c) = rows[c][size_t(r)];
        inv.at(r, 3) = cam.pos[size_t(r)];
    }
    const float hfov = cam.fov * 3.14159265f / 180.0f;
    const float sx = 1.0f / std::tan(hfov * 0.5f), sy = sx * aspect;
    const float zn = 0.05f, zf = 4000.0f;
    gfx::Mat4 proj;
    proj.at(0, 0) = sx, proj.at(1, 1) = flipY ? -sy : sy;
    proj.at(2, 2) = zf / (zf - zn), proj.at(2, 3) = -zn * zf / (zf - zn);
    proj.at(3, 2) = 1, proj.at(3, 3) = 0;
    proj.at(0, 2) += jitterX + lensShiftX, proj.at(1, 2) += jitterY;  // Enhanced TAA's sub-pixel jitter, the lens shift (0 otherwise)
    const gfx::Mat4 vp = proj * view;
    g = gh3shader::Globals{};
    g.setMatrix(gh3shader::kRegView, view, 4);
    g.setMatrix(gh3shader::kRegProjection, proj, 4);
    g.setMatrix(gh3shader::kRegInvView, inv, 4);
    g.setMatrix(gh3shader::kRegViewProj, vp, 4);
    g.setMatrix(gh3shader::kRegTexProj0, gfx::Mat4::identity(), 4);
    g.set(gh3shader::kRegInvProj, 1.0f / sx, 1.0f / sy, 0, 0);
    const float t = float(seconds);
    g.set(gh3shader::kRegTime, t, t, t, t);
    g.set(gh3shader::kRegViewport, gfx::kLogicalW, gfx::kLogicalH, 1.0f / gfx::kLogicalW, 1.0f / gfx::kLogicalH);
    // g_distanceLODScaler: max(x, w * (y - distance)) scales the normal and
    // specular detail; x = 1 keeps the full detail [I].
    g.set(gh3shader::kRegDistanceLodScaler, 1, 0, 0, 0);
    // The static shadow (light) map applies fully to the SH and key lights [I].
    g.set(gh3shader::kRegShadowLightIntensity, 1, 1, 1, 1);
    g.set(gh3shader::kRegShadowMapSize, 1024, 1024, 1.0f / 1024, 1.0f / 1024);
    g.set(gh3shader::kRegShadowLevel, 0, 0, 0, 0);
    g.set(gh3shader::kRegShadowMapConstants, 1, 0, 0, 0);
    if (viewProjOut) *viewProjOut = vp;
    if (viewOut) *viewOut = view;
}

void VenueView::draw(const venue::CamPose& cam, const std::vector<venue::LightState>&, const venue::LightShow& show) {
    if (!dev_ || !program_) return;
    gfx::RenderDevice& d = *dev_;
    const venue::Vec3 fwd = venue::rotate(cam.rot, {0, 0, 1});
    const venue::Vec3 up = venue::rotate(cam.rot, {0, 1, 0});
    // Screen right is the camera's local -x (a right-handed world seen down +z) [I: checked on the venues' signs].
    const venue::Vec3 right = venue::rotate(cam.rot, {-1, 0, 0});
    gfx::Mat4 view;
    const venue::Vec3 rows[3] = {right, up, {-fwd[0], -fwd[1], -fwd[2]}};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) view.at(r, c) = rows[r][size_t(c)];
        view.at(r, 3) = -(rows[r][0] * cam.pos[0] + rows[r][1] * cam.pos[1] + rows[r][2] * cam.pos[2]);
    }
    const float aspect = gfx::kLogicalW / gfx::kLogicalH;
    const float hfov = cam.fov * 3.14159265f / 180.0f;
    const float yfov = 2.0f * std::atan(std::tan(hfov * 0.5f) / aspect);
    gfx::Mat4 proj = gfx::Mat4::perspective(yfov, aspect, 0.05f, 4000.0f, d.info().clipDepthZeroToOne);
    proj.at(0, 2) -= jitterX + lensShiftX, proj.at(1, 2) -= jitterY;  // GL's -z forward: the same NDC shift
    const gfx::Mat4 vp = proj * view;

    FrameUniforms fu{};
    std::memcpy(fu.viewProj, vp.m, sizeof fu.viewProj);
    const gfx::UniformData frame = d.stageUniforms(&fu, sizeof fu);
    // The view's sides: a mesh whose sphere is wholly outside one is skipped.
    float planes[4][4];
    for (int p = 0; p < 4; ++p) {
        float len = 0;
        for (int c = 0; c < 4; ++c) {
            planes[p][c] = vp.at(3, c) + (p & 1 ? -1.0f : 1.0f) * vp.at(p >> 1, c);
            if (c < 3) len += planes[p][c] * planes[p][c];
        }
        len = std::sqrt(len);
        for (float& f : planes[p]) f /= len;
    }
    seen_.clear();
    size_t solids = 0;
    for (const Item& it : items_) {
        bool in = true;
        for (const auto& p : planes)
            in = in && p[0] * it.center[0] + p[1] * it.center[1] + p[2] * it.center[2] + p[3] > -it.radius;
        if (!in) continue;
        if (it.node >= 0) {
            const venue::Node& n = v_->nodes[size_t(it.node)];
            const int vis = visible_ ? visible_(n.name) : -1;
            if (vis == 0) continue;
            if (vis < 0 && !n.createdAtStart && !(n.createdOn && show.flag(n.createdOn))) continue;
        }
        seen_.push_back(&it);
        solids += it.mode == Mode::Opaque;
    }
    // The blended ones (after the opaque ones) back to front.
    auto depth = [&](const Item* it) {
        float s = 0;
        for (size_t k = 0; k < 3; ++k) s += (it->center[k] - cam.pos[k]) * fwd[k];
        return s;
    };
    std::stable_sort(seen_.begin() + std::ptrdiff_t(solids), seen_.end(), [&](const Item* a, const Item* b) { return depth(a) > depth(b); });
    stats_.drawsLastFrame = 0;
    for (size_t i = 0; i < seen_.size();) {
        const Item& it = *seen_[i];
        uint32_t count = it.count;
        // Neighbours in the index buffer with the same state go in the same draw.
        for (++i; i < seen_.size() && seen_[i]->first == it.first + count && seen_[i]->sameState(it); ++i) count += seen_[i]->count;
        const bool cut = it.alphaRef > 0 || it.fixAlpha >= 0 || it.mode == Mode::Brighten;
        gfx::DrawCall c;
        c.program = cut ? cutProgram_ : program_;
        c.layout = &layout();
        c.vertices = vb_, c.vertexOffset = size_t(it.vertexBase) * sizeof(ps2geom::Vertex);
        c.indices = ib_, c.first = int(it.first), c.count = int(count);
        c.textures[0] = it.diffuse ? it.diffuse : white_;
        c.samplers[0] = it.sampler;
        gfx::PipelineState& s = c.state;
        s.depthTest = it.depthTest;
        s.depthWrite = it.mode == Mode::Opaque;
        s.blend = it.mode != Mode::Opaque;
        switch (it.mode) {
        case Mode::Opaque: break;
        case Mode::Blend: s.src = gfx::BlendFactor::SrcAlpha, s.dst = gfx::BlendFactor::InvSrcAlpha; break;
        case Mode::Add: s.src = gfx::BlendFactor::SrcAlpha, s.dst = gfx::BlendFactor::One; break;
        case Mode::Subtract: s.src = gfx::BlendFactor::SrcAlpha, s.dst = gfx::BlendFactor::One, s.op = gfx::BlendOp::ReverseSubtract; break;
        case Mode::Brighten: s.src = gfx::BlendFactor::DstColor, s.dst = gfx::BlendFactor::One; break;
        }
        const MatUniforms mu{{it.alphaRef, it.fixAlpha, it.mode == Mode::Brighten ? 1.0f : 0.0f, 0}};
        c.uniforms[0] = frame;
        if (cut) c.uniforms[1] = {&mu, sizeof mu, 0};
        d.draw(c);
        ++stats_.drawsLastFrame;
    }
}
