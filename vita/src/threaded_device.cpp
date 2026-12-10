// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "threaded_device.h"

#include <SDL3/SDL.h>
#if defined(__vita__)
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace vita {
namespace {

using namespace gfx;

enum class Op : uint32_t { UpdateBuffer, BeginFrame, SetTarget, SetViewport, Clear, Draw, StageUniforms, EndFrame };

constexpr size_t kAlign = 16;
constexpr size_t aligned(size_t n) { return (n + kAlign - 1) & ~(kAlign - 1); }

struct Header {
    Op op;
    uint32_t bytes;  // of what follows, aligned
};
struct UpdateBufferCmd {
    BufferId buffer;
    size_t offset, size;  // the bytes follow
};
struct ViewportCmd {
    int x, y, w, h;
};
struct ClearCmd {
    float rgba[4];
    bool colour, depth;
};
static_assert(std::is_trivially_copyable_v<DrawCall>);

// A frame's commands, one after another. Its memory is kept from frame to frame.
class CommandList {
public:
    CommandList() = default;
    CommandList(const CommandList&) = delete;
    CommandList& operator=(const CommandList&) = delete;
    ~CommandList() { std::free(data_); }

    uint8_t* push(Op op, size_t bytes) {
        const size_t at = size_, need = at + aligned(sizeof(Header)) + aligned(bytes);
        if (need > capacity_) {
            const size_t grown = std::max(need, std::max<size_t>(capacity_ * 2, 1 << 20));
            void* p = std::realloc(data_, grown);
            if (!p) throw std::bad_alloc();
            data_ = static_cast<uint8_t*>(p), capacity_ = grown;
        }
        const Header h{op, uint32_t(aligned(bytes))};
        std::memcpy(data_ + at, &h, sizeof h);
        size_ = need;
        return data_ + at + aligned(sizeof(Header));
    }
    template <class T>
    void push(Op op, const T& t) {
        std::memcpy(push(op, sizeof t), &t, sizeof t);
    }
    uint8_t* data() { return data_; }
    size_t size() const { return size_; }
    void clear() { size_ = 0; }

private:
    uint8_t* data_ = nullptr;
    size_t size_ = 0, capacity_ = 0;
};

class ThreadedDevice final : public RenderDevice {
public:
    explicit ThreadedDevice(std::unique_ptr<RenderDevice> inner) : inner_(std::move(inner)) {
        inner_->drawableSize(screenW_, screenH_);
        vp_ = {0, 0, screenW_, screenH_};
    }
    ~ThreadedDevice() override {
        if (thread_) {
            sync();
            quit_ = true;
            SDL_SignalSemaphore(work_);
            SDL_WaitThread(thread_, nullptr);
        }
        if (work_) SDL_DestroySemaphore(work_);
        if (done_) SDL_DestroySemaphore(done_);
    }
    bool start() {
        work_ = SDL_CreateSemaphore(0);
        done_ = SDL_CreateSemaphore(0);
        if (work_ && done_) {
            const SDL_PropertiesID props = SDL_CreateProperties();
            SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, reinterpret_cast<void*>(threadMain));
            SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "gh3vita gl");
            SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, this);
            SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, 256 * 1024);  // SDL's own here: 64 KB
            thread_ = SDL_CreateThreadWithProperties(props);
            SDL_DestroyProperties(props);
        }
        if (!thread_) {
            SDL_Log("gl thread: not started: %s", SDL_GetError());
            return false;
        }
