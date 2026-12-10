// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: rewritten for the PS Vita on vitaGL
// (OpenGL ES 2-level, GLSL ES 1.00 through its translator); the same RenderDevice interface as gd04's
// OpenGL 3.3 / ES 3.0 device (render/device.h). Differences, each a Vita deviation (docs/port-plan.md):
//   - shaders: gd04's GLSL (the 330 / 300 es subset) rewritten to GLSL ES 1.00 (vita/src/glsl_es100.cpp);
//     std140 uniform blocks become plain uniforms, set member by member from the block's bytes;
//   - sampler objects: each texture's own filter and wrap, changed when a draw asks for others;
//     a texture with one level samples with the non-mipmapped filter (no GL_TEXTURE_MAX_LEVEL);
//   - dynamic buffers stay in main RAM and are drawn as client arrays (vitaGL copies what a draw uses),
//     but a vertex buffer whose whole contents are replaced (the skinned characters) is a GL buffer;
//   - drawn straight to the screen: no internal-resolution frame, no display gamma pass (the 360's
//     gamma ramp; the PS2 had none); no occlusion queries, no depth textures, no copyDepth;
//   - BC1 / BC3 / BC5 are decoded to RGBA8 on the CPU; render targets are RGBA8 only.
#include "render/device.h"

#include <SDL3/SDL.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <vitaGL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <regex>
#include <string>
#include <vector>

#include "shader_convert.h"
#include "threaded_device.h"
#include "render/texture_codec.h"
#include "vita_platform.h"

