// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-10: the PS2's characters.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "data/band.h"
#include "render/band_anim.h"
#include "render/device.h"
#include "render/gh3_shader.h"
#include "render/venue_camera.h"
#include "render/venue_lights.h"

// Draws the PS2's skinned characters: each member's skins (body and
// instrument) skinned on the CPU with the animator's bone matrices
// (render/band_anim.h), placed at the member's waypoint and lit on the CPU
// as the PS2's VU1 does: the light group's ambient colour and its four
// brightest lights (docs/ps2-models.md "Lighting").
class Globals;

class BandView {
public:
    BandView() = default;
    ~BandView();
    BandView(const BandView&) = delete;
    BandView& operator=(const BandView&) = delete;

    // GH3's material library (before add; null: the approximation only).
    void setLibrary(std::shared_ptr<const matlib::Library> lib) { (void)lib; }
    // Uploads one member's skins and textures; its index, or -1 and `error`.
    // `made`: textures prepare() uploaded (the member owns them now).
    int add(gfx::RenderDevice& dev, const band::Model& m, std::string& error,
            const std::unordered_map<uint32_t, gfx::TextureId>* made = nullptr);
    // add()'s heavy GPU work spread over frames (the menus' characters):
    // uploads the model's textures into `made` and compiles its materials'
    // programs until about `budgetMs` is spent (at least one step a call);
    // true once all are done (add() then only builds the buffers). The
    // caller frees `made` if it never calls add().
    bool prepare(gfx::RenderDevice& dev, const band::Model& m, std::unordered_map<uint32_t, gfx::TextureId>& made, double budgetMs);
    // Frees one member's buffers and textures (the menus' objects that die);
    // its index stays, drawing nothing.
    void remove(int member);
    // The song time in seconds for the shaders' g_Time (set before draw).
    void setTime(double) {}
    // The target's aspect (width / height) and whether alpha is written
    // (the crowd's imposters: render/crowd.h).
    // A shadow pass: GH3's shaders with these engine constants (the light's
    // view and projection) instead of the camera's; null: off. `doubleSided`:
    // the constants for casters drawn cull none (every band mesh), which
    // GH3 biases by GetShadowMapBias's double_sided values
    // (VenueStage::shadowPass); null: `g` for them too.
    void setShadowPass(const gh3shader::Globals* g, const gh3shader::Globals* doubleSided = nullptr) {
        (void)doubleSided;
        shadowPass_ = g;
    }
    // The self-shadowing ("acne") probe of a shadow pass (GD04-119): over the
    // casters' triangles facing the light, the share whose depth changes by
    // more than the caster's bias across one texel of the map (the receiver
    // shader's four taps half a texel around the pixel): there the surface
    // shadows itself in stripes. `area`: their size in texels; `prone`: the
    // part over the bias applied; `proneOld`: over `oldBias` (64 x 2^-24, the
    // single_sided value gd04 applied to every caster before GD04-119).
    struct AcneProbe {
        gfx::Mat4 vp;          // world -> the map's clip space (Direct3D depth)
        float size = 1;        // the map's texels
        float bias[2] = {};    // single_sided, double_sided (depth units)
        float oldBias = 0;
        double area = 0, prone = 0, proneOld = 0;
    };
    void setAcneProbe(AcneProbe*) {}
    // The venue's dynamic shadow map this frame (VenueView::setShadow's):
    // opaque meshes draw with their templates' DynamicShadowReciever
    // technique where they have one. An empty texture: none.
    void setShadow(const gh3shader::DynamicShadow&) {}
    void setShadow(gfx::TextureId, const gfx::Mat4&, int, float) {}
    // Reuse the vertices the last draw skinned (a second pass in the same frame).
    void setReuseSkinning(bool on) { reuseSkin_ = on; }
    // `flipY`: drawn upside down (a target sampled as a texture).
    void setView(float aspect, bool writeAlpha, bool flipY = false) { aspect_ = aspect, writeAlpha_ = writeAlpha, flipY_ = flipY; }
    void shutdown();

    struct Instance {
        int member = -1;                            // add()'s index
        const std::vector<bandanim::Mat34>* skin = nullptr;  // skinning matrices (model space)
        bandanim::Mat34 root;                       // model -> world
        std::vector<uint32_t> lightGroups;          // the venue light groups lighting it
    };
    // Draws into the bound target (depth tested): the instances through `cam`.
    void draw(const venue::CamPose& cam, const std::vector<Instance>& instances, const venue::Venue& v,
              const std::vector<venue::LightState>& lights, const venue::LightShow& show);

    static gfx::ProgramDesc programDesc();

    struct Stats {
        size_t meshes = 0, triangles = 0, vertices = 0, textures = 0, missingTextures = 0, drawsLastFrame = 0;
        size_t gh3Meshes = 0;  // drawn with GH3's shaders
    };
    const Stats& stats() const { return stats_; }

private:
    enum class Mode : uint8_t { Opaque, Blend, Add };
    // The triangles of one state; their vertices and indices are their own ranges of the buffers.
    struct Mesh {
        uint32_t firstVertex = 0, vertexCount = 0, firstIndex = 0, indexCount = 0;
        gfx::TextureId diffuse;
        Mode mode = Mode::Opaque;
        bool clamp = false;
        float alphaRef = 0, fixAlpha = -1;
        bool sameState(const Mesh& o) const {
            return diffuse.id == o.diffuse.id && mode == o.mode && clamp == o.clamp && alphaRef == o.alphaRef && fixAlpha == o.fixAlpha;
        }
    };
    struct SrcVertex {
        float pos[3], nrm[3], uv[2];
        uint8_t bones[3];
        uint8_t count = 0;
        float weights[4];  // the fourth unused: they load as four
    };
    struct Member {
        std::vector<SrcVertex> src;
        uint8_t maxBone = 0;
        std::vector<Mesh> meshes;
        gfx::BufferId vb, ib;
        std::vector<gfx::TextureId> textures;
    };
    // The lights of a light group as the character program has them (1.0 = 128).
    struct Lit {
        float ambient[3];
        struct {
            float dir[3], color[3];
        } l[4];
        int count = 0;
    };
    void lightsOf(const std::vector<uint32_t>& groups, const venue::Venue& v, const std::vector<venue::LightState>& lights,
                  const venue::LightShow& show, const float* viewDir, Lit& out);
    void readTuning(const Globals& g, uint32_t zone);
    bool ready(gfx::RenderDevice& dev, std::string& error);
    gfx::RenderDevice* dev_ = nullptr;
    gfx::ProgramId program_, cutProgram_;
    gfx::TextureId white_;
    float aspect_ = 16.0f / 9.0f;
    bool writeAlpha_ = false, flipY_ = false, reuseSkin_ = false, stale_ = false;
    const gh3shader::Globals* shadowPass_ = nullptr;
    std::vector<Member> members_;
    uint32_t tunedZone_ = 0;
    const void* tunedFrom_ = nullptr;
    float ambientBase_ = 20, ambientFactor_ = 0.5f, ambientWeight_ = 1.8f, lightWeight_[4] = {1.3f, 0.5f, 0.1f, 0.04f};
    std::vector<std::pair<uint32_t, float>> customWeights_;  // lightshow_customweights
    std::vector<float> scratch_, bones_;
    uint64_t lapNs_[5] = {}, lapVerts_ = 0;  // GD04_PERF
    int lapCount_ = 0;
    Stats stats_;
};
