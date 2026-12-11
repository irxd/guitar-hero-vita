// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: the PS2's sounds. gd04's
// interface stays; the samples are SOUNDS/SFX.WAD's PS-ADPCM (addWad), and the long sounds (menu
// music, song previews) are MSVp streams decoded as they play (playStream). No .wav paks or FSB
// banks on the PS2.
#pragma once

#include <SDL3/SDL_audio.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "data/bytes.h"

class Disc;
class MsvStream;

// GH3's sound effects, played as voices on one logical playback device (each voice an SDL
// stream bound to it, resampled by SDL). The sound events that pick them (the scripts'
// <event>_container structs) are resolved by the natives (natives_sound.cpp).
class Sfx {
public:
    ~Sfx();
    bool open(std::string& error);
    void close();
    // gd04's .wav paks and FSB banks: none on the PS2 (logged once, nothing added).
    void addPak(const Disc& disc, const std::string& pakPath);
    void addFsb(const Disc& disc, const std::string& fsbPath, const std::string& datPath);
    // A sound of SOUNDS/SFX.WAD, as the PS2's init_sfx_wad_header lists them (AddSfxHeader name
    // samplerate stereo start length): `start` is its VAGp header; a stereo sound's right channel
    // is the VAGp that follows. Read and decoded on a worker thread as it plays: on the game
    // thread a crowd sound cost up to 57 ms, seen on the Vita as a stutter.
    void addWad(const Disc& disc, uint32_t name, int rate, bool stereo, uint64_t start, uint32_t length);
    // Plays an MSVp file (STREAMS/.../*.ISF, MUSIC/<X>/<key>.ISF) from the disc, decoded a little
    // ahead of the device as it plays (Sfx::update): the menu music, the setlist previews.
    // Returns a voice id (0: the file cannot be opened). `sample` names the voice for stopSample.
    uint32_t playStream(const Disc& disc, const std::string& path, float volume, uint32_t buss, uint32_t sample = 0);
    // Plays a sample; volume 1 = as recorded, pitch 1 = normal. Returns a
    // voice id (0: unknown sample).
    // `buss`: the voice's FMOD buss key (0: none) for the buss calls below.
    uint32_t play(uint32_t sample, float volume, float pitch, uint32_t buss = 0);
    bool playing(uint32_t voice) const;
    void stop(uint32_t voice);
    // StopSound <sample>: every voice of that sample.
    void stopSample(uint32_t sample);
    bool samplePlaying(uint32_t sample) const;
    // StopSoundsByBuss / PauseSoundsByBuss / UnPauseSoundsByBuss.
    void stopBuss(uint32_t buss);
    void pauseBuss(uint32_t buss, bool paused);
    void stopAll();
    // Frees finished voices and feeds the streams (call once a frame).
    void update();
    bool has(uint32_t sample) const { return entries_.count(sample) != 0; }
    // A sample's decoded audio (interleaved float), or false.
    bool pcm(uint32_t sample, std::vector<float>& out, int& rate, int& channels);
    struct Stats {
        uint64_t plays = 0, decoded = 0, failures = 0, unknown = 0;
        uint64_t lost = 0;  // played but not taken by the device (nothing heard)
    };
    const Stats& stats() const { return stats_; }

private:
    struct Entry {
        const Disc* disc = nullptr;
        uint64_t start = 0;  // the (left) VAGp header in SOUNDS/SFX.WAD
        int rate = 11025, channels = 1;
        std::atomic<bool> bad{false};
        // The worker's: its ADPCM frames per channel, kept after a play (kCacheBytes in all).
        Bytes adpcm[2];
        uint64_t lastUse = 0;
        size_t bytes() const { return adpcm[0].size() + adpcm[1].size(); }
    };
    // A voice the worker fills. `m` is held for each use of the stream by the worker, and to
    // cancel: after that the worker leaves the stream alone and it may be destroyed.
    struct Job {
        std::shared_ptr<Entry> entry;
        SDL_AudioStream* stream = nullptr;
        std::mutex m;
        bool cancelled = false;
        std::atomic<bool> done{false};
        bool ok = false, lost = false;  // read once done
    };
    static constexpr size_t kCacheBytes = size_t(8) << 20;
    static bool load(Entry& e);
    void work();
    void fill(Job& job);
    void stopWorker();
    std::thread worker_;
    std::mutex queueMutex_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<Job>> queue_;
    bool quit_ = false;
    std::vector<std::shared_ptr<Entry>> cached_;  // the worker's: entries with ADPCM in memory
    size_t cachedBytes_ = 0;
    uint64_t useClock_ = 0;

    bool device_ = false;  // its output is open (audiodev::openFx)
    std::unordered_map<uint32_t, std::shared_ptr<Entry>> entries_;
    struct Voice {
        uint32_t id = 0;
        SDL_AudioStream* stream = nullptr;
        uint32_t sample = 0, buss = 0;
        bool paused = false;
        int bussIndex = -1;           // audio/sound_buss.h (-1: none)
        float volume = 1, pitch = 1;  // the voice's own (vol / 100, pitch / 100)
        float gainSet = -1, ratioSet = -1;  // what the stream has
        std::shared_ptr<MsvStream> msv;  // a stream still being fed (playStream)
        std::shared_ptr<Job> job;        // a sound the worker is filling, or has filled
        bool coming() const { return msv || (job && !job->done); }  // more samples to come
    };
    static void silence(Voice& v);  // what is queued dropped, and nothing more comes
    static bool sounding(const Voice& v);
    void applyBuss(Voice& v);
    void feed(Voice& v);
    // Streams bound to the device for good and used again from voice to voice. Binding one and
    // letting it go wait for SDL's audio thread, which on the Vita holds its lock until the buffer
    // before has been played: up to 23 ms on the game thread for each sound.
    static constexpr size_t kPool = 16;
    SDL_AudioStream* takeStream(const SDL_AudioSpec& src, bool& bound);
    void giveStream(SDL_AudioStream* s);
    std::vector<SDL_AudioStream*> pool_;  // the free ones
    std::vector<Voice> voices_;
    uint32_t nextVoice_ = 1;
    Stats stats_;
};
