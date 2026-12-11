// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: gd04's Sfx (voices, busses,
// stats) on the PS2's sounds: SOUNDS/SFX.WAD's VAGp samples and MSVp streams instead of XMA .wav
// paks and FSB banks.
#include "audio/sfx.h"

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>

#include "audio/adpcm.h"
#include "audio/audio_device.h"
#include "audio/msv.h"
#include "audio/sound_buss.h"
#include "data/disc.h"
#include "data/qbkey.h"

namespace {

constexpr const char* kWad = "SOUNDS/SFX.WAD";

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]); }

// A VAGp file (0x30-byte big-endian header: "VAGp", version, 0, data bytes at 0x0C, rate at 0x10,
// name[16] at 0x20; then 16-byte PS-ADPCM frames) at `at` in the WAD: its samples, and where the
// next file may start (the data rounded up to 16) [C: SFX.WAD, tools/ps2/sfxwad.py].
// A stereo sound's right channel is the next VAGp, a frame or so of padding after the left
// one's data (16 bytes in UI_Sound_01) [C: SFX.WAD]: looked for in the next 4 KB.
// `out`: its ADPCM frames, up to the one flagged as its end.
bool readVag(const Disc& disc, uint64_t at, Bytes& out, uint64_t& next, bool search) {
    uint8_t h[0x30];
    disc.readRange(kWad, at, h, sizeof h);
    if (search && std::memcmp(h, "VAGp", 4) != 0) {
        uint8_t win[4096];
        disc.readRange(kWad, at, win, sizeof win);
        size_t o = 16;
        while (o + 4 <= sizeof win && std::memcmp(win + o, "VAGp", 4) != 0) o += 16;
        if (o + 4 > sizeof win) return false;
        at += o;
        disc.readRange(kWad, at, h, sizeof h);
    }
    if (std::memcmp(h, "VAGp", 4) != 0) return false;
    const uint32_t bytes = be32(h + 0x0C);
    if (bytes > (64u << 20)) return false;
    out.resize(bytes / psadpcm::kFrameBytes * psadpcm::kFrameBytes);
    if (!out.empty()) disc.readRange(kWad, at + 0x30, out.data(), out.size());
    for (size_t o = 0; o < out.size(); o += psadpcm::kFrameBytes)
        if (out[o + 1] & 1) {  // the frame flagged as the sound's end [C: VAG convention]
            out.resize(o + psadpcm::kFrameBytes);
            break;
        }
    next = at + 0x30 + ((uint64_t(bytes) + 15) & ~uint64_t(15));
    return true;
}

// GD04_FRAMELOG: sound work on the game thread that takes long enough to lose a picture.
struct SlowLog {
    const char* what;
    uint64_t t0 = SDL_GetTicksNS();
    ~SlowLog() {
        static const bool on = SDL_getenv("GD04_FRAMELOG") != nullptr;
        if (const uint64_t ns = SDL_GetTicksNS() - t0; on && ns > 2'000'000) SDL_Log("slow sound: %s %.1f ms", what, double(ns) / 1e6);
    }
};

}  // namespace

Sfx::~Sfx() { close(); }

bool Sfx::open(std::string& error) {
    // Its own logical device, or the gd-engine-core output (audiodev::openFx).
    device_ = audiodev::openFx(error);
    const SDL_AudioSpec src{SDL_AUDIO_S16, 1, 11025};
    while (device_ && pool_.size() < kPool) {
        SDL_AudioStream* s = SDL_CreateAudioStream(&src, nullptr);
        if (!s) break;
        if (!audiodev::bindFx(s)) {
            SDL_DestroyAudioStream(s);
            break;
        }
        pool_.push_back(s);
    }
    return device_;
}

void Sfx::close() {
    stopAll();
    stopWorker();
    for (SDL_AudioStream* s : pool_) audiodev::unbindFx(s), SDL_DestroyAudioStream(s);
    pool_.clear();
    if (device_) audiodev::closeFx();
    device_ = false;
}

void Sfx::addPak(const Disc&, const std::string& pakPath) {
    static bool said = false;
    if (!said) SDL_Log("sfx: %s: no .wav paks on the PS2 (its sounds are SOUNDS/SFX.WAD, AddSfxHeader)", pakPath.c_str());
    said = true;
}

void Sfx::addFsb(const Disc&, const std::string& fsbPath, const std::string&) {
    static bool said = false;
    if (!said) SDL_Log("sfx: %s: no FSB banks on the PS2 (its streams are MSVp files)", fsbPath.c_str());
    said = true;
}

