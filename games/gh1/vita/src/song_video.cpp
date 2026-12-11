// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: a Clone Hero song's background video or image. See song_video.h.
#include "song_video.h"

#include <SDL3/SDL.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/sysmodule.h>
#include <psp2/videodec.h>
#include <psp2/gxm.h>
#include <vitaGL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>

#include "ch_songs.h"
#include "gl_thread.h"
#include "minimp4.h"
#include "song_files.h"
#include "stb_image.h"
#include "vita_profile.h"

// In libSceVideodec_stub, not in its header.
extern "C" int sceAvcdecDecodeFlush(SceAvcdecCtrl* decoder);
struct VideodecMemInfo {
    uint32_t memSize;
};
extern "C" int sceVideodecQueryMemSize(SceVideodecType codec, const SceVideodecQueryInitInfoHwAvcdec* init, VideodecMemInfo* info);

namespace vita {

namespace {

constexpr SceVideodecType kCodec = SCE_VIDEODEC_TYPE_HW_AVCDEC;
constexpr unsigned kMaxW = 1280, kMaxH = 720;  // the largest video the port opens
constexpr unsigned kRefFrames = 4;             // the web formatter's encodes use fewer
constexpr const char* kSharedDir = "ux0:data/ghvita/backgrounds/";
constexpr int kShown = 4;                      // buffers a shown picture rotates through
constexpr int kScratch = kShown;               // the extra buffer for decoded, not shown, pictures
constexpr int kMaxDecodesPerFrame = 6;         // catching up; more and the frame stalls
constexpr int kSeekAhead = 45;                 // pictures behind before jumping to a key frame
constexpr uint8_t kStartCode[4] = {0, 0, 0, 1};
constexpr int kImageW = 960, kImageH = 540;    // a background image at most (16:9, the screen)
constexpr int kImageMaxPixels = 4096 * 4096;   // larger source images are not opened

struct Sample {
    uint64_t offset;
    uint32_t bytes;
    double ms;  // presentation time
    bool sync;  // a key frame
};

// The video file read ahead on a thread of its own. A memory card read on
// the game thread took 5-25 ms for a few KB whenever the card was busy (the
// audio stream's reads, log writes), once 1 s (hardware, 2026-12-08): the
// game thread now only copies from memory. Up to kAhead bytes past the last
// sample asked for are kept, in kChunk pieces read in file order (the
// samples of an MP4 from the formatter are in file order).
class Prefetch {
public:
    static constexpr uint32_t kChunk = 256 * 1024;
    static constexpr uint64_t kAhead = 4u << 20;

    // Starts reading `fd` (size `size`) at `from`; the first chunk is read
    // before it returns, so the video's start is there at once.
    bool start(SceUID fd, int64_t size, uint64_t from) {
        fd_ = fd, size_ = uint64_t(size), want_ = from;
        lock_ = SDL_CreateMutex();
        cond_ = SDL_CreateCondition();
        if (!lock_ || !cond_) return false;
        readChunk(from, gen_);
        thread_ = SDL_CreateThread(&Prefetch::threadMain, "ghvita video read", this);
        return thread_ != nullptr;
    }
    ~Prefetch() {
        if (thread_) {
            SDL_LockMutex(lock_);
            stop_ = true;
            SDL_SignalCondition(cond_);
            SDL_UnlockMutex(lock_);
            SDL_WaitThread(thread_, nullptr);
        }
        if (cond_) SDL_DestroyCondition(cond_);
        if (lock_) SDL_DestroyMutex(lock_);
    }

    // Copies bytes [offset, offset + n) when they are read already; else
    // points the reader there (a seek: it starts again from `offset`) and
    // returns false. Never waits for the card.
    bool take(uint64_t offset, uint32_t n, uint8_t* dest) {
        SDL_LockMutex(lock_);
        if (offset < want_ || offset > want_ + kAhead) {  // a seek
            want_ = offset;
            ++gen_;
            chunks_.clear();
        } else {
            want_ = offset;
        }
        SDL_SignalCondition(cond_);
        bool ok = true;
        for (uint64_t at = offset, end = offset + n; at < end && ok;) {
            ok = false;
            for (const Chunk& c : chunks_) {
                if (at < c.offset || at >= c.offset + c.data.size()) continue;
                const uint64_t k = std::min<uint64_t>(end, c.offset + c.data.size()) - at;
                std::memcpy(dest + (at - offset), c.data.data() + (at - c.offset), size_t(k));
                at += k;
                ok = true;
                break;
            }
        }
        if (!ok) ++misses_;
        SDL_UnlockMutex(lock_);
        return ok;
    }
    int misses() const { return misses_; }

private:
    struct Chunk {
        uint64_t offset;
        std::vector<uint8_t> data;
    };

