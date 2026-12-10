// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-10: the PS2's characters, with
// their materials' GS state and the PS2's character lighting. No shadows.
#include "render/band_view.h"

#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

#include "data/qbkey.h"
#include "render/camera.h"
#include "render/rmath.h"
#include "render/venue_view.h"
#include "render/worker_pool.h"
#include "script/globals.h"

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace {

// What one character's vertices are skinned with. The vectors hold four floats.
struct SkinJob {
    const float* bones;       // 16 a bone: the matrix's columns, so a point is x * c0 + y * c1 + z * c2 + c3
    float ambient[4];         // x 128, alpha too
    float dirs[3][4];         // x, y, z of the lights' directions
    float colours[4][4];      // the lights' colours x 128 (alpha 0); black: no light
};

constexpr float kReach = 2.5f;  // metres

// The vertices a processor core skins at a time, and the fewest of a draw shared between cores
// (the crowd's dancers have 601 each: waking the others would cost what it saves).
constexpr size_t kSkinChunk = 512, kSkinShared = 2048;

constexpr uint32_t K(const char* s) { return qbkey::key(s); }

struct Vtx {
    float pos[3];
    float uv[2];
    uint8_t rgba[4];
};

const gfx::VertexLayout& layout() {
    static const gfx::VertexLayout l = [] {
        gfx::VertexLayout v;
        v.stride = sizeof(Vtx);
        v.attribs[0] = {gfx::kAttribPos, 3, gfx::AttribType::Float, offsetof(Vtx, pos)};
        v.attribs[1] = {gfx::kAttribUv, 2, gfx::AttribType::Float, offsetof(Vtx, uv)};
        v.attribs[2] = {gfx::kAttribColor, 4, gfx::AttribType::UNorm8, offsetof(Vtx, rgba)};
        return v;
    }();
    return l;
}

const char* kVertex = R"(
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUv;
layout(std140) uniform GdBandFrame {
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
layout(std140) uniform GdBandMat {
    vec4 uMat;  // x: alpha reference, y: fixed alpha (< 0: the source's)
};
uniform sampler2D sDiffuse;
out vec4 fragColor;
void main() {
    vec4 c = texture(sDiffuse, vUv) * vColor;
    if (c.a < uMat.x) discard;
    if (uMat.y >= 0.0) c.a = uMat.y;
    fragColor = c;
}
)";

gfx::ProgramDesc cutDesc() {
    gfx::ProgramDesc d = BandView::programDesc();
    d.name = "band_cut";
    d.fragment = kCutFragment;
    d.uniformBlocks = {"GdBandFrame", "GdBandMat"};
    return d;
}

const qb::Struct* structAt(const qb::Value* v) { return v && v->type == qb::Type::Struct ? v->st.get() : nullptr; }

// Skins and lights vertices: their position by up to three bones; the ambient colour plus each
// light's by N.L. All in NEON registers on the Vita: moving a float between NEON, VFP and the
// ARM registers stalls for tens of cycles, and this is the frame's largest cost.
template <class Src>
void skin(const SkinJob& job, const Src* src, size_t count, Vtx* out) {
#if defined(__ARM_NEON)
    const float32x4_t ambient = vld1q_f32(job.ambient), zero = vdupq_n_f32(0);
    const float32x4_t dx = vld1q_f32(job.dirs[0]), dy = vld1q_f32(job.dirs[1]), dz = vld1q_f32(job.dirs[2]);
    const float32x4_t l0 = vld1q_f32(job.colours[0]), l1 = vld1q_f32(job.colours[1]), l2 = vld1q_f32(job.colours[2]), l3 = vld1q_f32(job.colours[3]);
    for (size_t i = 0; i < count; ++i) {
        const Src& s = src[i];
        __builtin_prefetch(&s + 4);
        const float* b0 = job.bones + size_t(s.bones[0]) * 16;
        float32x4_t c0 = vld1q_f32(b0), c1 = vld1q_f32(b0 + 4), c2 = vld1q_f32(b0 + 8), c3 = vld1q_f32(b0 + 12);
        if (s.count > 1) {
            const float32x4_t w = vld1q_f32(s.weights);
            const float32x2_t wl = vget_low_f32(w), wh = vget_high_f32(w);
            const float* b1 = job.bones + size_t(s.bones[1]) * 16;
            c0 = vmlaq_lane_f32(vmulq_lane_f32(c0, wl, 0), vld1q_f32(b1), wl, 1);
            c1 = vmlaq_lane_f32(vmulq_lane_f32(c1, wl, 0), vld1q_f32(b1 + 4), wl, 1);
            c2 = vmlaq_lane_f32(vmulq_lane_f32(c2, wl, 0), vld1q_f32(b1 + 8), wl, 1);
            c3 = vmlaq_lane_f32(vmulq_lane_f32(c3, wl, 0), vld1q_f32(b1 + 12), wl, 1);
            if (s.count > 2) {
                const float* b2 = job.bones + size_t(s.bones[2]) * 16;
                c0 = vmlaq_lane_f32(c0, vld1q_f32(b2), wh, 0);
                c1 = vmlaq_lane_f32(c1, vld1q_f32(b2 + 4), wh, 0);
                c2 = vmlaq_lane_f32(c2, vld1q_f32(b2 + 8), wh, 0);
                c3 = vmlaq_lane_f32(c3, vld1q_f32(b2 + 12), wh, 0);
            }
        }
        const float32x4_t a = vld1q_f32(s.pos), b = vld1q_f32(s.nrm + 1);  // px py pz nx; ny nz u v
        const float32x2_t pl = vget_low_f32(a), ph = vget_high_f32(a), nl = vget_low_f32(b), uv = vget_high_f32(b);
        const float32x4_t pos = vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(c3, c0, pl, 0), c1, pl, 1), c2, ph, 0);
        const float32x4_t n = vmlaq_lane_f32(vmlaq_lane_f32(vmulq_lane_f32(c0, ph, 1), c1, nl, 0), c2, nl, 1);
        const float32x2_t n0 = vget_low_f32(n), n1 = vget_high_f32(n);
        const float32x4_t ndl = vmaxq_f32(vmlaq_lane_f32(vmlaq_lane_f32(vmulq_lane_f32(dx, n0, 0), dy, n0, 1), dz, n1, 0), zero);
        const float32x2_t e = vget_low_f32(ndl), f = vget_high_f32(ndl);
        const float32x4_t colour = vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(ambient, l0, e, 0), l1, e, 1), l2, f, 0), l3, f, 1);
        const uint16x4_t wide = vqmovn_u32(vcvtq_u32_f32(colour));
        Vtx& o = out[i];
        vst1q_f32(o.pos, pos);  // and uv[0], written next
        vst1_f32(o.uv, uv);
        vst1_lane_u32(reinterpret_cast<uint32_t*>(o.rgba), vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(wide, wide))), 0);
    }
