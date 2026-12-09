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
bool readVag(const Disc& disc, uint64_t at, std::vector<int16_t>& out, uint64_t& next, bool search) {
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
    std::vector<uint8_t> data(bytes);
    if (bytes) disc.readRange(kWad, at + 0x30, data.data(), data.size());
    out.clear();
    out.reserve(size_t(bytes) / psadpcm::kFrameBytes * psadpcm::kFrameSamples);
    psadpcm::State st;
    int16_t frame[psadpcm::kFrameSamples];
    for (size_t o = 0; o + psadpcm::kFrameBytes <= data.size(); o += psadpcm::kFrameBytes) {
        psadpcm::decodeFrame(data.data() + o, st, frame, 1);
        out.insert(out.end(), frame, frame + psadpcm::kFrameSamples);
        if (data[o + 1] & 1) break;  // the frame flagged as the sound's end [C: VAG convention]
    }
    next = at + 0x30 + ((uint64_t(bytes) + 15) & ~uint64_t(15));
    return true;
}

}  // namespace

Sfx::~Sfx() { close(); }

bool Sfx::open(std::string& error) {
    // Its own logical device, or the gd-engine-core output (audiodev::openFx).
    device_ = audiodev::openFx(error);
    return device_;
}

void Sfx::close() {
    stopAll();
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

bool Sfx::decode(Entry& e) {
    e.decoded = true;
    try {
        std::vector<int16_t> ch[2];
        uint64_t next = e.start;
        for (int c = 0; c < e.channels; ++c)
            if (!readVag(*e.disc, next, ch[c], next, c > 0)) {
                SDL_Log("sfx: %s at %llu: no VAGp sound there", kWad, static_cast<unsigned long long>(next));
                return ++stats_.failures, e.bad = true, false;
            }
        const size_t n = e.channels == 2 ? std::min(ch[0].size(), ch[1].size()) : ch[0].size();
        e.pcm.resize(n * size_t(e.channels));
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < e.channels; ++c) e.pcm[i * size_t(e.channels) + size_t(c)] = float(ch[c][i]) / 32768.0f;
    } catch (const std::exception& ex) {
        SDL_Log("sfx: %s at %llu: %s", kWad, static_cast<unsigned long long>(e.start), ex.what());
        ++stats_.failures;
        return e.bad = true, false;
    }
    ++stats_.decoded;
    return !e.pcm.empty() || (e.bad = true, false);
}

uint32_t Sfx::play(uint32_t sample, float volume, float pitch, uint32_t buss) {
    // GD04_SFXLOG=1: every sound asked for (development aid).
    static const bool log = SDL_getenv("GD04_SFXLOG") != nullptr;
    if (log) SDL_Log("sfx: play %s (%s)", qbkey::name(sample).c_str(), entries_.count(sample) ? "found" : "unknown");
    auto it = entries_.find(sample);
    if (it == entries_.end()) {
        ++stats_.unknown;
        return 0;
    }
    Entry& e = *it->second;
    if (!e.decoded) decode(e);
    if (e.bad || e.pcm.empty()) return 0;
    ++stats_.plays;
    const uint32_t id = nextVoice_++;
    if (!device_) return id;
    SDL_AudioSpec src{SDL_AUDIO_F32, e.channels, e.rate};
    SDL_AudioStream* s = SDL_CreateAudioStream(&src, nullptr);
    if (!s) return 0;
    // The voice's level: its own volume and pitch times its buss's (audio/sound_buss.h).
    Voice voice;
    voice.id = id, voice.stream = s, voice.sample = sample, voice.buss = buss;
    voice.bussIndex = soundBusses().index(buss);
    voice.volume = volume, voice.pitch = pitch > 0 ? pitch : 1;
    applyBuss(voice);
    // Bound first: a stream made without an output format holds nothing until it has one.
    const bool bound = audiodev::bindFx(s);
    const bool put = SDL_PutAudioStreamData(s, e.pcm.data(), int(e.pcm.size() * sizeof(float)));
    SDL_FlushAudioStream(s);
    if (!bound || !put || SDL_GetAudioStreamAvailable(s) <= 0) ++stats_.lost;
    if (log) SDL_Log("sfx:   %zu samples, %d Hz, %d ch, volume %.2f, bound %d, put %d", e.pcm.size(), e.rate, e.channels, double(volume), int(bound), int(put));
    if (audiodev::dumpEnabled())
        SDL_Log("audiodump: sfx %s at frame %lld, wall %.0f ms, volume %.2f, buss %s %.1f dB", qbkey::name(sample).c_str(), audiodev::dumpFrames(1),
                double(SDL_GetTicksNS()) / 1e6, double(volume), qbkey::name(buss).c_str(),
                20.0 * std::log10(std::max(1e-5f, soundBusses().gainAt(voice.bussIndex))));
    voices_.push_back(voice);
    return id;
}

uint32_t Sfx::playStream(const Disc& disc, const std::string& path, float volume, uint32_t buss, uint32_t sample) {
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
    SDL_AudioStream* s = SDL_CreateAudioStream(&spec, nullptr);
    if (!s) return 0;
    Voice voice;
    voice.id = id, voice.stream = s, voice.sample = sample, voice.buss = buss;
    voice.bussIndex = soundBusses().index(buss);
    voice.volume = volume, voice.msv = std::move(msv);
    applyBuss(voice);
    if (!audiodev::bindFx(s)) ++stats_.lost;
    feed(voice);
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

bool Sfx::playing(uint32_t voice) const {
    for (const Voice& v : voices_)
        if (v.id == voice) return v.msv || SDL_GetAudioStreamAvailable(v.stream) > 0;
    return false;
}

void Sfx::stop(uint32_t voice) {
    for (Voice& v : voices_)
        if (v.id == voice) SDL_ClearAudioStream(v.stream), v.msv.reset();
}

void Sfx::stopSample(uint32_t sample) {
    for (Voice& v : voices_)
        if (v.sample == sample) SDL_ClearAudioStream(v.stream), v.msv.reset();
}

bool Sfx::samplePlaying(uint32_t sample) const {
    for (const Voice& v : voices_)
        if (v.sample == sample && (v.paused || v.msv || SDL_GetAudioStreamAvailable(v.stream) > 0)) return true;
    return false;
}

void Sfx::stopBuss(uint32_t buss) {
    int cleared = 0, under = 0;  // GD04_SFXLOG: development aid
    for (Voice& v : voices_)
        if (buss && soundBusses().under(v.buss, buss)) {
            const bool audible = v.msv || SDL_GetAudioStreamAvailable(v.stream) > 0;
            SDL_ClearAudioStream(v.stream), v.msv.reset();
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
    for (Voice& v : voices_) audiodev::unbindFx(v.stream), SDL_DestroyAudioStream(v.stream);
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
    for (Voice& v : voices_) {
        applyBuss(v);  // the busses' fades
        if (!v.paused) feed(v);
    }
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
                                 [](const Voice& v) {
                                     if (v.paused || v.msv || SDL_GetAudioStreamAvailable(v.stream) > 0) return false;
                                     audiodev::unbindFx(v.stream);
                                     SDL_DestroyAudioStream(v.stream);
                                     return true;
                                 }),
                  voices_.end());
}

bool Sfx::pcm(uint32_t sample, std::vector<float>& out, int& rate, int& channels) {
    auto it = entries_.find(sample);
    if (it == entries_.end()) return false;
    Entry& e = *it->second;
    if (!e.decoded) decode(e);
    if (e.bad || e.pcm.empty()) return false;
    out = e.pcm, rate = e.rate, channels = e.channels;
    return true;
}