    static int SDLCALL threadMain(void* self) {
        static_cast<Prefetch*>(self)->run();
        return 0;
    }
    void run() {
        SDL_LockMutex(lock_);
        while (!stop_) {
            while (!chunks_.empty() && chunks_.front().offset + chunks_.front().data.size() <= want_) chunks_.pop_front();
            const uint64_t next = chunks_.empty() ? want_ : chunks_.back().offset + chunks_.back().data.size();
            if (next >= size_ || next - want_ >= kAhead) {
                SDL_WaitConditionTimeout(cond_, lock_, 200);
                continue;
            }
            const uint64_t gen = gen_;
            SDL_UnlockMutex(lock_);
            readChunk(next, gen);
            SDL_LockMutex(lock_);
        }
        SDL_UnlockMutex(lock_);
    }
    // Reads the chunk at `at` (outside the lock) and keeps it unless a seek
    // came meanwhile (generation `gen` passed).
    void readChunk(uint64_t at, uint64_t gen) {
        Chunk c{at, std::vector<uint8_t>(size_t(std::min<uint64_t>(kChunk, size_ - at)))};
        const int got = sceIoPread(fd_, c.data.data(), c.data.size(), int64_t(at));
        if (got <= 0) {
            SDL_Delay(50);  // a read error: try again later rather than spin
            return;
        }
        c.data.resize(size_t(got));
        if (lock_) SDL_LockMutex(lock_);
        if (gen == gen_) chunks_.push_back(std::move(c));
        if (lock_) SDL_UnlockMutex(lock_);
    }

    SceUID fd_ = -1;
    uint64_t size_ = 0, want_ = 0, gen_ = 0;
    std::deque<Chunk> chunks_;
    SDL_Mutex* lock_ = nullptr;
    SDL_Condition* cond_ = nullptr;
    SDL_Thread* thread_ = nullptr;
    bool stop_ = false;
    int misses_ = 0;
};

// vitaGL memory (CDRAM), aligned; the base pointer is kept before the block.
void* allocVram(uint32_t size, uint32_t align) {
    void* base = vglAlloc(size + align + sizeof(void*), VGL_MEM_VRAM);
    if (!base) return nullptr;
    const uintptr_t p = (reinterpret_cast<uintptr_t>(base) + sizeof(void*) + align - 1) & ~uintptr_t(align - 1);
    reinterpret_cast<void**>(p)[-1] = base;
    return reinterpret_cast<void*>(p);
}
void freeVram(void* p) {
    if (p) vglFree(static_cast<void**>(p)[-1]);
}

}  // namespace

struct SongVideo::Impl {
    std::string path;
    double startMs = 0;
    double loopMs = 0;  // > 0: the video starts over after this long (a shared background)
    SceUID file = -1;
    int64_t fileSize = 0;
    uint8_t cache[16384];
    int64_t cacheOffset = -1;
    unsigned cacheSize = 0;
    MP4D_demux_t mp4 = {};
    bool mp4Open = false;
    unsigned track = 0, lengthSize = 4;
    std::vector<uint8_t> config, sample, packet;  // SPS + PPS (Annex B), one sample, one access unit
    std::vector<Sample> samples;
    std::vector<size_t> keys;  // indexes of the key frames
    unsigned width = 0, height = 0, pitch = 0, padH = 0;
    bool library = false, decoderOpen = false;
    SceAvcdecCtrl ctrl = {};
    void* decoderMem = nullptr;
    void* buffers[kShown + 1] = {};
    size_t next = 0;        // the next sample to decode
    int shown = -1;         // the buffer shown, or -1
    size_t shownSample = 0; // the sample in it
    int errors = 0;
    // Statistics, logged every 10 s of video.
    double decodeMs = 0;
    double frameReadMs = 0, frameDecodeMs = 0;  // this frame's (a slow frame is logged)
    uint32_t frameBytes = 0;
    std::unique_ptr<Prefetch> prefetch;  // reset first in ~Impl: stopped before `file` closes
    int decodes = 0, seeks = 0;
    double statsAtMs = 0;