void Sfx::addWad(const Disc& disc, uint32_t name, int rate, bool stereo, uint64_t start, uint32_t) {
    auto en = std::make_shared<Entry>();
    en->disc = &disc, en->start = start, en->rate = rate > 0 ? rate : 11025, en->channels = stereo ? 2 : 1;
    entries_[name] = std::move(en);
}

bool Sfx::load(Entry& e) {
    if (e.bytes()) return true;
    try {
        uint64_t next = e.start;
        for (int c = 0; c < e.channels; ++c)
            if (!readVag(*e.disc, next, e.adpcm[c], next, c > 0)) {
                SDL_Log("sfx: %s at %llu: no VAGp sound there", kWad, static_cast<unsigned long long>(next));
                return e.bad = true, false;
            }
        if (e.channels == 2) {
            const size_t n = std::min(e.adpcm[0].size(), e.adpcm[1].size());
            e.adpcm[0].resize(n), e.adpcm[1].resize(n);
        }
    } catch (const std::exception& ex) {
        SDL_Log("sfx: %s at %llu: %s", kWad, static_cast<unsigned long long>(e.start), ex.what());
        return e.bad = true, false;
    }
    if (!e.adpcm[0].empty()) return true;
    return e.bad = true, false;
}

// ---------------------------------------------------------------------------------------------
// The worker: each played sound's samples, read (the first time) and decoded into its stream.

void Sfx::work() {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock l(queueMutex_);
            wake_.wait(l, [this] { return quit_ || !queue_.empty(); });
            if (quit_) return;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        fill(*job);
        job->done = true;
    }
}

void Sfx::fill(Job& job) {
    Entry& e = *job.entry;
    const bool fresh = e.bytes() == 0;
    if (e.bad || !load(e)) return;
    e.lastUse = ++useClock_;
    if (fresh) {
        cached_.push_back(job.entry);
        cachedBytes_ += e.bytes();
        while (cachedBytes_ > kCacheBytes && cached_.size() > 1) {
            auto old = std::min_element(cached_.begin(), cached_.end(), [](const auto& a, const auto& b) { return a->lastUse < b->lastUse; });
            cachedBytes_ -= (*old)->bytes();
            (*old)->adpcm[0] = {}, (*old)->adpcm[1] = {};
            cached_.erase(old);
        }
    }
    job.ok = true;
    constexpr size_t kFrames = 128;  // ADPCM frames at a time: the first samples are there at once
    int16_t pcm[kFrames * psadpcm::kFrameSamples * 2];
    psadpcm::State st[2];
    const size_t total = e.adpcm[0].size() / psadpcm::kFrameBytes, ch = size_t(e.channels);
    for (size_t f = 0; f < total;) {
        const size_t n = std::min(kFrames, total - f);
        for (size_t i = 0; i < n; ++i)
            for (size_t c = 0; c < ch; ++c)
                psadpcm::decodeFrame(e.adpcm[c].data() + (f + i) * psadpcm::kFrameBytes, st[c], pcm + i * psadpcm::kFrameSamples * ch + c, ch);
        f += n;
        std::lock_guard l(job.m);
        if (job.cancelled) return;
        if (!SDL_PutAudioStreamData(job.stream, pcm, int(n * psadpcm::kFrameSamples * ch * sizeof(int16_t)))) job.lost = true;
        if (f == total) SDL_FlushAudioStream(job.stream);
    }
}

SDL_AudioStream* Sfx::takeStream(const SDL_AudioSpec& src, bool& bound) {
    while (!pool_.empty()) {
        SDL_AudioStream* s = pool_.back();
        pool_.pop_back();
        if (bound = SDL_SetAudioStreamFormat(s, &src, nullptr); bound) return s;
        audiodev::unbindFx(s), SDL_DestroyAudioStream(s);
    }
    SDL_AudioStream* s = SDL_CreateAudioStream(&src, nullptr);
    // Bound first: a stream made without an output format holds nothing until it has one.
    bound = s && audiodev::bindFx(s);
    return s;
}

// A bound stream nothing fills any more (its voice ended).
void Sfx::giveStream(SDL_AudioStream* s) {
    if (pool_.size() < 2 * kPool && SDL_ClearAudioStream(s)) return pool_.push_back(s);
    audiodev::unbindFx(s), SDL_DestroyAudioStream(s);
}

void Sfx::stopWorker() {
    if (!worker_.joinable()) return;
    {
        std::lock_guard l(queueMutex_);
        quit_ = true;
        queue_.clear();
    }
    wake_.notify_all();
    worker_.join();
    quit_ = false;
}