namespace gfx {

// No window flags: vitaGL owns the display.
SDL_WindowFlags prepareWindow() { return 0; }

// The 360's output gamma (gd04's render/gl_device.cpp, unchanged): its other users (render/core_device.cpp)
// are not in the Vita build, and this device presents without it.
void displayGammaRamp(uint8_t out[256]) {
    for (int i = 0; i < 256; ++i) {
        const double x = double(4 * i) / 1023.0;
        const double lin = x > 0.04045 ? std::pow((x + 0.055) / 1.055, 2.4) : x / 12.92;
        const double y = lin >= 0.018 ? 1.099 * std::pow(lin, 0.45) - 0.099 : 4.5 * lin;
        const int t = std::clamp(int(y * 1023.0 + 0.5), 0, 1023);
        out[i] = uint8_t((t * 255 + 511) / 1023);
    }
}

namespace {

// A table of objects addressed by 1-based handles, with reuse of freed slots (as gd04's device).
template <typename T>
class Slots {
public:
    uint32_t add(T v) {
        if (!free_.empty()) {
            uint32_t i = free_.back();
            free_.pop_back();
            items_[i] = std::move(v), used_[i] = true;
            return i + 1;
        }
        items_.push_back(std::move(v)), used_.push_back(true);
        return uint32_t(items_.size());
    }
    T* get(uint32_t id) { return id && id <= items_.size() && used_[id - 1] ? &items_[id - 1] : nullptr; }
    const T* get(uint32_t id) const { return id && id <= items_.size() && used_[id - 1] ? &items_[id - 1] : nullptr; }
    void remove(uint32_t id) {
        if (!get(id)) return;
        items_[id - 1] = T{};
        used_[id - 1] = false;
        free_.push_back(id - 1);
    }
    template <typename F>
    void forEach(F f) {
        for (size_t i = 0; i < items_.size(); ++i)
            if (used_[i]) f(items_[i]);
    }

private:
    std::vector<T> items_;
    std::vector<bool> used_;
    std::vector<uint32_t> free_;
};

struct VTexture {
    GLuint name = 0;
    int w = 0, h = 0, mips = 1;
    TexFormat format = TexFormat::RGBA8;
    SamplerState state;
    bool stateSet = false;
};
struct VBuffer {
    GLuint vbo = 0;            // static buffers, and streamed ones
    std::vector<uint8_t> cpu;  // dynamic buffers: drawn as client arrays
    bool dynamic = false;
    bool streamed = false;  // a dynamic buffer whose contents are in `vbo`, not `cpu`
    bool wholeOnly = true;  // never drawn from an offset: it may be streamed
    size_t made = 0;        // the size it was made with
    bool index = false;
    size_t size = 0;
};

// A uniform block member, as plain uniform(s) after the rewrite.
using vita::UKind;
struct UMember {
    UKind kind = UKind::F4;
    int count = 1;       // array length (1: not an array)
    bool array = false;
    size_t offset = 0;   // std140
    GLint loc = -1;
    std::string name;
};
struct UBlock {
    std::string name;
    std::vector<UMember> members;
    size_t size = 0;
    std::vector<uint8_t> last;  // the bytes set last (unchanged blocks are not set again)
};
struct VProgram {
    GLuint name = 0;
    std::string label;
    UBlock blocks[kMaxUniformBlocks];
};
struct VTarget {
    GLuint fbo = 0, depth = 0;  // depth: a depth/stencil renderbuffer
    TextureId color;
    int w = 0, h = 0;
};

GLenum blendFactor(BlendFactor f) {
    switch (f) {
    case BlendFactor::Zero: return GL_ZERO;
    case BlendFactor::One: return GL_ONE;
    case BlendFactor::SrcColor: return GL_SRC_COLOR;
    case BlendFactor::InvSrcColor: return GL_ONE_MINUS_SRC_COLOR;
    case BlendFactor::SrcAlpha: return GL_SRC_ALPHA;
    case BlendFactor::InvSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
    case BlendFactor::DstColor: return GL_DST_COLOR;
    case BlendFactor::InvDstColor: return GL_ONE_MINUS_DST_COLOR;
    case BlendFactor::DstAlpha: return GL_DST_ALPHA;
    case BlendFactor::InvDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
    }
    return GL_ONE;
}

GLenum compareFunc(CompareFunc f) {
    switch (f) {
    case CompareFunc::Never: return GL_NEVER;
    case CompareFunc::Less: return GL_LESS;
    case CompareFunc::Equal: return GL_EQUAL;
    case CompareFunc::LessEqual: return GL_LEQUAL;
    case CompareFunc::Greater: return GL_GREATER;
    case CompareFunc::NotEqual: return GL_NOTEQUAL;
    case CompareFunc::GreaterEqual: return GL_GEQUAL;
    case CompareFunc::Always: return GL_ALWAYS;
    }
    return GL_LEQUAL;
}

// Logged once per message (things the Vita build does not do).
void logOnce(const std::string& what) {
    static std::vector<std::string> seen;
    if (std::find(seen.begin(), seen.end(), what) != seen.end()) return;
    seen.push_back(what);
    SDL_Log("render (vita): %s", what.c_str());
}

// Sets one block member from the block's bytes (the current program).
void setMember(const UMember& u, const uint8_t* block) {
    if (u.loc < 0) return;
    const uint8_t* p = block + u.offset;
    float f[64 * 4];
    int iv[64 * 4];
    const int n = std::min(u.count, 64);
    auto gatherF = [&](int comps, size_t stride) {
        for (int i = 0; i < n; ++i) std::memcpy(f + i * comps, p + size_t(i) * stride, size_t(comps) * 4);
    };
    auto gatherI = [&](int comps, size_t stride) {
        for (int i = 0; i < n; ++i) std::memcpy(iv + i * comps, p + size_t(i) * stride, size_t(comps) * 4);
    };
    switch (u.kind) {
    case UKind::F1: gatherF(1, 16), glUniform1fv(u.loc, n, f); break;
    case UKind::F2: gatherF(2, 16), glUniform2fv(u.loc, n, f); break;
    case UKind::F3: gatherF(3, 16), glUniform3fv(u.loc, n, f); break;
    case UKind::F4: glUniform4fv(u.loc, u.count, reinterpret_cast<const GLfloat*>(p)); break;
    case UKind::I1: gatherI(1, 16), glUniform1iv(u.loc, n, iv); break;
    case UKind::I2: gatherI(2, 16), glUniform2iv(u.loc, n, iv); break;
    case UKind::I3: gatherI(3, 16), glUniform3iv(u.loc, n, iv); break;
    case UKind::I4: glUniform4iv(u.loc, u.count, reinterpret_cast<const GLint*>(p)); break;
    case UKind::M3:
        for (int i = 0; i < std::min(n, 21); ++i)
            for (int c = 0; c < 3; ++c) std::memcpy(f + i * 9 + c * 3, p + size_t(i) * 48 + size_t(c) * 16, 12);
        glUniformMatrix3fv(u.loc, std::min(n, 21), GL_FALSE, f);
        break;
    case UKind::M4: glUniformMatrix4fv(u.loc, u.count, GL_FALSE, reinterpret_cast<const GLfloat*>(p)); break;
    }
}

// Bring-up aid: each start-up step in the log (GH3VITA_TRACE=0 turns it off), to see where a hang is.
void trace(const char* step, const std::string& what = {}) {
    static const bool on = [] {
        const char* v = SDL_getenv("GH3VITA_TRACE");
        return !v || std::strcmp(v, "0") != 0;
    }();
    if (on) SDL_Log("vita trace: %s%s%s", step, what.empty() ? "" : " ", what.c_str());
}

// Bring-up aid: a program's sources as vitaGL got them, ux0:data/gh3vita/shaders/<label>.<vs|fs>.glsl.
void dumpShader(const std::string& label, const char* stage, const std::string& src) {
    static const bool on = [] {
        const char* v = SDL_getenv("GH3VITA_SHADER_DUMP");
        return !v || std::strcmp(v, "0") != 0;
    }();
    if (!on) return;
    const std::string dir = std::string(vita::kDataDir) + "shaders";
    sceIoMkdir(dir.c_str(), 0777);
    std::string file = label;
    for (char& c : file)
        if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
    const std::string path = dir + "/" + file + "." + stage + ".glsl";
    if (std::FILE* f = std::fopen(path.c_str(), "w")) {
        std::fwrite(src.data(), 1, src.size(), f);
        std::fclose(f);
    }
}

class VitaDevice final : public RenderDevice {
public:
    explicit VitaDevice(SDL_Window* window) : window_(window) {}
    ~VitaDevice() override;
    bool init(std::string& error);