#else
    for (size_t i = 0; i < count; ++i) {
        const Src& s = src[i];
        float c[16];
        for (int k = 0; k < 16; ++k) {
            c[k] = job.bones[size_t(s.bones[0]) * 16 + size_t(k)] * (s.count > 1 ? s.weights[0] : 1.0f);
            for (int j = 1; j < s.count; ++j) c[k] += job.bones[size_t(s.bones[j]) * 16 + size_t(k)] * s.weights[j];
        }
        Vtx& o = out[i];
        float n[3], colour[4] = {job.ambient[0], job.ambient[1], job.ambient[2], job.ambient[3]};
        for (int r = 0; r < 3; ++r) {
            o.pos[r] = c[r] * s.pos[0] + c[4 + r] * s.pos[1] + c[8 + r] * s.pos[2] + c[12 + r];
            n[r] = c[r] * s.nrm[0] + c[4 + r] * s.nrm[1] + c[8 + r] * s.nrm[2];
        }
        for (int k = 0; k < 4; ++k) {
            const float ndl = std::max(0.0f, n[0] * job.dirs[0][k] + n[1] * job.dirs[1][k] + n[2] * job.dirs[2][k]);
            for (int r = 0; r < 3; ++r) colour[r] += job.colours[k][r] * ndl;
        }
        o.uv[0] = s.uv[0], o.uv[1] = s.uv[1];
        for (int r = 0; r < 4; ++r) o.rgba[r] = uint8_t(std::clamp(colour[r], 0.0f, 255.0f));
    }
#endif
}

}  // namespace

BandView::~BandView() { shutdown(); }