    static int read(int64_t offset, void* dest, size_t size, void* token) {
        auto& v = *static_cast<Impl*>(token);
        if (offset < 0 || offset > v.fileSize || int64_t(size) > v.fileSize - offset) return 1;
        if (size > sizeof(v.cache)) return sceIoPread(v.file, dest, size, offset) != int(size);
        if (v.cacheOffset < 0 || offset < v.cacheOffset || offset - v.cacheOffset + int64_t(size) > int64_t(v.cacheSize)) {
            const size_t want = size_t(std::min<int64_t>(int64_t(sizeof(v.cache)), v.fileSize - offset));
            const int got = sceIoPread(v.file, v.cache, want, offset);
            if (got < int(size)) return 1;
            v.cacheOffset = offset, v.cacheSize = unsigned(got);
        }
        std::memcpy(dest, v.cache + (offset - v.cacheOffset), size);
        return 0;
    }

    static void appendNal(std::vector<uint8_t>& out, const uint8_t* nal, size_t n) {
        out.insert(out.end(), kStartCode, kStartCode + 4);
        out.insert(out.end(), nal, nal + n);
    }

    bool findTrack() {
        for (unsigned i = 0; i < mp4.track_count; ++i) {
            const MP4D_track_t& t = mp4.track[i];
            if (t.handler_type != MP4D_HANDLER_TYPE_VIDE) continue;
            if (t.object_type_indication != MP4_OBJECT_TYPE_AVC) {
                SDL_Log("song video: %s: the video is not H.264 (object type 0x%x): make it with the formatter", path.c_str(),
                        t.object_type_indication);
                return false;
            }
            if (!t.timescale || !t.sample_count) continue;
            track = i;
            width = t.SampleDescription.video.width, height = t.SampleDescription.video.height;
            lengthSize = t.CodecDescription.avc1.lengthSizeMinusOne + 1u;
            if (width < 64 || height < 64 || width > kMaxW || height > kMaxH) {
                SDL_Log("song video: %s: %ux%u, the Vita plays 64x64 to %ux%u", path.c_str(), width, height, kMaxW, kMaxH);
                return false;
            }
            int n = 0;
            for (int k = 0;; ++k) {
                const auto* sps = static_cast<const uint8_t*>(MP4D_read_sps(&mp4, i, k, &n));
                if (!sps) break;
                appendNal(config, sps, size_t(n));
            }
            const bool hasSps = !config.empty();
            int pps = 0;
            for (;; ++pps) {
                const auto* p = static_cast<const uint8_t*>(MP4D_read_pps(&mp4, i, pps, &n));
                if (!p) break;
                appendNal(config, p, size_t(n));
            }
            if (!hasSps || !pps) {
                SDL_Log("song video: %s: no SPS / PPS in the H.264 track", path.c_str());
                return false;
            }
            // Every sample's place and time, once (minimp4 walks its tables per call).
            samples.reserve(t.sample_count);
            for (unsigned s = 0; s < t.sample_count; ++s) {
                unsigned bytes = 0, dts = 0, pts = 0, duration = 0;
                int sync = 0;
                const auto off = MP4D_frame_offset(&mp4, i, s, &bytes, &dts, &pts, &duration, &sync);
                samples.push_back({uint64_t(off), bytes, double(pts) * 1000.0 / t.timescale, sync != 0 || s == 0});
                if (samples.back().sync) keys.push_back(s);
            }
            return true;
        }
        SDL_Log("song video: %s: no video track", path.c_str());
        return false;
    }