    const DeviceInfo& info() const override { return info_; }
    TextureId createTexture(const TextureDesc& desc, const TexLevel* levels, std::string& error) override;
    void destroyTexture(TextureId t) override;
    void updateTexture(TextureId t, const void* data, size_t pitch) override;
    BufferId createBuffer(BufferKind kind, size_t size, const void* data, bool dynamic) override;
    void updateBuffer(BufferId b, size_t offset, const void* data, size_t size) override;
    void destroyBuffer(BufferId b) override;
    ProgramId createProgram(const ProgramDesc& desc, std::string& error) override;
    void destroyProgram(ProgramId p) override;
    TargetId createTarget(int width, int height, bool depth, std::string& error) override {
        return createTarget(TargetDesc{width, height, depth, TargetFormat::RGBA8}, error);
    }
    TargetId createTarget(const TargetDesc& desc, std::string& error) override;
    TextureId targetTexture(TargetId t) const override {
        const VTarget* p = targets_.get(t.id);
        return p ? p->color : TextureId{};
    }
    TextureId targetDepth(TargetId) const override {
        logOnce("depth textures: none (targetDepth)");
        return {};
    }
    void copyDepth(TargetId, TargetId) override { logOnce("copyDepth: not done"); }
    void destroyTarget(TargetId t) override;
    void beginFrame() override;
    void setTarget(TargetId t) override;
    void setViewport(int x, int y, int w, int h) override;
    TargetId currentTarget() const override { return target_; }
    void currentViewport(int& x, int& y, int& w, int& h) const override { x = vp_[0], y = vp_[1], w = vp_[2], h = vp_[3]; }
    void clear(const float* rgba, bool depth) override;
    void draw(const DrawCall& call) override;
    UniformData stageUniforms(const void* data, size_t size) override;
    void drawableSize(int& w, int& h) const override { w = vita::kScreenWidth, h = vita::kScreenHeight; }
    SDL_Surface* readPixels(int x, int y, int w, int h) override;
    void endFrame() override;
    void setFrameCap(int fps) override;
    void setInternalHeight(int height) override {
        if (height > 0 && height != vita::kScreenHeight) logOnce("internal resolution: the screen's only (960x544)");
    }
    QueryId createQuery() override {
        logOnce("occlusion queries: none");
        return {};
    }
    void destroyQuery(QueryId) override {}
    void beginQuery(QueryId) override {}
    void endQuery() override {}
    bool queryResult(QueryId, uint64_t&) override { return false; }
    DevicePerf takePerf() override {
        DevicePerf p = perf_;
        perf_ = {};
        return p;
    }
    void finishGpu() override { glFinish(); }
    uint64_t drawCalls() const override { return drawCalls_; }

private:
    void applyState(const PipelineState& s, bool force = false);
    void applySampler(VTexture& t, const SamplerState& s);
    void bindTexture(int slot, GLuint name);

    SDL_Window* window_;
    DeviceInfo info_;
    Slots<VTexture> textures_;
    Slots<VBuffer> buffers_;
    Slots<VProgram> programs_;
    Slots<VTarget> targets_;
    TextureId white_;
    std::vector<uint8_t> staged_;  // stageUniforms' copies for this frame
    DevicePerf perf_;
    uint64_t drawCalls_ = 0;