gfx::ProgramDesc BandView::programDesc() {
    gfx::ProgramDesc d;
    d.name = "band";
    d.vertex = kVertex;
    d.fragment = kFragment;
    d.uniformBlocks = {"GdBandFrame"};
    d.samplers = {"sDiffuse"};
    return d;
}

void BandView::shutdown() {
    if (!dev_) return;
    for (size_t i = 0; i < members_.size(); ++i) remove(int(i));
    members_.clear();
    if (program_) dev_->destroyProgram(program_);
    if (cutProgram_) dev_->destroyProgram(cutProgram_);
    if (white_) dev_->destroyTexture(white_);
    program_ = cutProgram_ = {};
    white_ = {};
    dev_ = nullptr;
}

void BandView::remove(int member) {
    if (!dev_ || member < 0 || size_t(member) >= members_.size()) return;
    Member& m = members_[size_t(member)];
    if (m.vb) dev_->destroyBuffer(m.vb);
    if (m.ib) dev_->destroyBuffer(m.ib);
    for (gfx::TextureId t : m.textures) dev_->destroyTexture(t);
    m = Member{};
}

bool BandView::ready(gfx::RenderDevice& dev, std::string& error) {
    if (dev_ && dev_ != &dev) {
        error = "band view: another device";
        return false;
    }
    dev_ = &dev;
    if (!program_ && !(program_ = dev.createProgram(programDesc(), error))) return false;
    if (!cutProgram_ && !(cutProgram_ = dev.createProgram(cutDesc(), error))) return false;
    if (!white_) {
        const uint8_t px[4] = {255, 255, 255, 255};
        const gfx::TexLevel lv{px, 4};
        white_ = dev.createTexture({1, 1, 1, gfx::TexFormat::RGBA8, gfx::TexKind::Tex2D}, &lv, error);
    }
    return true;
}

bool BandView::prepare(gfx::RenderDevice& dev, const band::Model& model, std::unordered_map<uint32_t, gfx::TextureId>& made, double budgetMs) {
    const uint64_t t0 = SDL_GetTicksNS();
    std::string error;
    if (!ready(dev, error)) return true;  // add() reports it
    for (const auto& [key, t] : model.textures) {
        if (made.count(key)) continue;
        std::string err;
        auto levels = t.texLevels();
        made[key] = dev.createTexture(t.desc(), levels.data(), err);  // a failed one stays 0: add() skips it
        if (double(SDL_GetTicksNS() - t0) / 1e6 >= budgetMs) return false;
    }
    return true;
}