#if defined(__vita__)
        // The game thread keeps to core 0: without it the two take turns on one core (GH Vita).
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_0);
#endif
        SDL_Log("gl thread: started");
        return true;
    }
    // After a failed start().
    std::unique_ptr<RenderDevice> release() { return std::move(inner_); }

    // --- Recorded -----------------------------------------------------------------------------
    void updateBuffer(BufferId b, size_t offset, const void* data, size_t size) override {
        if (!size) return;
        const UpdateBufferCmd c{b, offset, size};
        uint8_t* p = rec().push(Op::UpdateBuffer, aligned(sizeof c) + size);
        std::memcpy(p, &c, sizeof c);
        std::memcpy(p + aligned(sizeof c), data, size);
    }
    void beginFrame() override {
        rec().push(Op::BeginFrame, 0);
        stagedBytes_ = 0;
        mirrorTarget({});
    }
    void setTarget(TargetId t) override {
        rec().push(Op::SetTarget, t);
        mirrorTarget(t);
    }
    void setViewport(int x, int y, int w, int h) override {
        vp_ = {x, y, w, h};
        rec().push(Op::SetViewport, vp_);
    }
    void clear(const float* rgba, bool depth) override {
        ClearCmd c{{}, rgba != nullptr, depth};
        if (rgba) std::memcpy(c.rgba, rgba, sizeof c.rgba);
        rec().push(Op::Clear, c);
    }
    void draw(const DrawCall& call) override {
        // The uniform blocks' bytes follow the call; a staged block's are in the list already.
        size_t bytes = aligned(sizeof call);
        for (const UniformData& u : call.uniforms)
            if (u.data && u.size && !u.staged) bytes += aligned(u.size);
        uint8_t* p = rec().push(Op::Draw, bytes);
        std::memcpy(p, &call, sizeof call);
        size_t at = aligned(sizeof call);
        for (const UniformData& u : call.uniforms)
            if (u.data && u.size && !u.staged) std::memcpy(p + at, u.data, u.size), at += aligned(u.size);
        ++drawCalls_;
    }
    UniformData stageUniforms(const void* data, size_t size) override {
        UniformData u{data, size, 0};
        if (data && size) {
            // What `inner` will answer: it stages the same blocks in the same order.
            u.staged = stagedBytes_ + 1;
            stagedBytes_ += size;
            uint8_t* p = rec().push(Op::StageUniforms, aligned(sizeof size) + size);
            std::memcpy(p, &size, sizeof size);
            std::memcpy(p + aligned(sizeof size), data, size);
        }
        return u;
    }
    void endFrame() override {
        rec().push(Op::EndFrame, 0);
        const uint64_t t0 = SDL_GetTicksNS();
        submit();
        waitNs_ += SDL_GetTicksNS() - t0;
        target_ = {};
    }

    // --- On the caller's thread, the other idle -------------------------------------------------
    TextureId createTexture(const TextureDesc& d, const TexLevel* l, std::string& e) override { return sync(), inner_->createTexture(d, l, e); }
    void destroyTexture(TextureId t) override { sync(), inner_->destroyTexture(t); }
    void updateTexture(TextureId t, const void* data, size_t pitch) override { sync(), inner_->updateTexture(t, data, pitch); }
    BufferId createBuffer(BufferKind k, size_t s, const void* data, bool dynamic) override { return sync(), inner_->createBuffer(k, s, data, dynamic); }
    void destroyBuffer(BufferId b) override { sync(), inner_->destroyBuffer(b); }
    ProgramId createProgram(const ProgramDesc& d, std::string& e) override { return sync(), inner_->createProgram(d, e); }
    void destroyProgram(ProgramId p) override { sync(), inner_->destroyProgram(p); }
    TargetId createTarget(int w, int h, bool depth, std::string& e) override { return createTarget(TargetDesc{w, h, depth, TargetFormat::RGBA8}, e); }
    TargetId createTarget(const TargetDesc& d, std::string& e) override {
        sync();
        const TargetId t = inner_->createTarget(d, e);
        if (t) targetSizes_[t.id] = {d.width, d.height};
        return t;
    }
    void destroyTarget(TargetId t) override {
        sync(), inner_->destroyTarget(t);
        targetSizes_.erase(t.id);
    }
    void copyDepth(TargetId a, TargetId b) override { sync(), inner_->copyDepth(a, b); }
    SDL_Surface* readPixels(int x, int y, int w, int h) override { return sync(), inner_->readPixels(x, y, w, h); }
    void setFrameCap(int fps) override { sync(), inner_->setFrameCap(fps); }
    void setInternalHeight(int h) override { sync(), inner_->setInternalHeight(h); }
    QueryId createQuery() override { return sync(), inner_->createQuery(); }
    void destroyQuery(QueryId q) override { sync(), inner_->destroyQuery(q); }
    void beginQuery(QueryId q) override { sync(), inner_->beginQuery(q); }
    void endQuery() override { sync(), inner_->endQuery(); }
    bool queryResult(QueryId q, uint64_t& n) override { return sync(), inner_->queryResult(q, n); }
    void finishGpu() override { sync(), inner_->finishGpu(); }
    DevicePerf takePerf() override {
        sync();
        DevicePerf p = inner_->takePerf();
        const double n = std::max(1, p.frames);
        SDL_Log("perf gl thread: drawing %.2f ms, swap %.2f ms, game thread waits %.2f ms, %.1f waits in a frame", double(replayNs_ - std::min(replayNs_, p.presentNs)) / 1e6 / n,
                double(p.presentNs) / 1e6 / n, double(waitNs_) / 1e6 / n, double(syncs_) / n);
        p.fenceNs += waitNs_;
        replayNs_ = waitNs_ = 0, syncs_ = 0;
        return p;
    }

    // --- Known here: neither thread changes them while the other runs ---------------------------
    const DeviceInfo& info() const override { return inner_->info(); }
    TextureId targetTexture(TargetId t) const override { return inner_->targetTexture(t); }
    TextureId targetDepth(TargetId) const override { return {}; }  // the Vita's device has none
    void drawableSize(int& w, int& h) const override { w = screenW_, h = screenH_; }
    TargetId currentTarget() const override { return target_; }
    void currentViewport(int& x, int& y, int& w, int& h) const override { x = vp_.x, y = vp_.y, w = vp_.w, h = vp_.h; }
    uint64_t drawCalls() const override { return drawCalls_; }