    PipelineState state_;
    GLuint program_ = 0;
    uint32_t enabledAttribs_ = 0;
    GLuint boundTex_[kMaxTextureSlots] = {};
    int activeSlot_ = -1;
    TargetId target_;
    int targetH_ = vita::kScreenHeight;
    int vp_[4] = {};
};

VitaDevice::~VitaDevice() {
    textures_.forEach([](VTexture& t) { glDeleteTextures(1, &t.name); });
    buffers_.forEach([](VBuffer& b) {
        if (b.vbo) glDeleteBuffers(1, &b.vbo);
    });
    programs_.forEach([](VProgram& p) { glDeleteProgram(p.name); });
    targets_.forEach([](VTarget& t) {
        glDeleteFramebuffers(1, &t.fbo);
        if (t.depth) glDeleteRenderbuffers(1, &t.depth);
    });
}

bool VitaDevice::init(std::string& error) {
    vita::initVitaGl();
    auto str = [](GLenum e) {
        const GLubyte* s = glGetString(e);
        return s ? std::string(reinterpret_cast<const char*>(s)) : std::string();
    };
    info_.version = str(GL_VERSION);
    info_.gpu = str(GL_RENDERER);
    info_.es = true;
    info_.api = "OpenGL ES";
    info_.s3tc = false, info_.rgtc = false;  // decoded on the CPU (to look at with the models' textures, P4)
    SDL_Log("render: vitaGL %s on %s (%dx%d, BC formats CPU-decoded)", info_.version.c_str(), info_.gpu.c_str(), vita::kScreenWidth,
            vita::kScreenHeight);
    // No glPixelStorei: vitaGL takes only GL_UNPACK_ROW_LENGTH and answers any other name, the
    // alignments included, with GL_INVALID_ENUM. Rows are tightly packed in vitaGL anyway.
    // An error left here would fail the next texture, so any is read and logged.
    for (int i = 0; i < 8; ++i) {
        const GLenum e = glGetError();
        if (e == GL_NO_ERROR) break;
        SDL_Log("render (vita): setup left GL error 0x%04x", unsigned(e));
    }
    trace("GL errors read");
    const uint8_t whitePixel[4] = {255, 255, 255, 255};
    TexLevel level{whitePixel, 4};
    white_ = createTexture({1, 1, 1, TexFormat::RGBA8, TexKind::Tex2D}, &level, error);
    if (!white_) return false;
    trace("white texture made");
    applyState(state_, true);
    glEnable(GL_SCISSOR_TEST);
    trace("state applied");
    setFrameCap(60);
    trace("vsync set");
    return true;
}

void VitaDevice::bindTexture(int slot, GLuint name) {
    if (activeSlot_ != slot) glActiveTexture(GLenum(GL_TEXTURE0 + slot)), activeSlot_ = slot;
    glBindTexture(GL_TEXTURE_2D, name);
    boundTex_[slot] = name;
}

TextureId VitaDevice::createTexture(const TextureDesc& desc, const TexLevel* levels, std::string& error) {
    ++perf_.created;
    if (desc.width <= 0 || desc.height <= 0 || desc.mips < 1) {
        error = "texture: bad size";
        return {};
    }
    if (desc.kind == TexKind::Cube) {
        logOnce("cube textures: not in the Vita device yet");
        error = "texture: cube maps not supported on the Vita (yet)";
        return {};
    }
    VTexture t;
    t.w = desc.width, t.h = desc.height, t.mips = desc.mips, t.format = desc.format;
    glGenTextures(1, &t.name);
    if (!white_) trace("texture generated");
    bindTexture(0, t.name);
    std::vector<uint8_t> rgba;
    if (!white_) trace("texture bound");
    for (int level = 0; level < desc.mips; ++level) {
        const int w = std::max(1, desc.width >> level), h = std::max(1, desc.height >> level);
        const TexLevel& l = levels[level];
        if (!l.data || l.size < levelSize(desc.format, w, h)) {
            error = "texture: level " + std::to_string(level) + " is too small";
            glDeleteTextures(1, &t.name);
            return {};
        }
        if (desc.format == TexFormat::RGBA8) {
            glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, l.data);
        } else if (desc.format == TexFormat::R8) {
            glTexImage2D(GL_TEXTURE_2D, level, GL_LUMINANCE, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, l.data);
        } else {
            decodeToRgba8(desc.format, static_cast<const uint8_t*>(l.data), l.size, w, h, rgba);
            glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        }
        if (!white_) trace("texture level uploaded");
        perf_.textureBytes += uint64_t(w) * uint64_t(h) * (desc.format == TexFormat::R8 ? 1u : 4u);
    }
    if (GLenum e = glGetError(); e != GL_NO_ERROR) {
        char hex[16];
        std::snprintf(hex, sizeof hex, "0x%04x", unsigned(e));
        error = std::string("texture: vitaGL error ") + hex;
        SDL_Log("render (vita): %dx%d format %d: %s", desc.width, desc.height, int(desc.format), error.c_str());
        glDeleteTextures(1, &t.name);
        return {};
    }
    if (!white_) trace("texture sampler next");
    applySampler(t, SamplerState{});
    return {textures_.add(t)};
}

void VitaDevice::applySampler(VTexture& t, const SamplerState& s) {
    if (t.stateSet && t.state == s) return;
    // The caller has the texture bound on the active unit.
    const bool mips = t.mips > 1;
    const GLint minF = s.filter == Filter::Nearest ? GL_NEAREST
                       : s.filter == Filter::Linear || !mips ? GL_LINEAR
                                                             : GL_LINEAR_MIPMAP_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minF);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, s.filter == Filter::Nearest ? GL_NEAREST : GL_LINEAR);
    GLint wrap = GL_REPEAT;
    if (s.wrap == Wrap::Clamp || s.wrap == Wrap::BorderBlack || s.wrap == Wrap::BorderWhite) wrap = GL_CLAMP_TO_EDGE;
    if (s.wrap == Wrap::Mirror) wrap = GL_MIRRORED_REPEAT;
    if (s.wrap == Wrap::BorderBlack || s.wrap == Wrap::BorderWhite) logOnce("border colours: clamped to the edge");
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    t.state = s, t.stateSet = true;
}

void VitaDevice::destroyTexture(TextureId id) {
    if (VTexture* t = textures_.get(id.id)) {
        for (GLuint& b : boundTex_)
            if (b == t->name) b = 0;
        glDeleteTextures(1, &t->name);
        textures_.remove(id.id);
    }
}

