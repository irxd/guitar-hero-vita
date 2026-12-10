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

private:
    enum class Mode : uint8_t { Opaque, Blend, Add, Subtract, Brighten };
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
        auto stateKey() const {  // opaque first
            return std::make_tuple(mode != Mode::Opaque, alphaRef > 0, diffuse.id, int(sampler.wrap), alphaRef, fixAlpha, int(mode),
                                   depthTest, vertexBase);
        }
        bool sameState(const Item& o) const { return stateKey() == o.stateKey(); }
    };
    gfx::RenderDevice* dev_ = nullptr;
    const venue::Venue* v_ = nullptr;
    std::vector<gfx::TextureId> textures_;
    gfx::TextureId white_;
    gfx::ProgramId program_, cutProgram_;  // cutProgram_: with the alpha test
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
