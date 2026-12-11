// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// SongAudio's implementation (internal: the game uses song_audio.h).
//
// Pipeline: a worker thread decodes the MSVp stream (Disc::readRange, 32 KB per channel at a time)
// into a ring of ~2 s of 16-bit multichannel frames (6 ch: 786 KB). The SDL audio stream's get
// callback pulls frames from the ring, mixes the stems to float stereo with the current gains
// (ramped over 10 ms, so a guitar mute does not click) and puts exactly what SDL asks for; SDL
// resamples 33,075 Hz to the device rate. Mixing at the callback keeps mute/volume latency to the
// device buffer. Underruns put nothing (SDL plays silence) and the clock stalls with the song.
//
// Clock (positionMs), in source samples:
//   at every callback, after putting:  E = start + put - queued - deviceLatency
//     put     = frames we have put into the stream since play()
//     queued  = frames still in the SDL stream (SDL_GetAudioStreamQueued; not yet converted)
//     deviceLatency = one device buffer (SDL_GetAudioDeviceFormat's sample_frames, in source
//               frames): the buffer handed to the device just before this callback is the one
//               starting to sound now.
//   Between callbacks a linear clock runs at real time (SDL_GetTicksNS) from a reference point;
//   each callback pulls the reference 10% of the way toward E (jumps if off by > 30 ms), so callback
//   jitter does not show and device/clock drift is followed. The result is clamped to at most
//   110 ms past the last E (a stalled device stops the clock), to the song length, and made
//   monotonic. Accuracy: the rate is exact (locked to the device by the feedback); the absolute
//   offset is uncertain by about one device buffer plus whatever the OS/driver adds after SDL
//   (PulseAudio/PipeWire/WASAPI: typically 10-40 ms, constant for a session); the game's audio
//   calibration absorbs the constant part. SDL's resampler holds a few frames (< 1 ms) not counted.
#pragma once

#include <SDL3/SDL.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio/msv.h"
#include "audio/song_audio.h"

class Disc;

// MUSIC/<X>/<QB key of songId>.IMF (Song) or .ISF (Preview) as a stream source reading from `disc`.
bool songAudioSource(const Disc& disc, const std::string& songId, SongAudio::Kind kind, MsvSource& src, std::string& error);

class SongPlayer final : public SongAudio {
public:
    // withDevice = false: no SDL device; render() produces the mixed output (tests).
    static std::unique_ptr<SongPlayer> create(MsvSource source, Kind kind, bool withDevice, std::string& error);
    ~SongPlayer() override;

    bool play(double atMs) override;
    void pause(bool paused) override;
    void stop() override;
    double positionMs() const override;
    double lengthMs() const override;
    bool finished() const override;
    void setGuitarMuted(bool muted) override;
    void setVolumes(float guitarDb, float bandDb) override;
    void setMasterVolume(float v) override;

    // Headless only: the next `frames` stereo float frames of the mix (after play()). Fewer at the end.
    size_t render(float* out, size_t frames);

    int rate() const { return stream_.rate(); }
    int channels() const { return stream_.channels(); }
    // Device buffer, in source frames (0 without a device).
    int deviceLatencyFrames() const { return latencyFrames_; }

private:
    enum Stem { Guitar, Song, Rhythm, kStems };
    static constexpr size_t kRingFrames = 1 << 16;  // ~2 s at 33 kHz
    static constexpr size_t kFillFrames = 4096;

    SongPlayer() = default;
    bool openDevice(std::string& error);
    static void SDLCALL onGet(void* userdata, SDL_AudioStream* stream, int additional, int total);
    void feed(int additionalBytes);
    size_t mix(float* out, size_t frames);
    bool fillOnce();  // decodes one block into the ring; false when full or at the end
    void startWorker();
    void stopWorker();
    void updateTargets();
    double rawPosition(int64_t nowNs) const;  // samples; clockMutex_ held
    void anchor(double e, int64_t nowNs);     // clockMutex_ held

    MsvStream stream_;
    Kind kind_ = Kind::Song;
    int stemOf_[MsvStream::kMaxChannels] = {};
    int sideOf_[MsvStream::kMaxChannels] = {};  // 0 left, 1 right, 2 both

    // Ring (single producer: worker or render(); single consumer: callback or render()).
    std::vector<int16_t> ring_;
    std::atomic<uint64_t> written_{0}, readPos_{0};
    std::atomic<bool> eof_{false};
    std::vector<int16_t> fillBuf_;

    std::thread worker_;
    std::atomic<bool> running_{false};
    std::mutex wakeMutex_;
    std::condition_variable wake_;

    // Gains (linear). Targets set by the game thread; current values ramped by the mixer.
    std::atomic<float> guitarGain_{1.f}, bandGain_{1.f}, master_{1.f};
    std::atomic<bool> muted_{false};
    std::atomic<float> target_[kStems];
    float current_[kStems] = {1.f, 1.f, 1.f};
    float rampStep_ = 0.f;
    std::vector<float> mixBuf_;

    // Device.
    bool device_ = false;
    bool sdlInit_ = false;
    SDL_AudioStream* sdl_ = nullptr;
    int latencyFrames_ = 0;

    // Playback counters (callback side).
    uint64_t startSample_ = 0;
    uint64_t put_ = 0;    // frames put since play()
    uint64_t drain_ = 0;  // silence frames SDL asked for after the end (lets the clock reach the end)

    // Clock (clockMutex_).
    mutable std::mutex clockMutex_;
    bool playing_ = false;
    bool anchored_ = false;
    double holdPos_ = 0;  // returned while not playing or before the first anchor
    double refPos_ = 0;
    int64_t refNs_ = 0;
    double lastE_ = 0;
    int64_t lastENs_ = 0;
    mutable double lastOut_ = 0;
    std::atomic<bool> finished_{false};
};