void VitaDevice::updateTexture(TextureId id, const void* data, size_t pitch) {
    VTexture* t = textures_.get(id.id);
    if (!t || (t->format != TexFormat::RGBA8 && t->format != TexFormat::R8)) return;
    const size_t bpp = t->format == TexFormat::R8 ? 1 : 4;
    bindTexture(0, t->name);
    const GLenum fmt = bpp == 1 ? GL_LUMINANCE : GL_RGBA;
    if (pitch == size_t(t->w) * bpp) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, fmt, GL_UNSIGNED_BYTE, data);
    } else {  // rows with padding: packed first (no GL_UNPACK_ROW_LENGTH use here)
        std::vector<uint8_t> packed(size_t(t->w) * size_t(t->h) * bpp);
        for (int r = 0; r < t->h; ++r)
            std::memcpy(&packed[size_t(r) * size_t(t->w) * bpp], static_cast<const uint8_t*>(data) + size_t(r) * pitch, size_t(t->w) * bpp);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, fmt, GL_UNSIGNED_BYTE, packed.data());
    }
    perf_.textureBytes += uint64_t(t->w) * uint64_t(t->h) * bpp;
}

BufferId VitaDevice::createBuffer(BufferKind kind, size_t size, const void* data, bool dynamic) {
    ++perf_.created;
    VBuffer b;
    b.dynamic = dynamic, b.index = kind == BufferKind::Index, b.size = b.made = size;
    if (dynamic) {
        b.cpu.resize(size);
        if (data && size) std::memcpy(b.cpu.data(), data, size);
    } else {
        const GLenum target = b.index ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
        glGenBuffers(1, &b.vbo);
        glBindBuffer(target, b.vbo);
        glBufferData(target, GLsizeiptr(size), data, GL_STATIC_DRAW);
        glBindBuffer(target, 0);
    }
    return {buffers_.add(std::move(b))};
}

void VitaDevice::updateBuffer(BufferId id, size_t offset, const void* data, size_t size) {
    VBuffer* b = buffers_.get(id.id);
    if (!b || size == 0) return;
    perf_.bufferBytes += size;
    if (b->dynamic) {
        // All of it replaced: a GL buffer, new memory each time (vitaGL frees the old once the GPU is done
        // with it). Drawn from client memory, vitaGL reads all of a draw's indices back from the GPU's
        // memory to find the highest, and copies the vertices below it: ~100 us a draw of the band.
        // Not one that is drawn from offsets (the canvas, the venue's moving meshes): see draw().
        if (!b->index && b->wholeOnly && offset == 0 && size == b->made) {
            b->size = size;
            if (!b->vbo) glGenBuffers(1, &b->vbo);
            glBindBuffer(GL_ARRAY_BUFFER, b->vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(size), data, GL_STREAM_DRAW);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            b->streamed = true;
            return;
        }
        if (b->streamed && offset > 0 && offset + size <= b->size) {
            glBindBuffer(GL_ARRAY_BUFFER, b->vbo);
            glBufferSubData(GL_ARRAY_BUFFER, GLintptr(offset), GLsizeiptr(size), data);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            return;
        }
        b->streamed = false;  // a write at 0 discards what was there
        if (offset + size > b->cpu.size()) b->cpu.resize(std::max(offset + size, b->cpu.size() * 2));
        std::memcpy(b->cpu.data() + offset, data, size);
        b->size = b->cpu.size();
        return;
    }
    const GLenum target = b->index ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
    glBindBuffer(target, b->vbo);
    if (offset + size > b->size) {  // grow (contents not kept beyond this write, as gd04's device)
        b->size = std::max(offset + size, b->size * 2);
        glBufferData(target, GLsizeiptr(b->size), nullptr, GL_STATIC_DRAW);
    }
    glBufferSubData(target, GLintptr(offset), GLsizeiptr(size), data);
    glBindBuffer(target, 0);
}

void VitaDevice::destroyBuffer(BufferId id) {
    if (VBuffer* b = buffers_.get(id.id)) {
        if (b->vbo) glDeleteBuffers(1, &b->vbo);
        buffers_.remove(id.id);
    }
}

