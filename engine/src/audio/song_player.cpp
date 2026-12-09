// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "audio/song_player.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>

namespace {
constexpr double kSnapSeconds = 0.030;   // clock error that makes the clock jump instead of slew
constexpr double kSlew = 0.1;            // share of the clock error corrected per callback
constexpr double kStallSeconds = 0.100;  // the clock runs at most this long past the last callback
constexpr double kRampSeconds = 0.010;   // gain ramp: 0 -> 1 in 10 ms
}  // namespace

std::unique_ptr<SongPlayer> SongPlayer::create(MsvSource source, Kind kind, bool withDevice, std::string& error) {
    std::unique_ptr<SongPlayer> p(new SongPlayer());
    if (!p->stream_.open(std::move(source), error)) return nullptr;
    p->kind_ = kind;
    const int n = p->stream_.channels();
    for (int k = 0; k < n; ++k) {
        if (n == 6) {
            // guitar L/R, song L/R, rhythm L/R [C: docs/ps2-survey.md]
            p->stemOf_[k] = k / 2;
            p->sideOf_[k] = k & 1;
        } else if (n == 1) {
            p->stemOf_[k] = Song;
            p->sideOf_[k] = 2;
        } else {
            // previews and other streams: plain stereo (odd extra channels go to both sides)
            p->stemOf_[k] = Song;
            p->sideOf_[k] = (k == n - 1 && n % 2) ? 2 : (k & 1);
        }
    }
    p->ring_.assign(kRingFrames * size_t(n), 0);
    p->fillBuf_.assign(kFillFrames * size_t(n), 0);
    p->rampStep_ = float(1.0 / (kRampSeconds * p->stream_.rate()));
    p->updateTargets();
    for (int s = 0; s < kStems; ++s) p->current_[s] = p->target_[s].load();
    if (withDevice && !p->openDevice(error)) return nullptr;
    return p;
}

bool SongPlayer::openDevice(std::string& error) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        error = std::string("SDL audio: ") + SDL_GetError();
        return false;
    }
    sdlInit_ = true;
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, stream_.rate()};
    sdl_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SongPlayer::onGet, this);
    if (!sdl_) {
        error = std::string("SDL audio device: ") + SDL_GetError();
        return false;
    }
    SDL_AudioSpec dev{};
    int frames = 0;
    if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(sdl_), &dev, &frames) && dev.freq > 0)
        latencyFrames_ = int(int64_t(frames) * stream_.rate() / dev.freq);
    SDL_Log("song audio: device %d Hz, %d-frame buffer (%.1f ms); source %d Hz, %d ch", dev.freq, frames,
            dev.freq > 0 ? frames * 1000.0 / dev.freq : 0.0, stream_.rate(), stream_.channels());
    mixBuf_.assign(2 * 1024, 0.f);
    device_ = true;
    return true;
}