    bool openDecoder() {
        const int mod = sceSysmoduleLoadModule(SCE_SYSMODULE_AVCDEC);
        if (mod < 0) SDL_Log("song video: AVC decoder module: 0x%08x (trying anyway)", unsigned(mod));
        pitch = (width + 31) & ~31u, padH = (height + 15) & ~15u;
        // The library sized for this video (its memory is physically
        // contiguous: vita_platform.cpp keeps some out of vitaGL's pools).
        SceVideodecQueryInitInfoHwAvcdec init = {};
        init.size = sizeof(init);
        init.horizontal = pitch, init.vertical = padH;
        init.numOfRefFrames = kRefFrames, init.numOfStreams = 1;
        VideodecMemInfo need = {};
        const int q = sceVideodecQueryMemSize(kCodec, &init, &need);
        if (int r = sceVideodecInitLibrary(kCodec, &init); r < 0) {
            SDL_Log("song video: sceVideodecInitLibrary: 0x%08x (it needs %u KB of physically contiguous memory%s)", unsigned(r),
                    unsigned(need.memSize >> 10), q < 0 ? ", size unknown" : "");
            return false;
        }
        library = true;
        SDL_Log("song video: decoder library %ux%u, %u KB", pitch, padH, unsigned(need.memSize >> 10));
        SceAvcdecQueryDecoderInfo query = {pitch, padH, kRefFrames};
        SceAvcdecDecoderInfo mem = {};
        if (int r = sceAvcdecQueryDecoderMemSize(kCodec, &query, &mem); r < 0) {
            SDL_Log("song video: sceAvcdecQueryDecoderMemSize: 0x%08x", unsigned(r));
            return false;
        }
        {
            glthread::Direct direct;  // vglAlloc enters vitaGL
            decoderMem = allocVram(mem.frameMemSize, 0x100000);
            for (void*& b : buffers) b = allocVram(pitch * padH * 3 / 2, 256);
        }
        if (!decoderMem || std::any_of(std::begin(buffers), std::end(buffers), [](void* b) { return !b; })) {
            SDL_Log("song video: out of video memory (%u KB decoder, %u KB pictures)", unsigned(mem.frameMemSize / 1024),
                    unsigned((kShown + 1) * pitch * padH * 3 / 2 / 1024));
            return false;
        }
        ctrl.frameBuf.pBuf = decoderMem;
        ctrl.frameBuf.size = mem.frameMemSize;
        if (int r = sceAvcdecCreateDecoder(kCodec, &ctrl, &query); r < 0) {
            SDL_Log("song video: sceAvcdecCreateDecoder: 0x%08x", unsigned(r));
            return false;
        }
        decoderOpen = true;
        SDL_Log("song video: decoder %ux%u (picture %ux%u), %u KB video memory", width, height, pitch, padH,
                unsigned((mem.frameMemSize + (kShown + 1) * pitch * padH * 3 / 2) / 1024));
        return true;
    }

    enum Decoded { Picture, NoPicture, NotRead };
    // Decodes sample `s` into buffer `slot`; NotRead when the reader has not
    // got its bytes yet (nothing done: try again next frame).
    Decoded decode(size_t s, int slot) {
        const Sample& smp = samples[s];
        sample.resize(smp.bytes);
        const uint64_t r0 = sceKernelGetProcessTimeWide();
        if (!prefetch->take(smp.offset, smp.bytes, sample.data())) return NotRead;
        frameReadMs += double(sceKernelGetProcessTimeWide() - r0) / 1000.0;
        frameBytes += smp.bytes;
        packet.clear();
        if (smp.sync) packet.insert(packet.end(), config.begin(), config.end());
        const uint8_t* p = sample.data();
        const uint8_t* end = p + sample.size();
        while (size_t(end - p) >= lengthSize) {  // length-prefixed NAL units to Annex B
            uint32_t n = 0;
            for (unsigned k = 0; k < lengthSize; ++k) n = (n << 8) | *p++;
            if (!n || n > size_t(end - p)) return fail("a NAL unit longer than its sample");
            appendNal(packet, p, n);
            p += n;
        }
        const uint64_t ts = uint64_t(smp.ms * 90.0);  // 90 kHz
        SceAvcdecAu au = {};
        au.pts = {uint32_t(ts >> 32), uint32_t(ts)};
        au.dts = au.pts;
        au.es.pBuf = packet.data();
        au.es.size = uint32_t(packet.size());
        SceAvcdecPicture pic = {};
        pic.size = sizeof(pic);
        pic.frame.pixelType = SCE_AVCDEC_PIXELFORMAT_YUV420_PACKED_RASTER;
        pic.frame.framePitch = pic.frame.frameWidth = pitch;
        pic.frame.frameHeight = padH;
        pic.frame.pPicture[0] = buffers[slot];
        SceAvcdecPicture* pics[] = {&pic};
        SceAvcdecArrayPicture out = {};
        out.numOfElm = 1;
        out.pPicture = pics;
        const uint64_t t0 = sceKernelGetProcessTimeWide();
        const int r = sceAvcdecDecode(&ctrl, &au, &out);
        const double ms = double(sceKernelGetProcessTimeWide() - t0) / 1000.0;
        decodeMs += ms, frameDecodeMs += ms;
        ++decodes;
        if (r < 0) return fail("sceAvcdecDecode", r);
        return out.numOfOutput > 0 ? Picture : NoPicture;
    }