uint32_t Sfx::play(uint32_t sample, float volume, float pitch, uint32_t buss) {
    const SlowLog slow{"play"};
    // GD04_SFXLOG=1: every sound asked for (development aid).
    static const bool log = SDL_getenv("GD04_SFXLOG") != nullptr;
    if (log) SDL_Log("sfx: play %s (%s)", qbkey::name(sample).c_str(), entries_.count(sample) ? "found" : "unknown");
    auto it = entries_.find(sample);
    if (it == entries_.end()) {
        ++stats_.unknown;
        return 0;
    }
    Entry& e = *it->second;
    if (e.bad) return 0;
    ++stats_.plays;
    const uint32_t id = nextVoice_++;
    if (!device_) return id;
    SDL_AudioSpec src{SDL_AUDIO_S16, e.channels, e.rate};
    bool bound = false;
    SDL_AudioStream* s = takeStream(src, bound);
    if (!s) return 0;
    // The voice's level: its own volume and pitch times its buss's (audio/sound_buss.h).
    Voice voice;
    voice.id = id, voice.stream = s, voice.sample = sample, voice.buss = buss;
    voice.bussIndex = soundBusses().index(buss);
    voice.volume = volume, voice.pitch = pitch > 0 ? pitch : 1;
    applyBuss(voice);
    if (!bound) ++stats_.lost;
    auto job = std::make_shared<Job>();
    job->entry = it->second, job->stream = s;
    voice.job = job;
    if (!worker_.joinable()) worker_ = std::thread([this] { work(); });
    {
        std::lock_guard l(queueMutex_);
        queue_.push_back(std::move(job));
    }
    wake_.notify_one();
    if (log) SDL_Log("sfx:   %d Hz, %d ch, volume %.2f, bound %d", e.rate, e.channels, double(volume), int(bound));
    if (audiodev::dumpEnabled())
        SDL_Log("audiodump: sfx %s at frame %lld, wall %.0f ms, volume %.2f, buss %s %.1f dB", qbkey::name(sample).c_str(), audiodev::dumpFrames(1),
                double(SDL_GetTicksNS()) / 1e6, double(volume), qbkey::name(buss).c_str(),
                20.0 * std::log10(std::max(1e-5f, soundBusses().gainAt(voice.bussIndex))));
    voices_.push_back(std::move(voice));
    return id;
}

uint32_t Sfx::playStream(const Disc& disc, const std::string& path, float volume, uint32_t buss, uint32_t sample) {
    const SlowLog slow{"playStream"};
    auto msv = std::make_shared<MsvStream>();
    std::string err;
    const auto size = disc.size(path);
    MsvSource src;
    src.name = path;
    src.size = size.value_or(0);
    src.read = [&disc, path](uint64_t offset, void* dst, size_t n) { disc.readRange(path, offset, dst, n); };
    if (!size || !msv->open(std::move(src), err)) {
        SDL_Log("sfx: stream %s: %s", path.c_str(), size ? err.c_str() : "not on the disc");
        ++stats_.failures;
        return 0;
    }
    ++stats_.plays;
    const uint32_t id = nextVoice_++;
    if (!device_) return id;
    SDL_AudioSpec spec{SDL_AUDIO_S16, msv->channels(), msv->rate()};
    bool bound = false;
    SDL_AudioStream* s = takeStream(spec, bound);
    if (!s) return 0;
    Voice voice;
    voice.id = id, voice.stream = s, voice.sample = sample, voice.buss = buss;
    voice.bussIndex = soundBusses().index(buss);
    voice.volume = volume, voice.msv = std::move(msv);
    applyBuss(voice);
    if (!bound) ++stats_.lost;
    { const SlowLog slowFeed{"playStream first feed"}; feed(voice); }
    SDL_Log("sfx: stream %s (%d ch, %d Hz, %.1f s) on %s", path.c_str(), voice.msv ? voice.msv->channels() : 0, spec.freq,
            voice.msv ? double(voice.msv->samples()) / double(spec.freq) : 0.0, qbkey::name(buss).c_str());
    voices_.push_back(std::move(voice));
    return id;
}

// A stream's voice is kept about half a second ahead of the device; the rest stays on the disc.
void Sfx::feed(Voice& v) {
    if (!v.msv) return;
    const int ch = v.msv->channels();
    const int ahead = v.msv->rate() / 2 * ch * int(sizeof(int16_t));
    int16_t buf[4096];
    const size_t frames = sizeof buf / sizeof buf[0] / size_t(ch);
    try {
        while (SDL_GetAudioStreamQueued(v.stream) < ahead && !v.msv->eof()) {
            const size_t n = v.msv->read(buf, frames);
            if (!n) break;
            SDL_PutAudioStreamData(v.stream, buf, int(n * size_t(ch) * sizeof(int16_t)));
        }
    } catch (const std::exception& ex) {
        SDL_Log("sfx: stream: %s", ex.what());
        ++stats_.failures;
        v.msv.reset();
        SDL_FlushAudioStream(v.stream);
        return;
    }
    if (v.msv->eof()) {
        SDL_FlushAudioStream(v.stream);
        v.msv.reset();
    }
}