SongPlayer::~SongPlayer() {
    if (sdl_) SDL_DestroyAudioStream(sdl_);  // stops the callbacks
    stopWorker();
    if (sdlInit_) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

// ---------------------------------------------------------------------------------------------
// Decoding (worker thread, or the caller of render()).

bool SongPlayer::fillOnce() {
    if (eof_.load(std::memory_order_relaxed)) return false;
    const size_t nch = size_t(stream_.channels());
    const uint64_t w = written_.load(std::memory_order_relaxed);
    const uint64_t r = readPos_.load(std::memory_order_acquire);
    if (kRingFrames - (w - r) < kFillFrames) return false;
    size_t n = 0;
    try {
        n = stream_.read(fillBuf_.data(), kFillFrames);
    } catch (const std::exception& e) {
        SDL_Log("song audio: read failed, stopping the stream: %s", e.what());
        n = 0;
    }
    const size_t at = size_t(w % kRingFrames);
    const size_t first = std::min(n, kRingFrames - at);
    std::memcpy(ring_.data() + at * nch, fillBuf_.data(), first * nch * sizeof(int16_t));
    std::memcpy(ring_.data(), fillBuf_.data() + first * nch, (n - first) * nch * sizeof(int16_t));
    written_.store(w + n, std::memory_order_release);
    if (n < kFillFrames) eof_.store(true, std::memory_order_release);
    return n > 0;
}

void SongPlayer::startWorker() {
    running_ = true;
    worker_ = std::thread([this] {
        while (running_.load()) {
            if (!fillOnce()) {
                std::unique_lock l(wakeMutex_);
                wake_.wait_for(l, std::chrono::milliseconds(5));
            }
        }
    });
}

void SongPlayer::stopWorker() {
    if (!worker_.joinable()) return;
    running_ = false;
    wake_.notify_all();
    worker_.join();
}

// ---------------------------------------------------------------------------------------------
// Mixing (audio callback, or render()).

void SongPlayer::updateTargets() {
    const float m = master_.load();
    const float g = muted_.load() ? 0.f : guitarGain_.load();
    target_[Guitar] = m * g;
    target_[Song] = m * bandGain_.load();
    target_[Rhythm] = m * bandGain_.load();
}

size_t SongPlayer::mix(float* out, size_t frames) {
    const size_t nch = size_t(stream_.channels());
    const uint64_t r = readPos_.load(std::memory_order_relaxed);
    const uint64_t w = written_.load(std::memory_order_acquire);
    const size_t n = size_t(std::min<uint64_t>(frames, w - r));
    float target[kStems];
    for (int s = 0; s < kStems; ++s) target[s] = target_[s].load(std::memory_order_relaxed);
    constexpr float kScale = 1.f / 32768.f;
    for (size_t i = 0; i < n; ++i) {
        for (int s = 0; s < kStems; ++s) {
            float& c = current_[s];
            if (c != target[s]) c = c < target[s] ? std::min(c + rampStep_, target[s]) : std::max(c - rampStep_, target[s]);
        }
        const int16_t* f = ring_.data() + size_t((r + i) % kRingFrames) * nch;
        float l = 0.f, rr = 0.f;
        for (size_t k = 0; k < nch; ++k) {
            const float v = float(f[k]) * kScale * current_[stemOf_[k]];
            if (sideOf_[k] != 1) l += v;
            if (sideOf_[k] != 0) rr += v;
        }
        out[2 * i] = l;
        out[2 * i + 1] = rr;
    }
    readPos_.store(r + n, std::memory_order_release);
    return n;
}

void SDLCALL SongPlayer::onGet(void* userdata, SDL_AudioStream*, int additional, int) {
    static_cast<SongPlayer*>(userdata)->feed(additional);
}

void SongPlayer::feed(int additionalBytes) {
    constexpr int kFrameBytes = 2 * int(sizeof(float));
    size_t want = additionalBytes > 0 ? size_t(additionalBytes / kFrameBytes) : 0;
    while (want > 0) {
        const size_t n = mix(mixBuf_.data(), std::min(want, mixBuf_.size() / 2));
        if (n == 0) {
            if (eof_.load(std::memory_order_acquire) && readPos_.load() == written_.load()) drain_ += want;
            break;
        }
        SDL_PutAudioStreamData(sdl_, mixBuf_.data(), int(n * kFrameBytes));
        put_ += n;
        want -= n;
    }
    wake_.notify_one();

    const int queuedBytes = SDL_GetAudioStreamQueued(sdl_);
    const uint64_t queued = queuedBytes > 0 ? uint64_t(queuedBytes / kFrameBytes) : 0;
    const double e = double(startSample_) + double(put_ + drain_) - double(queued) - double(latencyFrames_);
    const int64_t now = int64_t(SDL_GetTicksNS());
    std::lock_guard l(clockMutex_);
    if (playing_) anchor(std::max(e, double(startSample_)), now);
    if (e >= double(stream_.samples())) finished_ = true;
}

size_t SongPlayer::render(float* out, size_t frames) {
    if (device_) return 0;
    size_t done = 0;
    while (done < frames) {
        const size_t n = mix(out + 2 * done, frames - done);
        done += n;
        put_ += n;
        if (n == 0 && !fillOnce() && eof_.load()) break;
    }
    if (eof_.load() && readPos_.load() == written_.load()) finished_ = true;
    return done;
}

// ---------------------------------------------------------------------------------------------
// Control (game thread).

bool SongPlayer::play(double atMs) {
    if (device_) SDL_PauseAudioStreamDevice(sdl_);
    stopWorker();
    if (sdl_) SDL_LockAudioStream(sdl_);
    const uint64_t sample = uint64_t(std::max(0.0, atMs) * stream_.rate() / 1000.0 + 0.5);
    stream_.seek(sample);
    written_ = 0;
    readPos_ = 0;
    eof_ = false;
    startSample_ = stream_.position();
    put_ = drain_ = 0;
    finished_ = false;
    updateTargets();
    for (int s = 0; s < kStems; ++s) current_[s] = startSample_ > 0 ? 0.f : target_[s].load();  // fade in mid-song
    if (sdl_) SDL_ClearAudioStream(sdl_);
    {
        std::lock_guard l(clockMutex_);
        playing_ = true;
        anchored_ = false;
        holdPos_ = lastOut_ = double(startSample_);
    }
    if (sdl_) SDL_UnlockAudioStream(sdl_);
    if (!device_) return true;
    while (fillOnce() && written_.load() < kRingFrames / 4) {
    }  // ~0.5 s ready before the device starts
    startWorker();
    if (!SDL_ResumeAudioStreamDevice(sdl_)) {
        SDL_Log("song audio: resume failed: %s", SDL_GetError());
        return false;
    }
    return true;
}

void SongPlayer::pause(bool paused) {
    if (!device_) return;
    std::unique_lock l(clockMutex_);
    if (paused == !playing_) return;
    if (paused) {
        holdPos_ = std::max(rawPosition(int64_t(SDL_GetTicksNS())), lastOut_);
        playing_ = false;
        l.unlock();
        SDL_PauseAudioStreamDevice(sdl_);
    } else {
        playing_ = true;
        anchored_ = false;  // hold at holdPos_ until the device calls back
        l.unlock();
        SDL_ResumeAudioStreamDevice(sdl_);
    }
}

void SongPlayer::stop() {
    if (device_) SDL_PauseAudioStreamDevice(sdl_);
    stopWorker();
    std::lock_guard l(clockMutex_);
    if (playing_) holdPos_ = std::max(rawPosition(int64_t(SDL_GetTicksNS())), lastOut_);
    playing_ = false;
}

void SongPlayer::setGuitarMuted(bool muted) {
    muted_ = muted;
    updateTargets();
}

void SongPlayer::setVolumes(float guitarDb, float bandDb) {
    guitarGain_ = std::pow(10.f, guitarDb / 20.f);
    bandGain_ = std::pow(10.f, bandDb / 20.f);
    updateTargets();
}

void SongPlayer::setMasterVolume(float v) {
    master_ = std::clamp(v, 0.f, 1.f);
    updateTargets();
}

// ---------------------------------------------------------------------------------------------
// Clock.

void SongPlayer::anchor(double e, int64_t nowNs) {
    const double rate = stream_.rate();
    if (!anchored_) {
        // Start the clock only once a callback shows progress: the first callbacks after a (re)start
        // fill the device's buffers before it plays, and anchoring then runs the clock ~1 buffer early.
        if (e <= holdPos_) return;
        refPos_ = e;
        refNs_ = nowNs;
        anchored_ = true;
    } else {
        const double predicted = refPos_ + double(nowNs - refNs_) * rate * 1e-9;
        const double err = e - predicted;
        refPos_ = std::fabs(err) > kSnapSeconds * rate ? e : predicted + kSlew * err;
        refNs_ = nowNs;
    }
    lastE_ = e;
    lastENs_ = nowNs;
}

double SongPlayer::rawPosition(int64_t nowNs) const {
    if (!playing_ || !anchored_) return holdPos_;
    const double rate = stream_.rate();
    double p = refPos_ + double(nowNs - refNs_) * rate * 1e-9;
    const double sinceE = std::min(double(nowNs - lastENs_) * 1e-9, kStallSeconds);
    p = std::min(p, lastE_ + (sinceE + 0.010) * rate);
    return std::min(p, double(stream_.samples()));
}

double SongPlayer::positionMs() const {
    const double rate = stream_.rate();
    if (!device_) return double(startSample_ + put_) * 1000.0 / rate;
    std::lock_guard l(clockMutex_);
    const double p = std::max(rawPosition(int64_t(SDL_GetTicksNS())), lastOut_);
    lastOut_ = p;
    return p * 1000.0 / rate;
}

double SongPlayer::lengthMs() const { return double(stream_.samples()) * 1000.0 / stream_.rate(); }

bool SongPlayer::finished() const {
    if (!finished_.load()) return false;
    if (!device_) return true;
    // Everything has been played out; report it once the clock has reached the end too.
    std::lock_guard l(clockMutex_);
    return rawPosition(int64_t(SDL_GetTicksNS())) >= double(stream_.samples()) - 0.5;
}