GLuint compileStage(GLenum stage, const std::string& source, std::string& error) {
    GLuint s = glCreateShader(stage);
    const char* text = source.c_str();
    const GLint len = GLint(source.size());
    glShaderSource(s, 1, &text, &len);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string(stage == GL_VERTEX_SHADER ? "vertex shader: " : "fragment shader: ") + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

ProgramId VitaDevice::createProgram(const ProgramDesc& desc, std::string& error) {
    ++perf_.created;
    vita::ConvertedProgram cp;
    trace("program", desc.name + ": converting");
    if (!vita::convertProgram(desc.vertex, desc.fragment, desc.defines, cp, error)) {
        error = desc.name + ": " + error;
        SDL_Log("render (vita): program %s", error.c_str());
        return {};
    }
    for (const std::string& n : cp.notes) SDL_Log("render (vita): program %s, %s", desc.name.c_str(), n.c_str());
    if (cp.usesVertexId) SDL_Log("render (vita): program %s uses gl_VertexID: no vertex ids are fed (not done yet)", desc.name.c_str());
    dumpShader(desc.name, "vs", cp.vertex);
    dumpShader(desc.name, "fs", cp.fragment);
    trace("program", desc.name + ": compiling");
    GLuint v = compileStage(GL_VERTEX_SHADER, cp.vertex, error);
    if (!v) {
        error = desc.name + ": " + error;
        SDL_Log("render (vita): program %s", error.c_str());
        return {};
    }
    GLuint f = compileStage(GL_FRAGMENT_SHADER, cp.fragment, error);
    if (!f) {
        glDeleteShader(v);
        error = desc.name + ": " + error;
        SDL_Log("render (vita): program %s", error.c_str());
        return {};
    }
    VProgram p;
    p.label = desc.name;
    p.name = glCreateProgram();
    glAttachShader(p.name, v);
    glAttachShader(p.name, f);
    for (const auto& [location, name] : cp.attributes) glBindAttribLocation(p.name, GLuint(location), name.c_str());
    glLinkProgram(p.name);
    trace("program", desc.name + ": linked");
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p.name, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetProgramInfoLog(p.name, sizeof log, nullptr, log);
        error = desc.name + ": link: " + log;
        SDL_Log("render (vita): program %s", error.c_str());
        glDeleteProgram(p.name);
        return {};
    }
    glUseProgram(p.name);
    // The blocks by binding (ProgramDesc::uniformBlocks' order); their members' locations.
    for (size_t i = 0; i < desc.uniformBlocks.size() && i < size_t(kMaxUniformBlocks); ++i) {
        for (const vita::UniformBlock& b : cp.blocks) {
            if (b.name != desc.uniformBlocks[i]) continue;
            p.blocks[i].name = b.name, p.blocks[i].size = b.size;
            for (const vita::UniformMember& m : b.members) p.blocks[i].members.push_back(UMember{m.kind, m.count, m.array, m.offset, -1, m.name});
        }
        for (UMember& u : p.blocks[i].members) {
            u.loc = glGetUniformLocation(p.name, u.name.c_str());
            if (u.loc < 0 && u.array) u.loc = glGetUniformLocation(p.name, (u.name + "[0]").c_str());
        }
    }
    for (size_t i = 0; i < desc.samplers.size() && i < size_t(kMaxTextureSlots); ++i) {
        if (desc.samplers[i].empty()) continue;
        const GLint loc = glGetUniformLocation(p.name, desc.samplers[i].c_str());
        if (loc >= 0) glUniform1i(loc, GLint(i));
    }
    glUseProgram(program_);
    SDL_Log("render (vita): program %s ready (%zu uniform block(s))", desc.name.c_str(), cp.blocks.size());
    return {programs_.add(std::move(p))};
}

void VitaDevice::destroyProgram(ProgramId id) {
    if (VProgram* p = programs_.get(id.id)) {
        if (program_ == p->name) glUseProgram(0), program_ = 0;
        glDeleteProgram(p->name);
        programs_.remove(id.id);
    }
}

TargetId VitaDevice::createTarget(const TargetDesc& desc, std::string& error) {
    ++perf_.created;
    if (desc.width <= 0 || desc.height <= 0) {
        error = "render target: bad size";
        return {};
    }
    if (desc.format != TargetFormat::RGBA8) logOnce("render targets: RGBA8 only (RGB10A2 / RGBA16F asked)");
    VTarget t;
    t.w = desc.width, t.h = desc.height;
    VTexture tex;
    tex.w = desc.width, tex.h = desc.height;
    glGenTextures(1, &tex.name);
    bindTexture(0, tex.name);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, desc.width, desc.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    applySampler(tex, SamplerState{Filter::Linear, Wrap::Clamp, 0});
    t.color = TextureId{textures_.add(tex)};
    glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex.name, 0);
    if (desc.depth) {
        glGenRenderbuffers(1, &t.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, desc.width, desc.height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t.depth);
    }
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    const VTarget* cur = targets_.get(target_.id);
    glBindFramebuffer(GL_FRAMEBUFFER, cur ? cur->fbo : 0);
    if (!complete) {
        error = "render target " + std::to_string(desc.width) + "x" + std::to_string(desc.height) + " is incomplete";
        glDeleteFramebuffers(1, &t.fbo);
        if (t.depth) glDeleteRenderbuffers(1, &t.depth);
        destroyTexture(t.color);
        return {};
    }
    return {targets_.add(t)};
}

void VitaDevice::destroyTarget(TargetId id) {
    if (VTarget* t = targets_.get(id.id)) {
        glDeleteFramebuffers(1, &t->fbo);
        if (t->depth) glDeleteRenderbuffers(1, &t->depth);
        destroyTexture(t->color);
        targets_.remove(id.id);
    }
}

void VitaDevice::beginFrame() {
    staged_.clear();
    setTarget({});
}