int BandView::add(gfx::RenderDevice& dev, const band::Model& model, std::string& error,
                  const std::unordered_map<uint32_t, gfx::TextureId>* made) {
    if (!ready(dev, error)) return -1;
    Member mem;
    std::unordered_map<uint32_t, gfx::TextureId> tex;
    for (const auto& [key, t] : model.textures) {
        gfx::TextureId id;
        if (const auto m = made ? made->find(key) : std::unordered_map<uint32_t, gfx::TextureId>::const_iterator{}; made && m != made->end()) {
            id = m->second;
        } else {
            std::string err;
            auto levels = t.texLevels();
            id = dev.createTexture(t.desc(), levels.data(), err);
        }
        if (!id) continue;
        tex.emplace(key, id);
        mem.textures.push_back(id);
    }
    stats_.textures += tex.size();

    // The meshes of one state are drawn as one (16-bit indices).
    struct Piece {
        Mesh state;
        const scene::Mesh* mesh;
    };
    std::vector<Piece> pieces;
    for (const band::Part& part : model.parts)
        for (const scene::Mesh& m : part.scene.meshes) {
            if (m.positions.empty() || m.indices.empty()) continue;
            Piece p{{}, &m};
            for (const scene::Material& mat : part.scene.materials) {
                if (mat.key != m.material) continue;
                if (!mat.textures.empty()) {
                    if (auto t = tex.find(mat.textures[0]); t != tex.end()) p.state.diffuse = t->second;
                    else ++stats_.missingTextures;
                }
                p.state.mode = mat.d8 == 0 ? Mode::Opaque : mat.d8 == 1 ? Mode::Add : Mode::Blend;
                p.state.clamp = mat.cc != 0;
                p.state.alphaRef = mat.e8 ? (float(mat.e8) - 0.5f) / 128.0f : 0;
                p.state.fixAlpha = p.state.mode == Mode::Opaque ? -1 : mat.d4;
                break;
            }
            pieces.push_back(p);
        }
    std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return (a.state.mode != Mode::Opaque) < (b.state.mode != Mode::Opaque); });
    std::vector<bool> taken(pieces.size());
    std::vector<uint16_t> idx;
    // The vertex the indices count from: one for every mesh, as far as 16 bits reach. On the Vita a draw
    // with another buffer offset than the last's costs a new vertex program, and 64 KB is its limit.
    size_t window = 0;
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (taken[i]) continue;
        Mesh out = pieces[i].state;
        if (mem.src.size() - window + pieces[i].mesh->positions.size() > 0xFFFF) window = mem.src.size();
        out.firstVertex = uint32_t(window);
        out.firstIndex = uint32_t(idx.size());
        for (size_t j = i; j < pieces.size(); ++j) {
            const scene::Mesh& m = *pieces[j].mesh;
            if (taken[j] || !pieces[j].state.sameState(out)) {
                if (out.mode != Mode::Opaque && !taken[j]) break;  // the blended ones keep their order
                continue;
            }
            const size_t base = mem.src.size() - out.firstVertex;
            if (base + m.positions.size() > 0xFFFF) continue;
            taken[j] = true;
            for (size_t k = 0; k < m.positions.size(); ++k) {
                SrcVertex v{};
                for (size_t c = 0; c < 3; ++c) v.pos[c] = m.positions[k][c], v.nrm[c] = m.normals[k][c];
                v.uv[0] = m.texcoords[0][k][0], v.uv[1] = m.texcoords[0][k][1];
                for (size_t c = 0; c < 3; ++c)
                    if (m.blendWeights[k][c] > 0) {
                        v.bones[v.count] = m.blendIndices[k][c];
                        v.weights[v.count++] = m.blendWeights[k][c];
                    }
                if (!v.count) v.count = 2;  // no bones: two of weight 0
                for (int c = 0; c < v.count; ++c) mem.maxBone = std::max(mem.maxBone, v.bones[c]);
                mem.src.push_back(v);
            }
            for (const auto& t : m.triangles())
                for (uint32_t c : t) idx.push_back(uint16_t(base + c));
        }
        out.indexCount = uint32_t(idx.size()) - out.firstIndex;
        if (!out.indexCount) continue;
        stats_.triangles += out.indexCount / 3;
        ++stats_.meshes;
        mem.meshes.push_back(out);
    }
    if (mem.src.empty() || idx.empty()) {
        for (gfx::TextureId t : mem.textures) dev.destroyTexture(t);
        error = "band view: no geometry";
        return -1;
    }
    stats_.vertices += mem.src.size();
    mem.vb = dev.createBuffer(gfx::BufferKind::Vertex, mem.src.size() * sizeof(Vtx), nullptr, true);
    mem.ib = dev.createBuffer(gfx::BufferKind::Index, idx.size() * sizeof(uint16_t), idx.data(), false);
    members_.push_back(std::move(mem));
    return int(members_.size() - 1);
}

void BandView::readTuning(const Globals& g, uint32_t zone) {
    tunedZone_ = zone, tunedFrom_ = &g;
    if (const qb::Struct* all = structAt(g.find(K("LightShow_TweakParams")))) {
        const qb::Struct* own = structAt(all->find(zone));
        if (!own) own = structAt(all->find(K("default")));
        auto read = [&](const char* name, float& to) {
            const qb::Value* v = own ? own->find(K(name)) : nullptr;
            if (v && (v->type == qb::Type::Float || v->type == qb::Type::Int)) to = v->number();
        };
        read("LightShow_AmbientDefault", ambientBase_);
        read("LightShow_AmbientLightFactor", ambientFactor_);
        read("LightShow_CharacterAmbientWeight", ambientWeight_);
        const qb::Value* w = own ? own->find(K("LightShow_CharacterLightWeights")) : nullptr;
        if (w && w->type == qb::Type::Array && w->arr)
            for (size_t i = 0; i < 4 && i < w->arr->values.size(); ++i) lightWeight_[i] = w->arr->values[i].number();
    }
    customWeights_.clear();
    if (const qb::Value* v = g.find(K("lightshow_customweights")); v && v->type == qb::Type::Array && v->arr)
        for (const qb::Value& e : v->arr->values)
            if (const qb::Struct* st = structAt(&e); st && st->items.size() >= 2)
                customWeights_.emplace_back(st->items[0].value.key, st->items[1].value.number());
}

