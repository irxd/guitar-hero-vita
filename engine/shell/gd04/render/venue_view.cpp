// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-10: a PS2 venue. Vertex colours
// (baked lighting) times texture, with each mesh's own GS blend, alpha test and wrap.
#include "render/venue_view.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <array>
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
#include "script/globals.h"

namespace {

constexpr uint32_t K(const char* s) { return qbkey::key(s); }

const char* kVertex = R"(
layout(location = 0) in vec4 aPos;  // w: the light group
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUv;
layout(std140) uniform GdVenueFrame {
    mat4 uViewProj;
    vec4 uGroup[16];  // VenueView::kMaxGroups
};
out vec4 vColor;
out vec2 vUv;
void main() {
    vColor = aColor * 1.9921875 * uGroup[int(aPos.w + 0.5)];  // PS2 colours: 128 is 1.0
    vUv = aUv;
    gl_Position = uViewProj * vec4(aPos.xyz, 1.0);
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

// The alpha test of what is blended and writes no depth: below the reference it adds nothing to the
// picture, which is the same, without the discard.
const char* kSoftFragment = R"(
in vec4 vColor;
in vec2 vUv;
layout(std140) uniform GdVenueMat {
    vec4 uMat;      // as kCutFragment's
};
uniform sampler2D sDiffuse;
out vec4 fragColor;
void main() {
    vec4 c = texture(sDiffuse, vUv) * vColor;
    float on = step(uMat.x, c.a);
    if (uMat.y >= 0.0) c.a = uMat.y;
    if (uMat.z > 0.5) c.rgb = vec3(c.a);
    fragColor = c * on;
}
)";

struct FrameUniforms {
    float viewProj[16];
    float group[VenueView::kMaxGroups][4];
};
struct MatUniforms {
    float mat[4];
};


// A vertex as drawn (VenueView::Vtx): the geometry's, with its light group.
struct DrawVertex {
    float pos[3];
    float group;
    float uv[2];
    uint8_t rgba[4];
};

const gfx::VertexLayout& layout() {
    static const gfx::VertexLayout l = [] {
        gfx::VertexLayout v;
        v.stride = sizeof(DrawVertex);
        v.attribs[0] = {gfx::kAttribPos, 4, gfx::AttribType::Float, offsetof(DrawVertex, pos)};
        v.attribs[1] = {gfx::kAttribUv, 2, gfx::AttribType::Float, offsetof(DrawVertex, uv)};
        v.attribs[2] = {gfx::kAttribColor, 4, gfx::AttribType::UNorm8, offsetof(DrawVertex, rgba)};
        return v;
    }();
    return l;
}

// A mesh's drawing state from its GS registers.
template <class Item, class Mode>
void readGs(const ps2geom::Mesh& m, Item& it) {
    it.sampler.wrap = (m.clamp & 3) ? gfx::Wrap::Clamp : gfx::Wrap::Repeat;
    // ALPHA_1: colour = (A - B) x C + D, A / B / D: 0 source, 1 destination, 2 none; C: 0 source
    // alpha, 1 destination alpha, 2 the fixed alpha in the register's high word.
    const unsigned a = unsigned(m.alpha), A = a & 3, B = (a >> 2) & 3, C = (a >> 4) & 3, D = (a >> 6) & 3;
    if (A == B) it.mode = Mode::Opaque;
    else if (A == 0 && B == 1) it.mode = Mode::Blend;
    else if (A == 0 && B == 2 && D == 1) it.mode = Mode::Add;
    else if (A == 2 && B == 0 && D == 1) it.mode = Mode::Subtract;
    else if (A == 1 && B == 2 && D == 2) it.mode = Mode::Scale;
    else if (A == 1 && B == 2) it.mode = Mode::Brighten;
    if (it.mode != Mode::Opaque && C == 2) it.fixAlpha = float((m.alpha >> 32) & 0xFF) / 128.0f;
    // TEST_1: bit 0 the alpha test, 1..3 its function (5: >=), 4..11 its reference; 17..18 the
    // depth test (1: always, 2: >=).
    if ((m.test & 1) && ((m.test >> 1) & 7) >= 5) it.alphaRef = (float((m.test >> 4) & 0xFF) - 0.5f) / 128.0f;
    // Blended, a test against all but nothing (the reference 1 most have) changes no picture: left out.
    if (it.mode != Mode::Opaque && it.alphaRef < 0.02f) it.alphaRef = 0;
    it.depthTest = ((m.test >> 17) & 3) != 1;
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

static gfx::ProgramDesc softProgramDesc() {
    gfx::ProgramDesc d = cutProgramDesc();
    d.name = "venue soft";
    d.fragment = kSoftFragment;
    return d;
}

void VenueView::setOverride(uint32_t, gfx::TextureId id) { cardTexture_ = id; }

// The crowd's cards, far to near: upright to the screen, each with its dancer's picture.
void VenueView::drawCrowd(const venue::CamPose& cam) {
    if (!cardTexture_ || cards_.empty() || cardKeys_.empty()) return;
    const venue::Vec3 fwd = venue::rotate(cam.rot, {0, 0, 1}), up = venue::rotate(cam.rot, {0, 1, 0}), right = venue::rotate(cam.rot, {-1, 0, 0});
    cardOrder_.clear();
    for (const Card& k : cards_) {
        const float* c = k.c.centre;
        const float r = std::sqrt(k.c.half[0] * k.c.half[0] + k.c.half[1] * k.c.half[1]);
        bool in = k.c.view < cardKeys_.size();
        for (const auto& p : planes_) in = in && p[0] * c[0] + p[1] * c[1] + p[2] * c[2] + p[3] > -r;
        if (!in) continue;
        float s = 0;
        for (size_t i = 0; i < 3; ++i) s += (c[i] - cam.pos[i]) * fwd[i];
        if (s <= 0) continue;
        if (k.node >= 0 && visible_ && visible_(v_->nodes[size_t(k.node)].name) == 0) continue;
        cardOrder_.emplace_back(s, &k);
    }
    if (cardOrder_.empty()) return;
    std::sort(cardOrder_.begin(), cardOrder_.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    cardVerts_.clear();
    const float cell = 1.0f / float(cardKeys_.size());
    for (const auto& [depthAlong, k] : cardOrder_)
        for (int i = 0; i < 4; ++i) {  // left top, right top, left bottom, right bottom
            const float x = (i & 1) ? 1.0f : -1.0f, y = i < 2 ? 1.0f : -1.0f;
            Vtx o{};
            for (size_t a = 0; a < 3; ++a) o.pos[a] = k->c.centre[a] + right[a] * x * k->c.half[0] + up[a] * y * k->c.half[1];
            o.group = k->group;
            o.uv[0] = (float(k->c.view) + (i & 1 ? 1.0f : 0.0f)) * cell, o.uv[1] = i < 2 ? 0.0f : 1.0f;
            for (size_t a = 0; a < 3; ++a) o.rgba[a] = k->c.rgb[i][a];
            o.rgba[3] = 128;
            cardVerts_.push_back(o);
        }
    dev_->updateBuffer(cardVb_, 0, cardVerts_.data(), cardVerts_.size() * sizeof(Vtx));
    gfx::DrawCall c;
    c.program = cutProgram_;
    c.layout = &layout();
    c.vertices = cardVb_, c.indices = cardIb_, c.count = int(cardOrder_.size() * 6);
    c.textures[0] = cardTexture_;
    c.samplers[0].wrap = gfx::Wrap::Clamp;
    c.state.depthTest = c.state.depthWrite = c.state.blend = true;
    c.state.src = gfx::BlendFactor::SrcAlpha, c.state.dst = gfx::BlendFactor::InvSrcAlpha;
    const MatUniforms mu{{0.3f, -1, 0, 0}};
    c.uniforms[0] = frame_, c.uniforms[1] = {&mu, sizeof mu, 0};
    dev_->draw(c);
    ++stats_.drawsLastFrame;
}
// The beams and glows of the light housings, over the band.
void VenueView::drawVolumes(const venue::CamPose& cam, const venue::LightShow&) {
    if (dev_) flush(flareStream_, cam);
}
void VenueView::drawRaytraced(const venue::CamPose&, const venue::LightShow&, gfx::TextureId) {}
void VenueView::drawProjectors(const venue::CamPose&, const venue::LightShow&) {}

void VenueView::shutdown() {
    if (!dev_) return;
    if (program_) dev_->destroyProgram(program_);
    if (vb_) dev_->destroyBuffer(vb_);
    if (ib_) dev_->destroyBuffer(ib_);
    if (white_) dev_->destroyTexture(white_);
    if (cutProgram_) dev_->destroyProgram(cutProgram_);
    if (softProgram_) dev_->destroyProgram(softProgram_);
    softProgram_ = {}, cutProgram_ = {}, program_ = {}, vb_ = {}, ib_ = {}, white_ = {};
    if (cardVb_) dev_->destroyBuffer(cardVb_);
    if (cardIb_) dev_->destroyBuffer(cardIb_);
    cardVb_ = {}, cardIb_ = {}, cardTexture_ = {};
    cards_.clear(), cardOrder_.clear();
    for (gfx::TextureId t : textures_) dev_->destroyTexture(t);
    textures_.clear();
    for (Stream* st : {&solidStream_, &blendStream_, &flareStream_}) {
        if (st->vb) dev_->destroyBuffer(st->vb);
        if (st->ib) dev_->destroyBuffer(st->ib);
        *st = {};
    }
    dyn_.clear(), propMeshes_.clear(), sprites_.clear(), props_.clear(), projectors_.clear(), places_.clear();
    dicts_.clear(), stex_.clear();
    projectorsMapped_ = false;
    items_.clear();
    dev_ = nullptr;
}

bool VenueView::init(gfx::RenderDevice& dev, const Disc& disc, const venue::Venue& v, const std::vector<uint32_t>& crowd, std::string& error) {
    shutdown();
    dev_ = &dev;
    v_ = &v;
    cardKeys_ = crowd;
    program_ = dev.createProgram(programDesc(), error);
    if (program_) cutProgram_ = dev.createProgram(cutProgramDesc(), error);
    if (cutProgram_) softProgram_ = dev.createProgram(softProgramDesc(), error);
    if (!softProgram_) return false;
    stats_ = Stats{};
    const uint32_t whitePixel = 0xFFFFFFFFu;
    gfx::TextureDesc wd;
    wd.width = wd.height = 1;
    const gfx::TexLevel wl{&whitePixel, 4};
    white_ = dev.createTexture(wd, &wl, error);

    // The zone's dictionaries: each one's textures by (group, TEX0).
    auto& dicts = dicts_;
    std::unordered_map<uint32_t, uint8_t> lowAlpha;  // a texture's lowest alpha
    const std::string pakPath = "DATA/COMPRESSED/ZONES/" + v.zone + ".pak.xen";
    try {
        const auto pak = Pak::shared(disc, pakPath);
        for (const PakEntry& e : pak->entries()) {
            if (e.type != K(".tex") && e.type != K(".stex")) continue;
            if (e.type == K(".stex") && std::none_of(v.models.begin(), v.models.end(), [&](const venue::Model& m) { return m.stex == e.pakName; })) continue;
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
                    if (id && t.format == gfx::TexFormat::RGBA8) {
                        uint8_t low = 255;
                        for (size_t k = 3; k < t.levels[0].size(); k += 4) low = std::min(low, t.levels[0][k]);
                        lowAlpha[id.id] = low;
                    }
                }
                ids.push_back(id);
            }
            auto& d = e.type == K(".tex") ? dicts.emplace_back() : stex_[e.pakName];
            for (const auto& [k, i] : index)
                if (i < ids.size()) d.emplace(k, ids[i]);
        }
    } catch (const std::exception& ex) {
        error = pakPath + ": " + ex.what();
        return false;
    }
    stats_.textures = textures_.size();

    static_assert(sizeof(DrawVertex) == sizeof(Vtx));
    std::vector<DrawVertex> verts;
    groups_.assign(1, Group{});  // [0]: none
    tuned_ = false;
    std::vector<uint16_t> idx;
    size_t noNode = 0, skipped = 0, noTest = 0, tested = 0;
    for (const venue::Part& part : v.parts) {
        if (!part.geom) continue;
        const ps2geom::Geom& g = *part.geom;
        skipped += g.skipped;
        const uint32_t vBase = uint32_t(verts.size()), iBase = uint32_t(idx.size());
        verts.reserve(verts.size() + g.vertices.size());
        for (const ps2geom::Vertex& a : g.vertices)
            verts.push_back({{a.pos[0], a.pos[1], a.pos[2]}, 0, {a.uv[0], a.uv[1]}, {a.rgba[0], a.rgba[1], a.rgba[2], a.rgba[3]}});
        idx.insert(idx.end(), g.indices.begin(), g.indices.end());
        for (const ps2geom::Mesh& m : g.meshes) {
            Item it;
            it.first = iBase + m.firstIndex, it.count = m.indexCount, it.vertexBase = vBase + m.firstVertex;
            it.object = m.object, it.center = m.centre, it.radius = m.radius;
            if (auto n = v.nodeIndex.find(m.object); n != v.nodeIndex.end()) it.node = int(n->second);
            else ++noNode;
            if (const uint32_t lg = it.node >= 0 ? v.nodes[size_t(it.node)].lightGroup : 0) {
                size_t gi = 1;
                while (gi < groups_.size() && groups_[gi].name != lg) ++gi;
                if (gi == groups_.size()) {
                    if (gi < kMaxGroups) {
                        groups_.push_back({lg, {}});
                        for (size_t k = 0; k < v.lights.size(); ++k)
                            if (v.lights[k].group == lg) groups_.back().lights.push_back(k);
                    } else {
                        SDL_Log("venue %s: light group %08x left out", v.zone.c_str(), unsigned(lg));
                        gi = 0;
                    }
                }
                for (uint32_t k = 0; k < m.vertexCount; ++k) verts[vBase + m.firstVertex + k].group = float(gi);
            }
            if (m.textured && part.dict >= 0 && size_t(part.dict) < dicts.size()) {
                const auto& d = dicts[size_t(part.dict)];
                if (auto t = d.find(ps2geom::texKey(m.group, m.tex0)); t != d.end()) it.diffuse = t->second;
                if (!it.diffuse) ++stats_.missingTextures;
            }
            readGs<Item, Mode>(m, it);
            // An alpha test everything passes: none (the plain program, which is much cheaper on the Vita's GPU).
            if (it.mode == Mode::Opaque && it.alphaRef > 0) {
                uint8_t low = 255;
                for (uint32_t k = 0; k < m.vertexCount; ++k) low = std::min(low, verts[vBase + m.firstVertex + k].rgba[3]);
                const auto t = lowAlpha.find(it.diffuse.id);
                const float tex = !it.diffuse ? 1.0f : t != lowAlpha.end() ? float(t->second) / 255 : 0.0f;
                (tex * float(low) * 1.9921875f / 255 >= it.alphaRef ? ++noTest : ++tested);
                if (tex * float(low) * 1.9921875f / 255 >= it.alphaRef) it.alphaRef = 0;
            }
            stats_.triangles += it.count / 3;
            ++stats_.meshes;
            if (it.node >= 0 && v.nodes[size_t(it.node)].cls == K("levelobject")) {
                // A level object's geometry is around its node.
                const venue::Node& n = v.nodes[size_t(it.node)];
                auto place = [&n](const float* p, float* out) {
                    const venue::Vec3 w = venue::rotate(n.rot, {p[0], p[1], p[2]});
                    for (size_t k = 0; k < 3; ++k) out[k] = w[k] + n.pos[k];
                };
                for (uint32_t k = 0; k < m.vertexCount; ++k) {
                    float* pos = verts[vBase + m.firstVertex + k].pos;
                    place(pos, pos);
                }
                place(m.centre.data(), it.center.data());
                DynMesh d;
                d.state = it;
                const size_t from = size_t(vBase) + m.firstVertex;
                d.verts.resize(m.vertexCount);
                std::memcpy(d.verts.data(), &verts[from], size_t(m.vertexCount) * sizeof(Vtx));
                d.idx.assign(g.indices.begin() + m.firstIndex, g.indices.begin() + m.firstIndex + m.indexCount);
                it.dynamic = true, it.dynMesh = dyn_.size();
                dyn_.push_back(std::move(d));
            }
            items_.push_back(it);
        }
    }
    SDL_Log("venue %s: %llu solid meshes with an alpha test, %llu that need none", v.zone.c_str(), static_cast<unsigned long long>(tested),
            static_cast<unsigned long long>(noTest));
    for (const venue::Part& part : v.parts) {
        if (!part.geom) continue;
        for (const ps2geom::Sprite& sp : part.geom->sprites) {
            DynMesh d;
            spriteMesh(sp, part.dict >= 0 && size_t(part.dict) < dicts.size() ? &dicts[size_t(part.dict)] : nullptr, d);
            if (auto n = v.nodeIndex.find(sp.mesh.object); n != v.nodeIndex.end()) {
                d.state.node = int(n->second);
                if (const venue::Node& nd = v.nodes[n->second]; nd.cls == K("levelobject")) {
                    const venue::Vec3 w = venue::rotate(nd.rot, {d.centre[0], d.centre[1], d.centre[2]});
                    for (size_t k = 0; k < 3; ++k) d.centre[k] = w[k] + nd.pos[k];
                    for (Vtx& x : d.verts) std::copy(d.centre, d.centre + 3, x.pos);
                }
                const uint32_t lg = v.nodes[n->second].lightGroup;
                for (size_t k = 1; k < groups_.size(); ++k)
                    if (groups_[k].name == lg) for (Vtx& x : d.verts) x.group = float(k);
            }
            sprites_.push_back(std::move(d));
        }
    }
    for (const venue::Part& part : v.parts) {
        if (!part.geom) continue;
        for (const ps2geom::CrowdCard& c : part.geom->crowd) {
            Card k{c, 0, -1};
            if (auto n = v.nodeIndex.find(c.object); n != v.nodeIndex.end()) {
                k.node = int(n->second);
                for (size_t gi = 1; gi < groups_.size(); ++gi)
                    if (groups_[gi].name == v.nodes[n->second].lightGroup) k.group = float(gi);
            }
            cards_.push_back(k);
        }
    }
    if (!cards_.empty()) {
        std::vector<uint16_t> ci;
        for (size_t i = 0; i < cards_.size(); ++i)
            for (int o : {0, 1, 2, 1, 3, 2}) ci.push_back(uint16_t(i * 4 + size_t(o)));
        cardVb_ = dev.createBuffer(gfx::BufferKind::Vertex, cards_.size() * 4 * sizeof(Vtx), nullptr, true);
        cardIb_ = dev.createBuffer(gfx::BufferKind::Index, ci.size() * sizeof(uint16_t), ci.data(), false);
        SDL_Log("venue %s: %llu crowd cards, light group %s", v.zone.c_str(), static_cast<unsigned long long>(cards_.size()),
                qbkey::names().get(cards_[0].group > 0 ? groups_[size_t(cards_[0].group)].name : 0).c_str());
    }
    buildProps();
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
    vb_ = dev.createBuffer(gfx::BufferKind::Vertex, verts.size() * sizeof(DrawVertex), verts.data(), false);
    ib_ = dev.createBuffer(gfx::BufferKind::Index, idx.size() * sizeof(uint16_t), idx.data(), false);
    using ull = unsigned long long;
    SDL_Log("venue %s: %llu meshes, %llu triangles, %llu vertices, %llu textures (%llu meshes miss theirs), %llu meshes without a node, "
            "%llu sprite batches left out, %llu lights, %llu light groups",
            v.zone.c_str(), ull(stats_.meshes), ull(stats_.triangles), ull(verts.size()), ull(stats_.textures),
            ull(stats_.missingTextures), ull(noNode), ull(skipped), ull(v.lights.size()), ull(groups_.size() - 1));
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

void VenueView::readTuning(const Globals& g) {
    tuned_ = true;
    auto structAt = [](const qb::Value* v) { return v && v->type == qb::Type::Struct ? v->st.get() : nullptr; };
    if (const qb::Struct* all = structAt(g.find(K("LightShow_TweakParams")))) {
        const qb::Struct* own = structAt(all->find(v_->zoneKey));
        if (!own) own = structAt(all->find(K("default")));
        auto read = [&](const char* name, float& to) {
            const qb::Value* v = own ? own->find(K(name)) : nullptr;
            if (v && (v->type == qb::Type::Float || v->type == qb::Type::Int)) to = v->number();
        };
        read("LightShow_AmbientDefault", ambientBase_);
        read("LightShow_AmbientLightFactor", ambientFactor_);
        read("LightShow_SectorColorSaturate", saturate_);
    }
    weights_.clear();
    if (const qb::Value* v = g.find(K("lightshow_customweights")); v && v->type == qb::Type::Array && v->arr)
        for (const qb::Value& e : v->arr->values)
            if (const qb::Struct* st = structAt(&e); st && st->items.size() >= 2) weights_.push_back({st->items[0].value.key, st->items[1].value.number()});
    spotlights_.clear();
    if (const qb::Value* v = g.find(K("lightshow_spotlights")); v && v->type == qb::Type::Array && v->arr)
        for (const qb::Value& e : v->arr->values) spotlights_.push_back(e.key);
}

// The PS2's light manager (program 0x1549B8, 0x155310): a group's colour is an ambient part plus the
// average of its brightest directional lights, weighted by their brightness. Colours count to 128 there.
void VenueView::groupColors(const std::vector<venue::LightState>& lights, const venue::LightShow& show, float out[][4]) {
    if (!tuned_ && show.globals()) readTuning(*show.globals());
    for (size_t i = 0; i < kMaxGroups; ++i) out[i][0] = out[i][1] = out[i][2] = out[i][3] = 1;
    for (size_t gi = 1; gi < groups_.size(); ++gi) {
        struct Lit {
            float weight;
            size_t light;
        };
        std::array<Lit, 5> best{};  // the four brightest directional and spot lights
        size_t count = 0, live = 0;
        float ambientWeight = -1;
        const venue::LightState* ambient = nullptr;
        for (const size_t k : groups_[gi].lights) {
            const venue::Light& l = v_->lights[k];
            if (!l.created(show)) continue;
            ++live;
            const venue::LightState& s = lights[k];
            float w = (0.299f * s.color[0] + 0.587f * s.color[1] + 0.114f * s.color[2]) * s.intensity;
            for (const Weight& cw : weights_)
                if (cw.light == l.name) w *= cw.weight;
            if (l.type == venue::LightType::Ambient) {
                if (w > ambientWeight) ambientWeight = w, ambient = &s;
            } else if (l.type == venue::LightType::Directional || l.type == venue::LightType::Spot) {
                size_t at = count;
                while (at > 0 && best[at - 1].weight < w) best[at] = best[at - 1], --at;
                best[at] = {w, k};
                count = std::min<size_t>(count + 1, 4);
            }
        }
        float base[3], sum[3] = {0, 0, 0}, total = 0;
        for (size_t c = 0; c < 3; ++c)
            base[c] = std::clamp(ambientBase_ + (ambient ? std::clamp(ambient->color[c] * ambient->intensity * 128, 0.0f, 128.0f) : 0) * ambientFactor_, 0.0f, 128.0f);
        for (size_t i = 0; i < count; ++i) {
            const venue::Light& l = v_->lights[best[i].light];
            if (best[i].weight <= 0 || l.type == venue::LightType::Spot) continue;
            if (std::find(spotlights_.begin(), spotlights_.end(), l.name) != spotlights_.end()) continue;
            const venue::LightState& s = lights[best[i].light];
            total += best[i].weight;
            for (size_t c = 0; c < 3; ++c) sum[c] += s.color[c] * 128 * s.intensity * best[i].weight;
        }
        float len = 0;
        for (float& c : sum) {
            c = total > 0 ? std::clamp(c / total, 0.0f, 128.0f) : 0;
            len += c * c;
        }
        len = std::sqrt(len);
        for (size_t c = 0; c < 3; ++c)
            out[gi][c] = live ? std::clamp(base[c] + len + (sum[c] - len) * saturate_, 0.0f, 255.0f) / 128 : 0;
        static const bool log = SDL_getenv("GD04_GROUPLOG") != nullptr;
        if (log)
            SDL_Log("group %s: %.2f %.2f %.2f (%llu lights, ambient %s, base %.0f %.0f %.0f, mix %.0f %.0f %.0f, total %.2f)", qbkey::names().get(groups_[gi].name).c_str(), out[gi][0],
                    out[gi][1], out[gi][2], static_cast<unsigned long long>(live), ambient ? "yes" : "no", base[0], base[1], base[2], sum[0], sum[1], sum[2], total);
    }
}

void VenueView::draw(const venue::CamPose& cam, const std::vector<venue::LightState>& lights, const venue::LightShow& show) {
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
    groupColors(lights, show, fu.group);
    frame_ = d.stageUniforms(&fu, sizeof fu);
    // The view's sides: a mesh whose sphere is wholly outside one is skipped.
    auto& planes = planes_;
    for (int p = 0; p < 4; ++p) {
        float len = 0;
        for (int c = 0; c < 4; ++c) {
            planes[p][c] = vp.at(3, c) + (p & 1 ? -1.0f : 1.0f) * vp.at(p >> 1, c);
            if (c < 3) len += planes[p][c] * planes[p][c];
        }
        len = std::sqrt(len);
        for (float& f : planes[p]) f /= len;
    }
    for (Stream* st : {&solidStream_, &blendStream_, &flareStream_}) st->order.clear();
    places_.clear();
    placeProps(cam, show);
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
            if (vis < 0 && !n.created(show)) continue;
            if (it.dynamic) {
                const DynMesh& dm = dyn_[it.dynMesh];
                if (dm.flare) continue;  // a projector's spot: drawProjectors
                gfx::Mat4 moved;
                if (motion_ && motion_(n.name, moved)) {
                    addDyn(it.mode == Mode::Opaque ? solidStream_ : blendStream_, dm, {moved, {1, 1, 1, 1}});
                    continue;
                }
            }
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
    bool solidDone = false;
    for (size_t i = 0; i < seen_.size();) {
        const Item& it = *seen_[i];
        if (!solidDone && it.mode != Mode::Opaque) flush(solidStream_, cam), drawCrowd(cam), solidDone = true;
        uint32_t count = it.count;
        // Neighbours in the index buffer with the same state go in the same draw.
        for (++i; i < seen_.size() && seen_[i]->first == it.first + count && seen_[i]->sameState(it); ++i) count += seen_[i]->count;
        drawItem(it, vb_, size_t(it.vertexBase) * sizeof(DrawVertex), ib_, int(it.first), int(count));
    }
    if (!solidDone) flush(solidStream_, cam), drawCrowd(cam);
    flush(blendStream_, cam);
}

void VenueView::drawItem(const Item& it, gfx::BufferId vb, size_t vertexOffset, gfx::BufferId ib, int first, int count) {
    const bool cut = it.alphaRef > 0 || it.fixAlpha >= 0 || it.mode == Mode::Brighten;
    gfx::DrawCall c;
    c.program = !cut ? program_ : it.mode == Mode::Opaque ? cutProgram_ : softProgram_;
    c.layout = &layout();
    c.vertices = vb, c.vertexOffset = vertexOffset;
    c.indices = ib, c.first = first, c.count = count;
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
    case Mode::Scale: s.src = gfx::BlendFactor::Zero, s.dst = gfx::BlendFactor::SrcAlpha; break;
    case Mode::Brighten: s.src = gfx::BlendFactor::DstColor, s.dst = gfx::BlendFactor::One; break;
    }
    const MatUniforms mu{{it.alphaRef, it.fixAlpha, it.mode == Mode::Brighten ? 1.0f : 0.0f, 0}};
    c.uniforms[0] = frame_;
    if (cut) c.uniforms[1] = {&mu, sizeof mu, 0};
    dev_->draw(c);
    ++stats_.drawsLastFrame;
}

// A sprite as a mesh of one quad; its corners are placed when drawn.
void VenueView::spriteMesh(const ps2geom::Sprite& sp, const std::unordered_map<uint64_t, gfx::TextureId>* textures, DynMesh& d) {
    readGs<Item, Mode>(sp.mesh, d.state);
    if (textures && sp.mesh.textured)
        if (auto t = textures->find(ps2geom::texKey(sp.mesh.group, sp.mesh.tex0)); t != textures->end()) d.state.diffuse = t->second;
    d.sprite = true;
    for (size_t k = 0; k < 3; ++k) d.centre[k] = sp.centre[k];
    d.half[0] = sp.half[0], d.half[1] = sp.half[1];
    for (size_t k = 0; k < 4; ++k)
        d.verts.push_back({{sp.centre[0], sp.centre[1], sp.centre[2]}, 0, {sp.uv[k][0], sp.uv[k][1]},
                           {sp.rgba[k][0], sp.rgba[k][1], sp.rgba[k][2], sp.rgba[k][3]}});
    d.idx = {0, 1, 2, 1, 3, 2};
}

// The zone's placed models (game objects with a Model): the light housings.
void VenueView::buildProps() {
    std::unordered_map<uint32_t, std::pair<size_t, size_t>> built;  // .mdl -> its range of propMeshes_
    size_t missing = 0;
    for (size_t i = 0; i < v_->nodes.size(); ++i) {
        const venue::Node& n = v_->nodes[i];
        const qb::Value* mv = n.cls == K("gameobject") && n.st ? n.st->find(K("Model")) : nullptr;
        if (!mv || mv->type != qb::Type::String || mv->str == "none") continue;
        const std::string path = "models\\" + mv->str;
        const uint32_t key = qbkey::key(path);
        const venue::Model* model = nullptr;
        for (const venue::Model& m : v_->models)
            if (m.pakName == key) model = &m;
        if (!model) {
            if (path.find(".skin") == std::string::npos) {  // the .skin ones are the crowd's
                SDL_Log("venue model %s: not found", path.c_str());
                ++missing;
            }
            continue;
        }
        auto [at, fresh] = built.try_emplace(key, propMeshes_.size(), 0);
        if (fresh) {
            const auto dict = stex_.find(model->stex);
            const auto* tex = dict == stex_.end() ? nullptr : &dict->second;
            const ps2geom::Geom& g = *model->geom;
            for (const ps2geom::Mesh& m : g.meshes) {
                DynMesh d;
                readGs<Item, Mode>(m, d.state);
                if (tex && m.textured)
                    if (auto t = tex->find(ps2geom::texKey(m.group, m.tex0)); t != tex->end()) d.state.diffuse = t->second;
                if (m.textured && !d.state.diffuse) ++stats_.missingTextures;
                d.flare = (m.flags & 0x80000) != 0;  // FlareMaterial: coloured by the light (I: the flag)
                for (uint32_t k = 0; k < m.vertexCount; ++k) {
                    const ps2geom::Vertex& a = g.vertices[m.firstVertex + k];
                    d.verts.push_back({{a.pos[0], a.pos[1], a.pos[2]}, 0, {a.uv[0], a.uv[1]}, {a.rgba[0], a.rgba[1], a.rgba[2], a.rgba[3]}});
                }
                d.idx.assign(g.indices.begin() + m.firstIndex, g.indices.begin() + m.firstIndex + m.indexCount);
                propMeshes_.push_back(std::move(d));
            }
            for (const ps2geom::Sprite& sp : g.sprites) {
                DynMesh d;
                spriteMesh(sp, tex, d);
                d.flare = (sp.mesh.flags & 0x80000) != 0;
                propMeshes_.push_back(std::move(d));
            }
            at->second.second = propMeshes_.size() - at->second.first;
        }
        Prop p;
        p.node = int(i), p.first = at->second.first, p.count = at->second.second;
        for (size_t k = p.first; k < p.first + p.count; ++k)
            for (const Vtx& x : propMeshes_[k].verts) {
                const DynMesh& d = propMeshes_[k];
                const float e = d.sprite ? std::max(d.half[0], d.half[1]) * 1.5f : 0;
                p.radius = std::max(p.radius, std::sqrt(x.pos[0] * x.pos[0] + x.pos[1] * x.pos[1] + x.pos[2] * x.pos[2]) + e);
            }
        for (const qb::Item& it : n.st->items)
            p.fixedPos = p.fixedPos || (it.name == 0 && it.value.key == K("IgnoreSnapshotPositions"));
        if (p.count) props_.push_back(p);
    }
    stats_.housings = props_.size();
    SDL_Log("venue %s: %llu placed models (%llu without theirs), %llu sprites, %llu moving meshes", v_->zone.c_str(),
            static_cast<unsigned long long>(props_.size()), static_cast<unsigned long long>(missing),
            static_cast<unsigned long long>(sprites_.size()), static_cast<unsigned long long>(dyn_.size()));
}

void VenueView::addDyn(Stream& s, const DynMesh& m, const Place& p) {
    s.order.emplace_back(&m, places_.size());
    places_.push_back(p);
}

// Where the housings and sprites are this frame and what colour their flares have.
void VenueView::placeProps(const venue::CamPose&, const venue::LightShow& show) {
    const double ms = seconds_ * 1000.0;
    if (!projectorsMapped_ && show.globals()) {
        projectorsMapped_ = true;
        const qb::Value* map = show.globals()->find(K("Lightshow_ProjectorTargetNames"));
        if (map && map->type == qb::Type::Struct && map->st)
            for (const qb::Item& it : map->st->items) {
                Projector pj;
                pj.housing = it.name;
                auto n = v_->nodeIndex.find(it.value.key);
                if (n == v_->nodeIndex.end()) continue;
                pj.node = int(n->second);
                for (size_t k = 0; k < dyn_.size(); ++k)
                    if (dyn_[k].state.node == pj.node) pj.meshes.push_back(k), dyn_[k].flare = true;
                if (!pj.meshes.empty()) projectors_.push_back(std::move(pj));
            }
        if (!projectors_.empty()) SDL_Log("venue %s: %llu projector spots", v_->zone.c_str(), static_cast<unsigned long long>(projectors_.size()));
    }
    auto shown = [&](const venue::Node& n) {
        const int vis = visible_ ? visible_(n.name) : -1;
        return vis < 0 ? n.created(show) : vis > 0;
    };
    auto inView = [&](const float* c, float r) {
        for (const auto& p : planes_)
            if (p[0] * c[0] + p[1] * c[1] + p[2] * c[2] + p[3] < -r) return false;
        return true;
    };
    for (const Prop& p : props_) {
        const venue::Node& n = v_->nodes[size_t(p.node)];
        if (!shown(n)) continue;
        venue::HousingState h;
        const bool lit = show.housing(n.name, ms, h);
        if (!lit || p.fixedPos) h.pos = n.pos, h.rot = n.rot;
        if (!inView(h.pos.data(), p.radius)) continue;
        Place at;
        const venue::Vec3 ax[3] = {venue::rotate(h.rot, {1, 0, 0}), venue::rotate(h.rot, {0, 1, 0}), venue::rotate(h.rot, {0, 0, 1})};
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r) at.m.at(r, c) = ax[c][size_t(r)];
        for (int r = 0; r < 3; ++r) at.m.at(r, 3) = h.pos[size_t(r)];
        if (gfx::Mat4 moved; (!lit || p.fixedPos) && motion_ && motion_(n.name, moved)) at.m = moved * at.m;
        // The flares: the beam's colour less saturated (lightvolume_flaresaturate), fading in between
        // the densities lightvolume_flarecutoff_low and _high (program 0x1F5590).
        float flare[4] = {1, 1, 1, 1};
        if (lit) {
            float len = 0;
            for (float c : h.volumeColor) len += c * c;
            len = std::sqrt(len);
            for (size_t k = 0; k < 3; ++k) flare[k] = std::max(0.0f, len + (h.volumeColor[k] - len) * 0.6f);
            flare[3] = std::clamp((h.density - 0.2f) / 0.15f, 0.0f, 1.0f);
        }
        for (size_t k = p.first; k < p.first + p.count; ++k) {
            const DynMesh& d = propMeshes_[k];
            if (d.flare) {
                if (flare[3] <= 0) continue;
                for (size_t c = 0; c < 4; ++c) at.tint[c] = flare[c];
                addDyn(flareStream_, d, at);
            } else {
                for (float& c : at.tint) c = 1;
                addDyn(d.state.mode == Mode::Opaque ? solidStream_ : blendStream_, d, at);
            }
        }
    }
    for (const DynMesh& d : sprites_) {
        if (d.state.node >= 0 && !shown(v_->nodes[size_t(d.state.node)])) continue;
        if (!inView(d.centre, std::max(d.half[0], d.half[1]) * 1.5f)) continue;
        addDyn(flareStream_, d, {gfx::Mat4{}, {1, 1, 1, 1}});
    }
    // The spots on the stage: where the housing's beam meets the spot's height, in its projector
    // colour (program 0x1F4528).
    for (const Projector& pj : projectors_) {
        const venue::Node& n = v_->nodes[size_t(pj.node)];
        venue::HousingState h;
        if (!shown(n) || !show.housing(pj.housing, ms, h)) continue;
        const venue::Vec3 dir = venue::rotate(h.rot, {0, 0, 1});
        if (std::fabs(dir[1]) < 1e-4f || h.projectorColor[0] + h.projectorColor[1] + h.projectorColor[2] < 0.012f) continue;
        const float t = (h.pos[1] - n.pos[1]) / dir[1];
        Place at;
        at.m = gfx::Mat4::translation(h.pos[0] - dir[0] * t - n.pos[0], 0, h.pos[2] - dir[2] * t - n.pos[2]);
        for (size_t k = 0; k < 3; ++k) at.tint[k] = h.projectorColor[k];
        at.tint[3] = 1;
        for (size_t k : pj.meshes) addDyn(blendStream_, dyn_[k], at);
    }
}