void VitaDevice::setTarget(TargetId id) {
    const VTarget* t = targets_.get(id.id);
    glBindFramebuffer(GL_FRAMEBUFFER, t ? t->fbo : 0);
    target_ = t ? id : TargetId{};
    const int w = t ? t->w : vita::kScreenWidth, h = t ? t->h : vita::kScreenHeight;
    targetH_ = h;
    setViewport(0, 0, w, h);
}

void VitaDevice::setViewport(int x, int y, int w, int h) {
    vp_[0] = x, vp_[1] = y, vp_[2] = w, vp_[3] = h;
    const int glY = targetH_ - y - h;  // GL's origin is bottom-left
    glViewport(x, glY, w, h);
    glScissor(x, glY, w, h);
}

void VitaDevice::clear(const float* rgba, bool depth) {
    GLbitfield bits = 0;
    if (rgba) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(rgba[0], rgba[1], rgba[2], rgba[3]);
        bits |= GL_COLOR_BUFFER_BIT;
    }
    if (depth) {
        glDepthMask(GL_TRUE);
        glStencilMask(0xFF);
        glClearStencil(0);
        bits |= GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
    }
    if (bits) glClear(bits);
    applyState(state_, true);  // restore the masks
}

void VitaDevice::applyState(const PipelineState& s, bool force) {
    const PipelineState& o = state_;
    if (force || s.blend != o.blend) (s.blend ? glEnable : glDisable)(GL_BLEND);
    if (force || s.src != o.src || s.dst != o.dst) glBlendFuncSeparate(blendFactor(s.src), blendFactor(s.dst), GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (force || s.op != o.op)
        glBlendEquation(s.op == BlendOp::Subtract ? GL_FUNC_SUBTRACT : s.op == BlendOp::ReverseSubtract ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD);
    if (force || s.depthTest != o.depthTest) (s.depthTest ? glEnable : glDisable)(GL_DEPTH_TEST);
    if (force || s.depthWrite != o.depthWrite) glDepthMask(s.depthWrite ? GL_TRUE : GL_FALSE);
    if (force || s.depthFunc != o.depthFunc) glDepthFunc(compareFunc(s.depthFunc));
    if (force || s.cull != o.cull) {
        if (s.cull == Cull::None) {
            glDisable(GL_CULL_FACE);
        } else {
            // As gd04's device: the winding is stated on a y-down screen, GL's window is y-up.
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            glFrontFace(s.cull == Cull::Clockwise ? GL_CW : GL_CCW);
        }
    }
    if (force || s.colorWrite != o.colorWrite || s.alphaWrite != o.alphaWrite) {
        const GLboolean c = s.colorWrite ? GL_TRUE : GL_FALSE;
        glColorMask(c, c, c, s.alphaWrite ? GL_TRUE : GL_FALSE);
    }
    if (force || s.stencilTest != o.stencilTest) (s.stencilTest ? glEnable : glDisable)(GL_STENCIL_TEST);
    if (force || s.stencilFunc != o.stencilFunc || s.stencilRef != o.stencilRef || s.stencilMask != o.stencilMask)
        glStencilFunc(compareFunc(s.stencilFunc), GLint(s.stencilRef), GLuint(s.stencilMask));
    if (force || s.stencilWriteMask != o.stencilWriteMask) glStencilMask(GLuint(s.stencilWriteMask));
    if (force || s.stencilReplace != o.stencilReplace) glStencilOp(GL_KEEP, GL_KEEP, s.stencilReplace ? GL_REPLACE : GL_KEEP);
    state_ = s;
}

UniformData VitaDevice::stageUniforms(const void* data, size_t size) {
    UniformData u{data, size, 0};
    if (data && size) {
        u.staged = staged_.size() + 1;
        staged_.insert(staged_.end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        perf_.uniformBytes += size;
    }
    return u;
}

void VitaDevice::draw(const DrawCall& c) {
    VProgram* prog = programs_.get(c.program.id);
    VBuffer* vb = buffers_.get(c.vertices.id);
    if (!prog || !vb || !c.layout || c.count <= 0) return;
    if (prog->name != program_) glUseProgram(program_ = prog->name);
    applyState(c.state);

    for (int i = 0; i < kMaxTextureSlots; ++i) {
        VTexture* t = textures_.get(c.textures[i].id);
        if (!t) {
            // No texture: white where something else was bound (or slot 0), else nothing to do.
            if (i > 0 && boundTex_[i] == 0) continue;
            const VTexture* w = textures_.get(white_.id);
            if (boundTex_[i] != w->name) bindTexture(i, w->name);
            continue;
        }
        if (boundTex_[i] != t->name) bindTexture(i, t->name);
        if (!t->stateSet || !(t->state == c.samplers[i])) {
            if (activeSlot_ != i) glActiveTexture(GLenum(GL_TEXTURE0 + i)), activeSlot_ = i;
            applySampler(*t, c.samplers[i]);
        }
    }
    for (int i = 0; i < kMaxUniformBlocks; ++i) {
        UBlock& b = prog->blocks[i];
        const UniformData& u = c.uniforms[i];
        if (b.members.empty() || !u.size) continue;
        const uint8_t* data = u.staged ? staged_.data() + (u.staged - 1) : static_cast<const uint8_t*>(u.data);
        if (!data) continue;
        perf_.uniformBytes += u.staged ? 0 : u.size;
        if (u.size < b.size) {  // a short block: the rest as zeros
            std::vector<uint8_t> full(b.size, 0);
            std::memcpy(full.data(), data, u.size);
            if (b.last == full) continue;
            for (const UMember& m : b.members) setMember(m, full.data());
            b.last = std::move(full);
            continue;
        }
        if (b.last.size() == b.size && std::memcmp(b.last.data(), data, b.size) == 0) continue;
        for (const UMember& m : b.members) setMember(m, data);
        b.last.assign(data, data + b.size);
    }

    // Vertex data: a static buffer's VBO, or a dynamic buffer's bytes as client arrays.
    const uint8_t* base = nullptr;
    int first = c.first;
    const VBuffer* ib = buffers_.get(c.indices.id);
    // Streamed once by chance (a batch as large as the buffer): from client memory from its next contents on.
    if (vb->dynamic && c.vertexOffset) vb->wholeOnly = false;
    if (vb->dynamic && !vb->streamed) {
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        base = vb->cpu.data() + c.vertexOffset;
        // Non-indexed: the pointers start at the first vertex, so vitaGL copies only the ones drawn.
        if (!ib) base += size_t(c.first) * c.layout->stride, first = 0;
    } else {
        // vitaGL keeps an interleaved attribute's offset in 16 bits.
        if (c.vertexOffset + size_t(c.layout->stride) > 0xFFFF) logOnce("draw: vertex offset past 64 KB in a GL buffer, drawn wrong");
        glBindBuffer(GL_ARRAY_BUFFER, vb->vbo);
        base = reinterpret_cast<const uint8_t*>(uintptr_t(c.vertexOffset));
    }
    uint32_t enabled = 0;
    for (const VertexAttrib& a : c.layout->attribs) {
        if (!a.components) continue;
        enabled |= 1u << a.location;
        const void* p = base + a.offset;
        if (a.type == AttribType::Float) glVertexAttribPointer(a.location, a.components, GL_FLOAT, GL_FALSE, c.layout->stride, p);
        else glVertexAttribPointer(a.location, a.components, GL_UNSIGNED_BYTE, GL_TRUE, c.layout->stride, p);
    }
    for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t bit = 1u << i;
        if ((enabled & bit) && !(enabledAttribs_ & bit)) glEnableVertexAttribArray(i);
        if (!(enabled & bit) && (enabledAttribs_ & bit)) glDisableVertexAttribArray(i);
    }
    enabledAttribs_ = enabled;

    ++perf_.draws, ++drawCalls_;
    const GLenum mode = c.primitive == Primitive::Lines ? GL_LINES : GL_TRIANGLES;
    if (ib) {
        const size_t indexSize = c.indices32 ? 4 : 2;
        const GLenum type = c.indices32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
        if (ib->dynamic) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            glDrawElements(mode, c.count, type, ib->cpu.data() + size_t(c.first) * indexSize);
        } else {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib->vbo);
            glDrawElements(mode, c.count, type, reinterpret_cast<const void*>(uintptr_t(size_t(c.first) * indexSize)));
        }
    } else {
        glDrawArrays(mode, first, c.count);
    }
}