private:
    CommandList& rec() { return lists_[recording_]; }

    void mirrorTarget(TargetId t) {
        const auto it = targetSizes_.find(t.id);
        target_ = it != targetSizes_.end() ? t : TargetId{};
        vp_ = it != targetSizes_.end() ? ViewportCmd{0, 0, it->second.first, it->second.second} : ViewportCmd{0, 0, screenW_, screenH_};
    }

    // busy_ is the game thread's own note that the other has a list; the semaphores order the rest.
    void waitIdle() {
        if (!busy_) return;
        SDL_WaitSemaphore(done_);
        busy_ = false;
    }
    void submit() {
        waitIdle();
        playing_ = recording_;
        recording_ ^= 1;
        busy_ = true;
        SDL_SignalSemaphore(work_);
    }
    void sync() {
        if (rec().size()) submit(), ++syncs_;
        waitIdle();
    }

    static int SDLCALL threadMain(void* self) {
#if defined(__vita__)
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_2);
#endif
        ThreadedDevice& d = *static_cast<ThreadedDevice*>(self);
        for (;;) {
            SDL_WaitSemaphore(d.work_);
            if (d.quit_) return 0;
            const uint64_t t0 = SDL_GetTicksNS();
            d.replay(d.lists_[d.playing_]);
            const uint64_t ns = SDL_GetTicksNS() - t0;
            d.replayNs_ += ns;
            static const bool frameLog = std::getenv("GD04_FRAMELOG") != nullptr;
            if (frameLog && ns > 18'000'000ull) {
                std::string ops;
                for (size_t i = 0; i < std::size(d.opNs_); ++i)
                    if (d.opNs_[i] > 100'000) ops += " " + std::to_string(i) + ":" + std::to_string(d.opNs_[i] / 1000);
                SDL_Log("gl thread: a frame of %.1f ms, its swap %.1f; worst: command %d (kind %d) %.1f ms; us by kind:%s", double(ns) / 1e6,
                        double(d.swapNs_) / 1e6, d.worstAt_, d.worstOp_, double(d.worstNs_) / 1e6, ops.c_str());
            }
            SDL_SignalSemaphore(d.done_);
        }
    }

    void replay(CommandList& list) {
        uint8_t* p = list.data();
        uint8_t* const end = p + list.size();
        static const bool timing = std::getenv("GD04_FRAMELOG") != nullptr;
        uint64_t opStart = timing ? SDL_GetTicksNS() : 0;
        int n = 0;
        std::fill(std::begin(opNs_), std::end(opNs_), 0), worstNs_ = 0;
        while (p < end) {
            Header h;
            std::memcpy(&h, p, sizeof h);
            uint8_t* const a = p + aligned(sizeof h);
            switch (h.op) {
            case Op::UpdateBuffer: {
                const auto& c = *reinterpret_cast<const UpdateBufferCmd*>(a);
                inner_->updateBuffer(c.buffer, c.offset, a + aligned(sizeof c), c.size);
                break;
            }
            case Op::BeginFrame: inner_->beginFrame(); break;
            case Op::SetTarget: inner_->setTarget(*reinterpret_cast<const TargetId*>(a)); break;
            case Op::SetViewport: {
                const auto& v = *reinterpret_cast<const ViewportCmd*>(a);
                inner_->setViewport(v.x, v.y, v.w, v.h);
                break;
            }
            case Op::Clear: {
                const auto& c = *reinterpret_cast<const ClearCmd*>(a);
                inner_->clear(c.colour ? c.rgba : nullptr, c.depth);
                break;
            }
            case Op::Draw: {
                DrawCall& c = *reinterpret_cast<DrawCall*>(a);
                const uint8_t* bytes = a + aligned(sizeof c);
                for (UniformData& u : c.uniforms)
                    if (u.data && u.size && !u.staged) u.data = bytes, bytes += aligned(u.size);
                inner_->draw(c);
                break;
            }
            case Op::StageUniforms: {
                const size_t size = *reinterpret_cast<const size_t*>(a);
                inner_->stageUniforms(a + aligned(sizeof size), size);
                break;
            }
            case Op::EndFrame: {
                const uint64_t t0 = SDL_GetTicksNS();
                inner_->endFrame();
                swapNs_ = SDL_GetTicksNS() - t0;
                break;
            }
            }
            p = a + h.bytes;
            if (timing) {
                const uint64_t now = SDL_GetTicksNS(), ns = now - opStart;
                opStart = now;
                opNs_[size_t(h.op)] += ns;
                if (ns > worstNs_ && h.op != Op::EndFrame) worstNs_ = ns, worstOp_ = int(h.op), worstAt_ = n;
                ++n;
            }
        }
        list.clear();
    }

    std::unique_ptr<RenderDevice> inner_;
    SDL_Thread* thread_ = nullptr;
    SDL_Semaphore *work_ = nullptr, *done_ = nullptr;
    CommandList lists_[2];
    int recording_ = 0, playing_ = 0;
    bool busy_ = false, quit_ = false;
    // The game's view of the state `inner` reaches later.
    int screenW_ = 0, screenH_ = 0;
    TargetId target_;
    ViewportCmd vp_{};
    size_t stagedBytes_ = 0;
    std::unordered_map<uint32_t, std::pair<int, int>> targetSizes_;
    uint64_t drawCalls_ = 0;
    uint64_t replayNs_ = 0, waitNs_ = 0, syncs_ = 0;  // since takePerf
    uint64_t opNs_[16] = {}, worstNs_ = 0;
    int worstOp_ = 0, worstAt_ = 0;
    uint64_t swapNs_ = 0;                             // the last frame's
};

}  // namespace

std::unique_ptr<RenderDevice> threadedDevice(std::unique_ptr<RenderDevice> inner) {
    if (const char* v = std::getenv("GH3VITA_GL_THREAD"); v && std::strcmp(v, "0") == 0) {
        SDL_Log("gl thread: off");
        return inner;
    }
    auto d = std::make_unique<ThreadedDevice>(std::move(inner));
    if (!d->start()) return d->release();
    return d;
}

}  // namespace vita