// Places a stream's meshes in the world and draws them, those of one state together.
void VenueView::flush(Stream& s, const venue::CamPose& cam) {
    if (s.order.empty()) return;
    std::stable_sort(s.order.begin(), s.order.end(), [](const auto& a, const auto& b) { return a.first->state.stateKey() < b.first->state.stateKey(); });
    const venue::Vec3 right = venue::rotate(cam.rot, {-1, 0, 0}), up = venue::rotate(cam.rot, {0, 1, 0});
    s.verts.clear(), s.idx.clear(), s.runs.clear();
    for (const auto& [mesh, place] : s.order) {
        const Place& p = places_[place];
        if (s.runs.empty() || !s.runs.back().state->sameState(mesh->state) || s.verts.size() - s.runs.back().vertex + mesh->verts.size() > 0xFFFF)
            s.runs.push_back({&mesh->state, s.verts.size(), s.idx.size(), 0});
        Stream::Run& run = s.runs.back();
        const uint16_t base = uint16_t(s.verts.size() - run.vertex);
        const float* m = p.m.m;
        const bool tinted = p.tint[0] != 1 || p.tint[1] != 1 || p.tint[2] != 1 || p.tint[3] != 1;
        for (size_t i = 0; i < mesh->verts.size(); ++i) {
            Vtx v = mesh->verts[i];
            const float x = v.pos[0], y = v.pos[1], z = v.pos[2];
            for (size_t k = 0; k < 3; ++k) v.pos[k] = m[k] * x + m[4 + k] * y + m[8 + k] * z + m[12 + k];
            if (mesh->sprite) {
                const float a = (i < 2 ? -1 : 1) * mesh->half[0], b = (i & 1 ? 1 : -1) * mesh->half[1];
                for (size_t k = 0; k < 3; ++k) v.pos[k] += right[k] * a + up[k] * b;
            }
            if (tinted)
                for (size_t k = 0; k < 4; ++k) v.rgba[k] = uint8_t(std::min(255.0f, float(v.rgba[k]) * p.tint[k]));
            s.verts.push_back(v);
        }
        for (uint16_t i : mesh->idx) s.idx.push_back(uint16_t(base + i));
        run.count += mesh->idx.size();
    }
    const size_t vBytes = s.verts.size() * sizeof(Vtx), iBytes = s.idx.size() * sizeof(uint16_t);
    if (!s.vb) s.vb = dev_->createBuffer(gfx::BufferKind::Vertex, std::max<size_t>(vBytes * 2, 4096), nullptr, true);
    if (!s.ib) s.ib = dev_->createBuffer(gfx::BufferKind::Index, std::max<size_t>(iBytes * 2, 4096), nullptr, true);
    dev_->updateBuffer(s.vb, 0, s.verts.data(), vBytes);
    dev_->updateBuffer(s.ib, 0, s.idx.data(), iBytes);
    for (const Stream::Run& r : s.runs) drawItem(*r.state, s.vb, r.vertex * sizeof(Vtx), s.ib, int(r.index), int(r.count));
    s.order.clear();
}