SDL_Surface* VitaDevice::readPixels(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return nullptr;
    std::vector<uint8_t> rows(size_t(w) * size_t(h) * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(x, vita::kScreenHeight - y - h, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
    const VTarget* cur = targets_.get(target_.id);
    if (cur) glBindFramebuffer(GL_FRAMEBUFFER, cur->fbo);
    SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!s) return nullptr;
    for (int r = 0; r < h; ++r)  // GL rows run bottom-up
        std::memcpy(static_cast<uint8_t*>(s->pixels) + size_t(r) * size_t(s->pitch), &rows[size_t(h - 1 - r) * size_t(w) * 4], size_t(w) * 4);
    return s;
}

// vitaGL waits for the vertical blank at every swap (60 Hz); a cap below 60 is not done yet.
void VitaDevice::setFrameCap(int fps) {
    vglWaitVblankStart(fps > 0 ? GL_TRUE : GL_FALSE);
    if (fps > 0 && fps < 60) logOnce("frame cap " + std::to_string(fps) + ": not done (60 with vsync)");
}

void VitaDevice::endFrame() {
    const uint64_t start = SDL_GetTicksNS();
    vglSwapBuffers(GL_FALSE);
    perf_.presentNs += SDL_GetTicksNS() - start;
    ++perf_.frames;
    vita::frameShown();
    vita::logMemory();
    target_ = {};
}

}  // namespace

std::unique_ptr<RenderDevice> createGlDevice(SDL_Window* window, std::string& error) {
    auto device = std::make_unique<VitaDevice>(window);
    if (!device->init(error)) return nullptr;
    return vita::threadedDevice(std::move(device));
}

}  // namespace gfx
