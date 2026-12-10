// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-10: draws PS2 geometry; the 360's
// shaders, light volumes and flares are gone.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "data/venue.h"
#include "render/device.h"
#include "render/gh3_shader.h"
#include "render/rmath.h"
#include "render/venue_camera.h"
#include "render/venue_lights.h"

class Disc;

// Draws a venue (data/venue.h) in 3D: every visible sector of its scenes,
// textured, lit by its lights as the light show sets them, through a
// camera pose (render/venue_camera.h). Each material draws with its GH3
// template's own shaders (the material library's Xenos microcode
// translated to GLSL, render/gh3_shader.h); a template that cannot be
// translated falls back to one approximate program (docs/venues.md
// "Shading"): diffuse x lightmap x (vertex colour + the zone's dynamic
// lights). Blend modes and alpha test come from the material's flags.
class VenueView {
public:
    VenueView();
    ~VenueView();
    // Uploads the geometry and the zone's textures; meshes using a texture
    // of `hide` (the crowd's cards) draw only while setOverride gives that
    // texture a replacement. False and `error` on failure.
    bool init(gfx::RenderDevice& dev, const Disc& disc, const venue::Venue& v, const std::vector<uint32_t>& hide, std::string& error);
    void shutdown();
    // Draws into the bound target and viewport (depth tested; the caller's
    // frame cleared depth). `lights`: LightShow::evaluate's values.
    void draw(const venue::CamPose& cam, const std::vector<venue::LightState>& lights, const venue::LightShow& show);

    static gfx::ProgramDesc programDesc();
    // The dynamic shadow for this frame (the band from the shadow light, GH3's
    // two cascades): opaque meshes draw with their templates'
    // DynamicShadowReciever technique. Off: none.
    void setShadow(const gh3shader::DynamicShadow& s) { shadow_ = s; }
    // One map for both cascades (the menus' backdrop).
    void setShadow(gfx::TextureId depth, const gfx::Mat4& lightViewProj, int size, float intensity) {
        shadow_ = gh3shader::DynamicShadow::single(depth, lightViewProj, size, intensity);
    }
    // The light housings' volumes (lightvolumetype ConeImpostor: the
    // _Cone_Impostor template on a camera-facing quad along the beam), drawn
    // after the band (additive, depth tested).
    void drawVolumes(const venue::CamPose& cam, const venue::LightShow& show);
    // The `volume` housings: GH3's _Raytrace_cone_volume over a closed
    // 20-segment cone, ray-cast against the scene's depth (a copy). An
    // empty texture: not drawn.
    void drawRaytraced(const venue::CamPose& cam, const venue::LightShow& show, gfx::TextureId depth);
    bool hasRaytraced() const { return false; }
    // The projectortype stageonly housings: GH3's _Projector_StageOnly on the
    // quad where the beam's frustum meets the stage plane (y 0), shadowed by
    // the band's dynamic shadow map.
    void drawProjectors(const venue::CamPose& cam, const venue::LightShow& show);
    // A viewport texture override (CreateViewportTextureOverride: the crowd's
    // renders on the cards); an empty id removes it.
    // Moving level objects (render/particles.h nodeMotion): a node's world
    // transform change, applied as the mesh's g_World.
    void setNodeMotion(std::function<bool(uint32_t node, gfx::Mat4& delta)> f) { motion_ = std::move(f); }
    // Script visibility of nodes (hide / Unhide: the crowd's lighters): 1
    // shown, 0 hidden, -1 as created.
    void setNodeVisibility(std::function<int(uint32_t node)> f) { visible_ = std::move(f); }
    // One texture for all of them here: the dancers side by side.
    void setOverride(uint32_t texture, gfx::TextureId id);
    // Engine constants of a camera (view and projection matrices, time) as
    // GH3's shaders read them (also the band's, render/band_view.cpp).
    // `flipY`: upside down, for a render target sampled as a texture
    // (Direct3D's v runs down, OpenGL's target rows up).
    // Enhanced TAA: this frame's projection jitter in NDC (VenueStage sets it; 0 otherwise).
    static inline float jitterX = 0, jitterY = 0;
    // A lens shift in NDC x (the picture moved sideways, the camera not):
    // the Enhanced menu's backdrop (VenueStage::setLensShift; 0 otherwise).
    static inline float lensShiftX = 0;
    static void cameraGlobals(const venue::CamPose& cam, bool clipZeroToOne, double seconds, gh3shader::Globals& g,
                              gfx::Mat4* viewProj = nullptr, float aspect = 16.0f / 9.0f, bool flipY = false,
                              gfx::Mat4* viewOut = nullptr);

    struct Stats {
        size_t meshes = 0, triangles = 0, hiddenSectors = 0, hiddenMeshes = 0, missingTextures = 0, textures = 0;
        size_t drawsLastFrame = 0;
        size_t gh3Meshes = 0, fallbackMeshes = 0;  // drawn with GH3's shaders / the approximation
        size_t housings = 0;
        size_t raytraced = 0;  // `volume` beam draws (all frames)
        size_t projected = 0;  // projector pool draws (all frames)
    };
    const Stats& stats() const { return stats_; }