    Decoded fail(const char* what, int code = 0) {
        if (errors++ < 5) SDL_Log("song video: %s: %s 0x%08x (sample %u)", path.c_str(), what, unsigned(code), unsigned(next));
        return NoPicture;
    }

    // Starts again from the key frame at or before sample `s`.
    // Without `flush` the decoder takes the key frame as its next picture (a
    // loop): a flush holds the first picture after it up ~30 ms.
    void seek(size_t s, bool flush = true) {
        auto k = std::upper_bound(keys.begin(), keys.end(), s);
        next = k == keys.begin() ? 0 : *(k - 1);
        if (flush) sceAvcdecDecodeFlush(&ctrl);
        ++seeks;
    }

    ~Impl() {
        prefetch.reset();
        if (decoderOpen) sceAvcdecDeleteDecoder(&ctrl);
        if (library) sceVideodecTermLibrary(kCodec);
        if (decoderMem || buffers[0]) {
            glthread::Direct direct;
            freeVram(decoderMem);
            for (void* b : buffers) freeVram(b);
        }
        if (mp4Open) MP4D_close(&mp4);
        if (file >= 0) sceIoClose(file);
    }
};

// A background image (PNG / JPEG) as one RGBA texture: cropped to 16:9
// (as Clone Hero fills the screen with it) and scaled down to at most
// kImageW x kImageH by averaging, so the draw fits it to the screen exactly.
std::unique_ptr<SongVideo> SongVideo::openImage(const ch::SongFiles& files, const std::string& name) {
    const std::string what = files.path() + (files.package() ? "/" : "") + name;
    const uint64_t t0 = sceKernelGetProcessTimeWide();
    std::string data;
    if (!files.read(name, data, 32u << 20)) {
        SDL_Log("song image: %s: cannot read (or over 32 MB)", what.c_str());
        return nullptr;
    }
    int w = 0, h = 0, comp = 0;
    const auto* bytes = reinterpret_cast<const stbi_uc*>(data.data());
    if (!stbi_info_from_memory(bytes, int(data.size()), &w, &h, &comp) || w < 16 || h < 16 ||
        int64_t(w) * h > kImageMaxPixels) {
        SDL_Log("song image: %s: not a PNG / JPEG the port reads (%dx%d; at most %d pixels)", what.c_str(), w, h, kImageMaxPixels);
        return nullptr;
    }
    const uint64_t tRead = sceKernelGetProcessTimeWide();
    stbi_uc* src = stbi_load_from_memory(bytes, int(data.size()), &w, &h, &comp, 3);
    const uint64_t tDecode = sceKernelGetProcessTimeWide();
    std::string().swap(data);
    if (!src) {
        SDL_Log("song image: %s: %s", what.c_str(), stbi_failure_reason());
        return nullptr;
    }
    // The 16:9 part in the middle.
    int cw = w, ch = int(int64_t(w) * 9 / 16);
    if (ch > h) ch = h, cw = int(int64_t(h) * 16 / 9);
    const int cx = (w - cw) / 2, cy = (h - ch) / 2;
    const int ow = std::min(cw, kImageW), oh = std::min(ch, kImageH);
    std::vector<uint8_t> out(size_t(ow) * size_t(oh) * 4);
    // Each output column's and row's source range, once: 64-bit divides are
    // library calls on the A9, and per pixel they took 0.6 s at 1080p (now
    // ~0.2 s to scale, ~0.5 s to decode such a JPEG; a song with an image
    // loads no venue, which takes longer). Averages by a reciprocal.
    std::vector<int> xs(size_t(ow) + 1), ys(size_t(oh) + 1);
    for (int x = 0; x <= ow; ++x) xs[size_t(x)] = cx + int(int64_t(x) * cw / ow);
    for (int y = 0; y <= oh; ++y) ys[size_t(y)] = cy + int(int64_t(y) * ch / oh);
    uint32_t recip[256];  // 65536 / n, rounded; a box holds at most ~6 x 8 source pixels
    for (uint32_t n = 1; n < 256; ++n) recip[n] = (65536u + n / 2) / n;
    // Source rows are read in order, each summed into a row of totals.
    std::vector<uint32_t> acc(size_t(ow) * 3);
    for (int y = 0; y < oh; ++y) {
        const int y0 = ys[size_t(y)], y1 = std::max(y0 + 1, ys[size_t(y) + 1]);
        std::fill(acc.begin(), acc.end(), 0u);
        for (int sy = y0; sy < y1; ++sy) {
            const stbi_uc* p = src + (size_t(sy) * size_t(w) + size_t(xs[0])) * 3;
            uint32_t* a = acc.data();
            for (int x = 0; x < ow; ++x, a += 3) {
                const int n = std::max(1, xs[size_t(x) + 1] - xs[size_t(x)]);
                for (int k = 0; k < n; ++k, p += 3) a[0] += p[0], a[1] += p[1], a[2] += p[2];
            }
        }
        const uint32_t* a = acc.data();
        uint8_t* o = &out[size_t(y) * size_t(ow) * 4];
        for (int x = 0; x < ow; ++x, a += 3, o += 4) {
            const uint32_t r = recip[std::min((y1 - y0) * std::max(1, xs[size_t(x) + 1] - xs[size_t(x)]), 255)];
            o[0] = uint8_t(std::min(255u, (a[0] * r + 32768) >> 16)), o[1] = uint8_t(std::min(255u, (a[1] * r + 32768) >> 16));
            o[2] = uint8_t(std::min(255u, (a[2] * r + 32768) >> 16)), o[3] = 255;
        }
    }
    stbi_image_free(src);
    const uint64_t tScale = sceKernelGetProcessTimeWide();
    std::unique_ptr<SongVideo> v(new SongVideo());
    v->width_ = ow, v->height_ = oh;
    {
        glthread::Direct direct;
        v->textures_.resize(1);
        glGenTextures(1, v->textures_.data());
        glBindTexture(GL_TEXTURE_2D, v->textures_[0]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    const uint64_t t1 = sceKernelGetProcessTimeWide();
    SDL_Log("song image: %s: %dx%d shown as %dx%d; opened in %.0f ms (read %.0f, decode %.0f, scale %.0f, upload %.0f)", what.c_str(), w,
            h, ow, oh, double(t1 - t0) / 1000.0, double(tRead - t0) / 1000.0, double(tDecode - tRead) / 1000.0,
            double(tScale - tDecode) / 1000.0, double(t1 - tScale) / 1000.0);
    return v;
}

// The backgrounds for songs without one of their own: the videos and images
// in kSharedDir, one at random a song (never the same twice in a row).
std::unique_ptr<SongVideo> SongVideo::openShared() {
    const std::unique_ptr<ch::SongFiles> files = ch::SongFiles::open(kSharedDir);
    if (!files) return nullptr;
    std::vector<std::string> usable;
    for (const std::string& n : files->names()) {
        std::string l = n;
        for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (l[0] == '.') continue;
        for (const char* ext : {".mp4", ".png", ".jpg", ".jpeg"})
            if (l.ends_with(ext)) usable.push_back(n);
    }
    if (usable.empty()) return nullptr;
    static std::string last;
    if (usable.size() > 1) std::erase(usable, last);
    last = usable[size_t(SDL_rand(Sint32(usable.size())))];
    std::string ext = last.substr(last.find_last_of('.'));
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".mp4" ? openMp4(files->path() + last, 0, true) : openImage(*files, last);
}

std::unique_ptr<SongVideo> SongVideo::open(const std::string& songPath) {
    if (auto own = openOwn(songPath)) return own;
    return openShared();
}

std::unique_ptr<SongVideo> SongVideo::openOwn(const std::string& songPath) {
    const std::unique_ptr<ch::SongFiles> files = ch::SongFiles::open(songPath);
    if (!files) return nullptr;
    const double startMs = ch::parseIni(files->iniText()).videoStartMs;
    // An original video the Vita cannot play: say so (the formatter converts it).
    auto original = [&]() -> std::string {
        for (const std::string& n : files->names()) {
            std::string l = n;
            for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (l != "video_vita.mp4" && (l.rfind("video.", 0) == 0 || l.rfind("bg.", 0) == 0)) return n;
        }
        return "";
    };
    auto image = [&]() -> std::unique_ptr<SongVideo> {
        for (const char* name : {"background.png", "background.jpg", "background.jpeg"})
            if (const std::string n = files->find(name); !n.empty()) return openImage(*files, n);
        return nullptr;
    };
    const std::string converted = files->find("video_vita.mp4");
    if (converted.empty() || files->package()) {
        if (!converted.empty())
            SDL_Log("song video: %s: a video inside a .sng is not played: let the formatter unpack the song", songPath.c_str());
        else if (const std::string o = original(); !o.empty())
            SDL_Log("song video: %s%s%s is not played: convert it to video_vita.mp4 with the formatter", songPath.c_str(),
                    files->package() ? "/" : "", o.c_str());
        return image();
    }
    if (auto video = openMp4(songPath + converted, startMs, false)) return video;
    return image();
}

std::unique_ptr<SongVideo> SongVideo::openMp4(const std::string& path, double startMs, bool loop) {
    const uint64_t t0 = sceKernelGetProcessTimeWide();
    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->startMs = startMs;
    impl->file = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (impl->file < 0) return nullptr;
    impl->fileSize = sceIoLseek(impl->file, 0, SCE_SEEK_END);
    if (impl->fileSize <= 0 || !MP4D_open(&impl->mp4, &Impl::read, impl.get(), impl->fileSize)) {
        SDL_Log("song video: %s: not an MP4 file", path.c_str());
        return nullptr;
    }
    impl->mp4Open = true;
    if (!impl->findTrack() || !impl->openDecoder()) return nullptr;
    impl->prefetch = std::make_unique<Prefetch>();
    if (!impl->prefetch->start(impl->file, impl->fileSize, impl->samples.front().offset)) {
        SDL_Log("song video: %s: no reader thread (%s)", path.c_str(), SDL_GetError());
        return nullptr;
    }

    std::unique_ptr<SongVideo> v(new SongVideo());
    v->width_ = int(impl->width), v->height_ = int(impl->height);
    {
        // The shown buffers as textures: vitaGL textures whose GXM texture reads
        // the decoder's YUV 4:2:0 (two planes) and converts it (BT.601).
        glthread::Direct direct;
        v->textures_.resize(kShown);
        glGenTextures(kShown, v->textures_.data());
        for (int i = 0; i < kShown; ++i) {
            glBindTexture(GL_TEXTURE_2D, v->textures_[size_t(i)]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            SceGxmTexture* tex = vglGetGxmTexture(GL_TEXTURE_2D);
            if (int r = sceGxmTextureInitLinear(tex, impl->buffers[i], SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC1, impl->pitch,
                                                impl->padH, 0);
                r < 0) {
                SDL_Log("song video: sceGxmTextureInitLinear: 0x%08x", unsigned(r));
                glDeleteTextures(kShown, v->textures_.data());
                v->textures_.clear();
                return nullptr;
            }
            sceGxmTextureSetMinFilter(tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (loop && impl->samples.size() > 1) {  // the last picture stays as long as an average one
        const double last = impl->samples.back().ms;
        impl->loopMs = last + last / double(impl->samples.size() - 1);
    }
    const Impl& m = *impl;
    SDL_Log("song video: %s: %ux%u, %u pictures (%u key frames), %.1f s, start %+.0f ms; opened in %.0f ms", path.c_str(),
            m.width, m.height, unsigned(m.samples.size()), unsigned(m.keys.size()), m.samples.back().ms / 1000.0, startMs,
            double(sceKernelGetProcessTimeWide() - t0) / 1000.0);
    v->impl_ = std::move(impl);
    return v;
}

SongVideo::~SongVideo() {
    if (!textures_.empty()) {
        glthread::Direct direct;
        glFinish();  // no draw still reads the pictures
        glDeleteTextures(GLsizei(textures_.size()), textures_.data());
    }
    if (impl_) {
        Impl& m = *impl_;
        SDL_Log("song video: closed (%d decodes, %.2f ms each, %d seeks, %d errors, %d not read in time)", m.decodes,
                m.decodes ? m.decodeMs / m.decodes : 0.0, m.seeks, m.errors, m.prefetch ? m.prefetch->misses() : 0);
    }
}

int SongVideo::frame(double songMs, float& u1, float& v1) {
    if (!impl_) {  // a background image: one picture, all of its texture
        u1 = v1 = 1.0f;
        return textures_.empty() ? -1 : 0;
    }
    Impl& m = *impl_;
    u1 = float(m.width) / float(m.pitch), v1 = float(m.height) / float(m.padH);
    double vt = songMs + m.startMs;
    if (m.loopMs > 0) {
        vt = std::fmod(vt, m.loopMs);
        if (vt < 0) vt += m.loopMs;  // before the song's start
    }
    // The last picture due at video time vt.
    const auto due = std::upper_bound(m.samples.begin(), m.samples.end(), vt, [](double t, const Sample& s) { return t < s.ms; });
    if (due == m.samples.begin()) {
        if (m.next > 0) m.seek(0), m.shown = -1;  // a restart before the video's start
        return -1;
    }
    const size_t target = size_t(due - m.samples.begin()) - 1;
    if (m.shown >= 0 && target + 2 < m.shownSample) {  // went back: a restart, or a shared background starting over
        m.seek(target, m.loopMs <= 0);
        if (m.loopMs > 0) m.shownSample = target;  // its last picture stays until the first is there
        else m.shown = -1;
    }
    else if (target >= m.next + kSeekAhead) {
        auto k = std::upper_bound(m.keys.begin(), m.keys.end(), target);
        if (k != m.keys.begin() && *(k - 1) > m.next) m.seek(target);  // far behind: from the last key frame
    }
    const uint64_t f0 = sceKernelGetProcessTimeWide();
    m.frameReadMs = m.frameDecodeMs = 0, m.frameBytes = 0;
    int decoded = 0;
    for (int n = 0; m.next <= target && n < kMaxDecodesPerFrame; ++n, ++decoded) {
        const bool show = m.next == target || n == kMaxDecodesPerFrame - 1;
        const int slot = show ? (m.shown + 1) % kShown : kScratch;
        const Impl::Decoded d = m.decode(m.next, slot);
        if (d == Impl::NotRead) break;  // the reader is behind: the shown picture stays, on next frame
        if (d == Impl::Picture && show) m.shown = slot, m.shownSample = m.next;
        ++m.next;
    }
    if (const double ms = double(sceKernelGetProcessTimeWide() - f0) / 1000.0; ms > 6.0 && periodicReports())
        SDL_Log("song video: slow frame at song %.2f s: %.1f ms, %d picture(s), %u KB, read %.1f ms, decode %.1f ms", songMs / 1000.0, ms,
                decoded, unsigned(m.frameBytes / 1024), m.frameReadMs, m.frameDecodeMs);
    if (vt < m.statsAtMs) m.statsAtMs = vt;
    if (vt - m.statsAtMs >= 10000) {
        if (m.decodes && periodicReports())
            SDL_Log("song video: %d decodes, %.2f ms each, %d seeks, %d not read in time", m.decodes, m.decodeMs / m.decodes, m.seeks,
                    m.prefetch->misses());
        m.statsAtMs = vt;
    }
    return m.shown;
}

}  // namespace vita
