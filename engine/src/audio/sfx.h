// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: the PS2's sounds. gd04's
// interface stays; the samples are SOUNDS/SFX.WAD's PS-ADPCM (addWad), and the long sounds (menu
// music, song previews) are MSVp streams decoded as they play (playStream). No .wav paks or FSB
// banks on the PS2.
#pragma once

#include <SDL3/SDL_audio.h>

#include <cstdint>
#include <memory>
#include <string>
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
    // is the VAGp that follows. Decoded on first use.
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
        std::vector<float> pcm;  // interleaved, decoded on first play
        bool decoded = false, bad = false;
    };
    bool decode(Entry& e);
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
    };
    void applyBuss(Voice& v);
    void feed(Voice& v);
    std::vector<Voice> voices_;
    uint32_t nextVoice_ = 1;
    Stats stats_;
};