    // The PS2's light groups: every mesh takes its group's colour (1 = as drawn), mixed each frame
    // from the group's lights (docs/ps2-models.md "Lighting").
    static constexpr size_t kMaxGroups = 16;

private:
    struct Group {
        uint32_t name = 0;
        std::vector<size_t> lights;  // indices in Venue::lights
    };
    void readTuning(const Globals& g);
    void groupColors(const std::vector<venue::LightState>& lights, const venue::LightShow& show, float out[][4]);
    bool tuned_ = false;
    std::vector<Group> groups_;      // [0]: no group, never tinted
    struct Weight {
        uint32_t light;
        float weight;
    };
    std::vector<Weight> weights_;             // lightshow_customweights
    std::vector<uint32_t> spotlights_;        // lightshow_spotlights: they light the band, not the venue
    float ambientBase_ = 20, ambientFactor_ = 0.5f, saturate_ = 0.8f;  // LightShow_TweakParams
    enum class Mode : uint8_t { Opaque, Blend, Add, Subtract, Brighten, Scale };  // Scale: what is there x the alpha
    struct Item {
        uint32_t first = 0, count = 0;  // indices
        uint32_t vertexBase = 0;
        gfx::TextureId diffuse;
        gfx::SamplerState sampler;
        Mode mode = Mode::Opaque;
        float alphaRef = 0;     // 0..2 (PS2 alpha, 128 = 1); drawn when alpha >= it
        float fixAlpha = -1;    // the blend's fixed alpha (-1: the source's)
        bool depthTest = true;
        int node = -1;          // the node making it visible (-1: always)
        uint32_t object = 0;    // its object's key
        venue::Vec3 center{};
        float radius = 0;
        bool dynamic = false;   // its node can move: the CPU keeps its vertices
        size_t dynMesh = 0;     // index in dyn_ when dynamic
        auto stateKey() const {  // opaque first
            return std::make_tuple(mode != Mode::Opaque, alphaRef > 0, diffuse.id, int(sampler.wrap), alphaRef, fixAlpha, int(mode),
                                   depthTest, vertexBase);
        }
        bool sameState(const Item& o) const { return stateKey() == o.stateKey(); }
    };
    // What can move or face the camera is placed on the CPU each frame and drawn from one stream
    // per pass: light housings, moving level objects, sprites.
    struct Vtx {
        float pos[3];
        float group;
        float uv[2];
        uint8_t rgba[4];
    };
    struct DynMesh {
        Item state;
        std::vector<Vtx> verts;
        std::vector<uint16_t> idx;
        bool sprite = false, flare = false;
        float centre[3] = {}, half[2] = {};
    };
    struct Prop {               // a light housing or other placed model
        int node = -1;
        size_t first = 0, count = 0;  // its meshes: propMeshes_[first .. first + count)
        float radius = 0;
        bool fixedPos = false;  // IgnoreSnapshotPositions
    };
    struct Projector {          // the light spot a housing throws on the stage: an object of the geometry
        uint32_t housing = 0;
        int node = -1;
        std::vector<size_t> meshes;
    };
    struct Stream {
        struct Run {
            const Item* state;
            size_t vertex, index, count;
        };
        std::vector<Vtx> verts;
        std::vector<uint16_t> idx;
        std::vector<Run> runs;
        std::vector<std::pair<const DynMesh*, size_t>> order;  // (mesh, index in places)
        gfx::BufferId vb, ib;
    };
    // The crowd (docs/ps2-models.md "Crowd"): cards showing the dancers' pictures (render/crowd.h),
    // which are side by side in one texture.
    struct Card {
        ps2geom::CrowdCard c;
        float group;
        int node;
    };
    std::vector<Card> cards_;
    std::vector<std::pair<float, const Card*>> cardOrder_;
    std::vector<Vtx> cardVerts_;
    std::vector<uint32_t> cardKeys_;  // the dancers' texture names, in the order of their pictures
    gfx::TextureId cardTexture_;
    gfx::BufferId cardVb_, cardIb_;
    void drawCrowd(const venue::CamPose& cam);
    struct Place {
        gfx::Mat4 m;
        float tint[4];
    };
    void buildProps();
    static void spriteMesh(const ps2geom::Sprite& sp, const std::unordered_map<uint64_t, gfx::TextureId>* textures, DynMesh& d);
    void addDyn(Stream& s, const DynMesh& m, const Place& p);
    void flush(Stream& s, const venue::CamPose& cam);
    void drawItem(const Item& it, gfx::BufferId vb, size_t vertexOffset, gfx::BufferId ib, int first, int count);
    void placeProps(const venue::CamPose& cam, const venue::LightShow& show);
    std::vector<DynMesh> dyn_, propMeshes_, sprites_;
    std::vector<Prop> props_;
    std::vector<Projector> projectors_;
    std::vector<Place> places_;
    Stream solidStream_, blendStream_, flareStream_;
    gfx::UniformData frame_;
    float planes_[4][4] = {};
    bool projectorsMapped_ = false;
    std::vector<std::unordered_map<uint64_t, gfx::TextureId>> dicts_;
    std::unordered_map<uint32_t, std::unordered_map<uint64_t, gfx::TextureId>> stex_;

    gfx::RenderDevice* dev_ = nullptr;
    const venue::Venue* v_ = nullptr;
    std::vector<gfx::TextureId> textures_;
    gfx::TextureId white_;
    gfx::ProgramId program_, cutProgram_, softProgram_;  // cutProgram_: with the alpha test; softProgram_: that, blended
    gfx::BufferId vb_, ib_;
    std::vector<Item> items_;              // the opaque ones first, those of one state together
    std::vector<const Item*> seen_;        // draw's list, kept for its memory
    gh3shader::DynamicShadow shadow_;  // taken and not used: the PS2's venues have no such shadow here yet
    std::function<bool(uint32_t, gfx::Mat4&)> motion_;
    std::function<int(uint32_t)> visible_;
    double seconds_ = 0;
    Stats stats_;
public:
    // The song time in seconds for g_Time (set before draw).
    void setTime(double seconds) { seconds_ = seconds; }
};