// The PS2's light manager (program 0x1549B8, 0x155310): a group's ambient colour times
// LightShow_CharacterAmbientWeight, and its four brightest Dir and Spot lights, each with its
// direction, times LightShow_CharacterLightWeights by rank.
void BandView::lightsOf(const std::vector<uint32_t>& groups, const venue::Venue& v, const std::vector<venue::LightState>& lights,
                        const venue::LightShow& show, const float* viewDir, Lit& out) {
    const Globals* g = show.globals();
    if (g && (tunedFrom_ != g || tunedZone_ != v.zoneKey)) readTuning(*g, v.zoneKey);
    out = Lit{};
    struct Ranked {
        float weight;
        size_t light;
    };
    Ranked best[5];
    size_t count = 0, members = 0;
    float ambientRank = -1;
    const venue::LightState* ambient = nullptr;
    for (size_t k = 0; k < v.lights.size() && k < lights.size(); ++k) {
        const venue::Light& l = v.lights[k];
        if (std::find(groups.begin(), groups.end(), l.group ? l.group : K("none")) == groups.end()) continue;
        ++members;
        if (!l.createdAtStart && !(l.createdOn && show.flag(l.createdOn))) continue;
        const venue::LightState& s = lights[k];
        float w = (0.299f * s.color[0] + 0.587f * s.color[1] + 0.114f * s.color[2]) * s.intensity;
        for (const auto& [name, scale] : customWeights_)
            if (name == l.name) w *= scale;
        if (l.type == venue::LightType::Ambient) {
            if (w > ambientRank) ambientRank = w, ambient = &s;
        } else if (l.type == venue::LightType::Directional || l.type == venue::LightType::Spot) {
            size_t at = count;
            while (at > 0 && best[at - 1].weight < w) best[at] = best[at - 1], --at;
            best[at] = {w, k};
            count = std::min<size_t>(count + 1, 4);
        }
    }
    if (!members) {  // no venue (the menus' characters): a light from the camera [I]
        for (float& c : out.ambient) c = 0.55f;
        out.count = 1;
        for (int c = 0; c < 3; ++c) out.l[0].dir[c] = -viewDir[c], out.l[0].color[c] = 0.6f;
        out.l[0].dir[1] += 0.5f;
        const gfx::Vec3 n = gfx::normalize(gfx::Vec3{out.l[0].dir[0], out.l[0].dir[1], out.l[0].dir[2]});
        out.l[0].dir[0] = n.x, out.l[0].dir[1] = n.y, out.l[0].dir[2] = n.z;
        return;
    }
    for (size_t c = 0; c < 3; ++c) {
        const float a = ambient ? std::clamp(ambient->color[c] * ambient->intensity * 128, 0.0f, 128.0f) : 0;
        out.ambient[c] = std::clamp(ambientBase_ + a * ambientFactor_, 0.0f, 128.0f) / 128 * ambientWeight_;
    }
    for (size_t i = 0; i < count; ++i) {
        if (best[i].weight <= 0) break;
        const venue::Light& l = v.lights[best[i].light];
        const venue::LightState& s = lights[best[i].light];
        auto& to = out.l[out.count++];
        for (size_t c = 0; c < 3; ++c) {
            to.dir[c] = -l.dir[c];
            to.color[c] = std::clamp(s.color[c] * s.intensity * lightWeight_[i], 0.0f, 255.0f / 128);
        }
    }
}