bool Sfx::sounding(const Voice& v) { return v.coming() || SDL_GetAudioStreamAvailable(v.stream) > 0; }

void Sfx::silence(Voice& v) {
    if (v.job) {
        std::lock_guard l(v.job->m);
        v.job->cancelled = true;
    }
    v.job.reset();
    v.msv.reset();
    SDL_ClearAudioStream(v.stream);
}

bool Sfx::playing(uint32_t voice) const {
    for (const Voice& v : voices_)
        if (v.id == voice) return sounding(v);
    return false;
}

void Sfx::stop(uint32_t voice) {
    for (Voice& v : voices_)
        if (v.id == voice) silence(v);
}

void Sfx::stopSample(uint32_t sample) {
    for (Voice& v : voices_)
        if (v.sample == sample) silence(v);
}

bool Sfx::samplePlaying(uint32_t sample) const {
    for (const Voice& v : voices_)
        if (v.sample == sample && (v.paused || sounding(v))) return true;
    return false;
}

void Sfx::stopBuss(uint32_t buss) {
    int cleared = 0, under = 0;  // GD04_SFXLOG: development aid
    for (Voice& v : voices_)
        if (buss && soundBusses().under(v.buss, buss)) {
            const bool audible = sounding(v);
            silence(v);
            ++under, cleared += audible ? 1 : 0;
        }
    static const bool log = SDL_getenv("GD04_SFXLOG") != nullptr;
    if (log) SDL_Log("sfx: stopBuss %s (%d voices under, %d were audible; %zu total voices)", qbkey::name(buss).c_str(), under, cleared, voices_.size());
}

void Sfx::pauseBuss(uint32_t buss, bool paused) {
    for (Voice& v : voices_) {
        if (!buss || !soundBusses().under(v.buss, buss) || v.paused == paused) continue;
        v.paused = paused;
        if (paused) audiodev::unbindFx(v.stream);
        else if (device_) audiodev::bindFx(v.stream);
    }
}

void Sfx::stopAll() {
    for (Voice& v : voices_) silence(v), audiodev::unbindFx(v.stream), SDL_DestroyAudioStream(v.stream);
    voices_.clear();
}

void Sfx::applyBuss(Voice& v) {
    const SoundBusses& sb = soundBusses();
    const float gain = std::max(0.0f, v.volume * sb.gainAt(v.bussIndex));
    const float pr = sb.pitchAt(v.bussIndex);
    const float ratio = std::clamp(v.pitch * (pr > 0 ? pr : 0.01f), 0.01f, 100.0f);
    if (gain != v.gainSet) SDL_SetAudioStreamGain(v.stream, gain), v.gainSet = gain;
    if (ratio != v.ratioSet) SDL_SetAudioStreamFrequencyRatio(v.stream, ratio), v.ratioSet = ratio;
}

void Sfx::update() {
    const SlowLog slow{"update"};
    for (Voice& v : voices_) {
        applyBuss(v);  // the busses' fades
        if (!v.paused) feed(v);
        if (v.job && v.job->done) {
            ++(v.job->ok ? stats_.decoded : stats_.failures);
            if (v.job->lost) ++stats_.lost;
            v.job.reset();
        }
    }
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
                                 [this](const Voice& v) {
                                     if (v.paused || sounding(v)) return false;
                                     giveStream(v.stream);
                                     return true;
                                 }),
                  voices_.end());
}

bool Sfx::pcm(uint32_t sample, std::vector<float>& out, int& rate, int& channels) {
    auto it = entries_.find(sample);
    if (it == entries_.end()) return false;
    Entry e;  // its own copy: the worker owns the other's data
    e.disc = it->second->disc, e.start = it->second->start, e.rate = it->second->rate, e.channels = it->second->channels;
    if (!load(e)) return false;
    const size_t frames = e.adpcm[0].size() / psadpcm::kFrameBytes, ch = size_t(e.channels);
    std::vector<int16_t> s(frames * psadpcm::kFrameSamples * ch);
    for (size_t c = 0; c < ch; ++c) {
        psadpcm::State st;
        for (size_t f = 0; f < frames; ++f)
            psadpcm::decodeFrame(e.adpcm[c].data() + f * psadpcm::kFrameBytes, st, s.data() + f * psadpcm::kFrameSamples * ch + c, ch);
    }
    out.resize(s.size());
    for (size_t i = 0; i < s.size(); ++i) out[i] = float(s[i]) / 32768.0f;
    rate = e.rate, channels = e.channels;
    return true;
}