void BandView::draw(const venue::CamPose& cam, const std::vector<Instance>& instances, const venue::Venue& v,
                    const std::vector<venue::LightState>& lights, const venue::LightShow& show) {
    stats_.drawsLastFrame = 0;
    if (!dev_ || !program_) return;
    // GD04_PERF: where the time of this view's draws goes, each 300 of them.
    static const bool perf = SDL_getenv("GD04_PERF") != nullptr;
    uint64_t mark = perf ? SDL_GetTicksNS() : 0;
    auto lap = [&](int part) {
        if (!perf) return;
        const uint64_t now = SDL_GetTicksNS();
        lapNs_[part] += now - mark;
        mark = now;
    };
    if (shadowPass_) {  // no shadows: nothing was skinned for draw to reuse
        stale_ = true;
        return;
    }
    const bool reuse = reuseSkin_ && !stale_;
    stale_ = false;
    gfx::RenderDevice& d = *dev_;
    const venue::Vec3 fwd = venue::rotate(cam.rot, {0, 0, 1});
    const venue::Vec3 up = venue::rotate(cam.rot, {0, 1, 0});
    const venue::Vec3 right = venue::rotate(cam.rot, {-1, 0, 0});
    gfx::Mat4 view;
    const venue::Vec3 rows[3] = {right, up, {-fwd[0], -fwd[1], -fwd[2]}};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) view.at(r, c) = rows[r][size_t(c)];
        view.at(r, 3) = -(rows[r][0] * cam.pos[0] + rows[r][1] * cam.pos[1] + rows[r][2] * cam.pos[2]);
    }
    const float hfov = cam.fov * 3.14159265f / 180.0f;
    const float yfov = 2.0f * std::atan(std::tan(hfov * 0.5f) / aspect_);
    gfx::Mat4 proj = gfx::Mat4::perspective(yfov, aspect_, 0.05f, 4000.0f, d.info().clipDepthZeroToOne);
    if (flipY_) proj.at(1, 1) = -proj.at(1, 1);
    proj.at(0, 2) -= VenueView::lensShiftX;
    const gfx::Mat4 vp = proj * view;
    const gfx::UniformData frame = d.stageUniforms(vp.m, sizeof(float) * 16);

    // First every instance in view: its bones and lights, and where its vertices go.
    struct Visible {
        Member* member;
        SkinJob job;
        size_t vertices;  // where its own start in scratch_
    };
    std::vector<Visible> visible;
    visible.reserve(instances.size());
    size_t boneCount = 0, vertexCount = 0;
    for (const Instance& in : instances)
        if (in.skin) boneCount += in.skin->size();
    bones_.resize(boneCount * 16);
    boneCount = 0;
    for (const Instance& in : instances) {
        if (in.member < 0 || size_t(in.member) >= members_.size() || !in.skin) continue;
        Member& m = members_[size_t(in.member)];
        if (m.src.empty() || m.maxBone >= in.skin->size()) continue;
        const std::vector<bandanim::Mat34>& sk = *in.skin;
        // The bones' matrices by columns, so a point is x * c0 + y * c1 + z * c2 + c3.
        float* const bones = bones_.data() + boneCount * 16;
        for (size_t b = 0; b < sk.size(); ++b) {
            const bandanim::Mat34 w = bandanim::mmul(in.root, sk[b]);
            for (size_t c = 0; c < 4; ++c) {
                for (size_t r = 0; r < 3; ++r) bones[b * 16 + c * 4 + r] = w.m[r * 4 + c];
                bones[b * 16 + c * 4 + 3] = 0;
            }
        }
        // Out of view: where each bone takes the model's middle (0, 1, 0) is beyond one side by more than kReach.
        bool outside = false;
        for (int p = 0; p < 4 && !outside && !sk.empty(); ++p) {
            float plane[4], len = 0;
            for (int c = 0; c < 4; ++c) {
                plane[c] = vp.at(3, c) + (p & 1 ? -1.0f : 1.0f) * vp.at(p >> 1, c);
                if (c < 3) len += plane[c] * plane[c];
            }
            const float limit = -kReach * std::sqrt(len);
            outside = true;
            for (size_t b = 0; b < sk.size() && outside; ++b) {
                const float* f = &bones[b * 16];
                outside = plane[0] * (f[4] + f[12]) + plane[1] * (f[5] + f[13]) + plane[2] * (f[6] + f[14]) + plane[3] < limit;
            }
        }
        if (outside) {
            stale_ = true;  // not skinned: a pass that reuses the vertices must not
            continue;
        }
        Visible& vis = visible.emplace_back(Visible{&m, SkinJob{}, vertexCount});
        boneCount += sk.size();
        if (reuse) continue;
        vertexCount += m.src.size();
        lap(0);
        Lit lit;
        lightsOf(in.lightGroups, v, lights, show, fwd.data(), lit);
        lap(1);
        vis.job.bones = bones;
        for (size_t c = 0; c < 4; ++c) vis.job.ambient[c] = (c < 3 ? lit.ambient[c] : 1.0f) * 128;
        for (size_t k = 0; k < size_t(lit.count); ++k)
            for (size_t c = 0; c < 3; ++c) vis.job.dirs[c][k] = lit.l[k].dir[c], vis.job.colours[k][c] = lit.l[k].color[c] * 128;
    }
    lap(0);

    // Then their vertices, on every core.
    if (!reuse) {
        scratch_.resize(vertexCount * (sizeof(Vtx) / sizeof(float)));
        Vtx* const out = reinterpret_cast<Vtx*>(scratch_.data());
        struct Chunk {
            const SkinJob* job;
            const SrcVertex* src;
            size_t count;
            Vtx* out;
        };
        std::vector<Chunk> chunks;
        chunks.reserve(vertexCount / kSkinChunk + visible.size());
        for (const Visible& vis : visible)
            for (size_t at = 0; at < vis.member->src.size(); at += kSkinChunk)
                chunks.push_back({&vis.job, vis.member->src.data() + at, std::min(kSkinChunk, vis.member->src.size() - at), out + vis.vertices + at});
        const auto skinChunk = [](void* context, int i) {
            const Chunk& c = static_cast<const Chunk*>(context)[i];
            skin(*c.job, c.src, c.count, c.out);
        };
        // GD04_SKIN_THREADS=0: on this thread alone.
        static const char* const threads = SDL_getenv("GD04_SKIN_THREADS");
        static const bool shared = !threads || SDL_atoi(threads) != 0;
        if (shared && vertexCount >= kSkinShared) WorkerPool::instance().run(int(chunks.size()), skinChunk, chunks.data());
        else
            for (size_t i = 0; i < chunks.size(); ++i) skinChunk(chunks.data(), int(i));
        lap(2);
        lapVerts_ += vertexCount;
    }

    for (const Visible& vis : visible) {
        Member& m = *vis.member;
        if (!reuse) {
            d.updateBuffer(m.vb, 0, reinterpret_cast<const Vtx*>(scratch_.data()) + vis.vertices, m.src.size() * sizeof(Vtx));
            lap(3);
        }
        for (const Mesh& mesh : m.meshes) {
            const bool cut = mesh.alphaRef > 0 || mesh.fixAlpha >= 0;
            gfx::DrawCall c;
            c.program = cut ? cutProgram_ : program_;
            c.layout = &layout();
            c.vertices = m.vb, c.vertexOffset = mesh.firstVertex * sizeof(Vtx);
            c.indices = m.ib, c.first = int(mesh.firstIndex), c.count = int(mesh.indexCount);
            c.textures[0] = mesh.diffuse ? mesh.diffuse : white_;
            c.samplers[0].wrap = mesh.clamp ? gfx::Wrap::Clamp : gfx::Wrap::Repeat;
            c.uniforms[0] = frame;
            gfx::PipelineState& s = c.state;
            s.depthTest = true;
            s.depthWrite = mesh.mode == Mode::Opaque || (mesh.mode == Mode::Blend && mesh.alphaRef > 0);
            s.alphaWrite = writeAlpha_;
            s.blend = mesh.mode != Mode::Opaque;
            if (s.blend) s.src = gfx::BlendFactor::SrcAlpha, s.dst = mesh.mode == Mode::Add ? gfx::BlendFactor::One : gfx::BlendFactor::InvSrcAlpha;
            const float mu[4] = {mesh.alphaRef, mesh.fixAlpha, 0, 0};
            if (cut) c.uniforms[1] = {mu, sizeof mu, 0};
            d.draw(c);
            ++stats_.drawsLastFrame;
        }
        lap(4);
    }
    if (perf && ++lapCount_ == 300) {
        SDL_Log("perf band view: %.0f vertices a draw; us: bones %.0f lights %.0f skin %.0f upload %.0f draws %.0f (%llu)", double(lapVerts_) / 300,
                double(lapNs_[0]) / 3e5, double(lapNs_[1]) / 3e5, double(lapNs_[2]) / 3e5, double(lapNs_[3]) / 3e5, double(lapNs_[4]) / 3e5,
                static_cast<unsigned long long>(stats_.drawsLastFrame));
        for (uint64_t& n : lapNs_) n = 0;
        lapCount_ = 0, lapVerts_ = 0;
    }
}
