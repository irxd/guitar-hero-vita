// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Song audio check.
//   audiotest <iso> <songId> [--wav out.wav] [--stems out.wav] [--seconds N] [--start MS] [--preview]
// --wav:    headless: the first N seconds of the mixed stereo output (all gains 0 dB) as 16-bit WAV,
//           plus the decode cost. --stems also writes the unmixed decoded channels (N-channel WAV) for
//           a sample-by-sample comparison with tools/ps2/msv.py.
// no --wav: plays N seconds through the default device (SDL_AUDIO_DRIVER=dummy works), printing
//           positionMs every 500 ms, and checks the clock: monotonic, real-time rate within 2%.
#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include "audio/msv.h"
#include "audio/song_player.h"
#include "data/disc.h"

namespace {

bool writeWav(const std::string& path, int channels, int rate, const std::vector<int16_t>& pcm) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    const uint32_t bytes = uint32_t(pcm.size() * 2);
    std::fwrite("RIFF", 1, 4, f);
    u32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(uint16_t(channels));
    u32(uint32_t(rate));
    u32(uint32_t(rate * channels * 2));
    u16(uint16_t(channels * 2));
    u16(16);
    std::fwrite("data", 1, 4, f);
    u32(bytes);
    std::fwrite(pcm.data(), 2, pcm.size(), f);
    return std::fclose(f) == 0;
}

double cpuMs() { return double(std::clock()) * 1000.0 / CLOCKS_PER_SEC; }

int headless(const Disc& disc, const std::string& song, SongAudio::Kind kind, double seconds, double startMs,
             const std::string& wavPath, const std::string& stemsPath) {
    MsvSource src;
    std::string err;
    if (!songAudioSource(disc, song, kind, src, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("%s: %llu bytes\n", src.name.c_str(), (unsigned long long)src.size);

    // 1. Decode only (the worker's job): unmixed channels, and its cost.
    MsvStream st;
    if (!st.open(src, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const int nch = st.channels(), rate = st.rate();
    std::printf("%d ch, %d Hz, %.3f s:", nch, rate, double(st.samples()) / rate);
    for (int k = 0; k < nch; ++k) std::printf(" %s", st.channelName(k).c_str());
    std::printf("\n");
    st.seek(uint64_t(startMs * rate / 1000.0 + 0.5));
    const size_t frames = size_t(seconds * rate);
    std::vector<int16_t> stems(frames * size_t(nch));
    double c0 = cpuMs();
    auto w0 = std::chrono::steady_clock::now();
    const size_t got = st.read(stems.data(), frames);
    double decodeCpu = cpuMs() - c0;
    double decodeWall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count();
    stems.resize(got * size_t(nch));
    // Pure decode cost (data already read once, so mostly in the OS cache): decode the whole song.
    MsvStream full;
    full.open(src, err);
    std::vector<int16_t> buf(4096 * size_t(nch));
    c0 = cpuMs();
    w0 = std::chrono::steady_clock::now();
    uint64_t total = 0;
    for (size_t n; (n = full.read(buf.data(), 4096)) > 0;) total += n;
    const double fullCpu = cpuMs() - c0;
    const double fullWall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count();
    const double audioS = double(total) / rate;
    std::printf("decode %zu frames: %.1f ms cpu, %.1f ms wall (first read from the image)\n", got, decodeCpu, decodeWall);
    std::printf("decode whole song from the disc (%.1f s, %d ch): %.1f ms cpu, %.1f ms wall = %.3f ms cpu per second of audio\n",
                audioS, nch, fullCpu, fullWall, fullCpu / audioS);
    // Decode alone: the file in memory (test only; the player never holds the whole file).
    {
        auto bytes = std::make_shared<std::vector<uint8_t>>(src.size);
        src.read(0, bytes->data(), bytes->size());
        MsvSource mem{src.name, src.size, [bytes](uint64_t off, void* dst, size_t n) { std::memcpy(dst, bytes->data() + off, n); }};
        MsvStream ms;
        ms.open(mem, err);
        c0 = cpuMs();
        total = 0;
        for (size_t n; (n = ms.read(buf.data(), 4096)) > 0;) total += n;
        const double memCpu = cpuMs() - c0;
        std::printf("decode whole song from memory: %.1f ms cpu = %.3f ms cpu per second of audio\n", memCpu,
                    memCpu / (double(total) / rate));
    }

    // 2. The mix, through the player's own mixer (no device).
    auto p = SongPlayer::create(src, kind, false, err);
    if (!p) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    p->play(startMs);
    std::vector<float> mixed(frames * 2);
    c0 = cpuMs();
    const size_t m = p->render(mixed.data(), frames);
    const double mixCpu = cpuMs() - c0;
    std::printf("player render %zu frames: %.1f ms cpu (decode + mix) = %.3f ms per second of audio; positionMs %.1f\n",
                m, mixCpu, mixCpu / (double(m) / rate), p->positionMs());
    std::vector<int16_t> out(m * 2);
    size_t clipped = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        const double v = std::nearbyint(double(mixed[i]) * 32768.0);
        if (v > 32767 || v < -32768) ++clipped;
        out[i] = int16_t(std::clamp(v, -32768.0, 32767.0));
    }
    // Self-check: the mix at 0 dB must equal the clamped sum of the decoded stems.
    size_t mismatch = 0;
    // A start mid-song fades in over 10 ms (the gain ramp): compare after it.
    const size_t from = startMs > 0 ? size_t(0.010 * rate) + 2 : 0;
    for (size_t i = from; i < std::min(m, got); ++i) {
        int sum[2] = {0, 0};
        for (int k = 0; k < nch; ++k) {
            const int side = nch == 1 ? 2 : (nch % 2 && k == nch - 1 ? 2 : (k & 1));
            if (side != 1) sum[0] += stems[i * size_t(nch) + size_t(k)];
            if (side != 0) sum[1] += stems[i * size_t(nch) + size_t(k)];
        }
        for (int c = 0; c < 2; ++c)
            if (std::clamp(sum[c], -32768, 32767) != out[2 * i + size_t(c)]) ++mismatch;
    }
    std::printf("mix vs sum of stems: %zu mismatches, %zu clipped samples\n", mismatch, clipped);
    if (!wavPath.empty() && !writeWav(wavPath, 2, rate, out)) {
        std::fprintf(stderr, "cannot write %s\n", wavPath.c_str());
        return 1;
    }
    if (!stemsPath.empty() && !writeWav(stemsPath, nch, rate, stems)) {
        std::fprintf(stderr, "cannot write %s\n", stemsPath.c_str());
        return 1;
    }
    return mismatch == 0 && (startMs > 0 || m == got) ? 0 : 1;
}

int device(const Disc& disc, const std::string& song, SongAudio::Kind kind, double seconds, double startMs) {
    std::string err;
    auto a = SongAudio::open(disc, song, kind, err);
    if (!a) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("driver %s, length %.1f s\n", SDL_GetCurrentAudioDriver(), a->lengthMs() / 1000.0);
    a->play(startMs);
    const uint64_t t0 = SDL_GetTicksNS();
    double last = -1, firstPos = -1, firstT = 0, lastPos = 0, lastT = 0;
    int backwards = 0, prints = 0;
    double maxStep = 0;  // largest jump between consecutive 1 ms reads
    std::vector<std::pair<double, double>> samples;  // (wall s, pos ms)
    while (true) {
        const double t = double(SDL_GetTicksNS() - t0) * 1e-9;
        if (t >= seconds || a->finished()) break;
        const double pos = a->positionMs();
        if (last >= 0) {
            if (pos < last) ++backwards;
            maxStep = std::max(maxStep, pos - last);
        }
        last = pos;
        if (firstPos < 0 && pos > startMs) {
            firstPos = pos;
            firstT = t;
        }
        lastPos = pos;
        lastT = t;
        if (firstPos >= 0) samples.emplace_back(t, pos);
        if (t >= 0.5 * (prints + 1)) {
            ++prints;
            std::printf("t %6.3f s  pos %9.2f ms  pos-wall %+7.2f ms\n", t, pos, pos - startMs - t * 1000.0);
            // A mute toggle while playing (exercises the ramp; inaudible with the dummy driver).
            a->setGuitarMuted(prints % 4 == 1);
        }
        SDL_DelayNS(1000000);
    }
    const bool ended = a->finished();
    if (ended) std::printf("finished: pos %.2f ms, length %.2f ms\n", a->positionMs(), a->lengthMs());
    // Pause / resume / seek: the clock must stand still while paused and restart near where it was.
    a->pause(true);
    const double p1 = a->positionMs();
    SDL_Delay(500);
    const double p2 = a->positionMs();
    a->pause(false);
    SDL_Delay(1000);
    const double p3 = a->positionMs();
    const double seekTo = std::min(60000.0, a->lengthMs() / 2);
    a->play(seekTo);
    SDL_Delay(1000);
    const double p4 = a->positionMs();
    a->stop();
    std::printf("pause: %.2f -> %.2f ms over 500 ms paused; 1 s after resume +%.1f ms; 1 s after play(%.0f) %.1f ms\n",
                p1, p2, p3 - p2, seekTo, p4);
    const bool pauseOk = ended || (std::fabs(p2 - p1) < 0.5 && p3 - p2 > 850 && p3 - p2 < 1050 && p4 - seekTo > 850 && p4 - seekTo < 1050);

    const double rate = (lastPos - firstPos) / ((lastT - firstT) * 1000.0);
    // Smoothness: residual of pos against a line fitted to (wall, pos).
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (auto& [x, y] : samples) sx += x, sy += y, sxx += x * x, sxy += x * y;
    const double n = double(samples.size());
    const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx), icpt = (sy - slope * sx) / n;
    double maxRes = 0, maxResLate = 0;
    for (auto& [x, y] : samples) {
        const double res = std::fabs(y - (icpt + slope * x));
        maxRes = std::max(maxRes, res);
        if (x > firstT + 0.5) maxResLate = std::max(maxResLate, res);
        if (std::getenv("AUDIOTEST_TRACE") && x < firstT + 0.3) std::printf("  trace t %.4f pos %.2f res %+.2f\n", x, y, y - (icpt + slope * x));
    }
    std::printf("clock: started after %.1f ms of wall time; rate %.4f x real time; fitted %.4f; max residual %.2f ms (%.2f after the first 0.5 s);"
                " max step per ~1 ms read %.2f ms; backwards %d\n",
                firstT * 1000.0, rate, slope / 1000.0, maxRes, maxResLate, maxStep, backwards);
    const bool ok = pauseOk && backwards == 0 && std::fabs(rate - 1.0) <= 0.02;
    std::printf("%s\n", ok ? "CLOCK OK" : "CLOCK FAIL");
    return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: audiotest <iso> <songId> [--wav out.wav] [--stems out.wav] [--seconds N] [--start MS] [--preview]\n");
        return 2;
    }
    std::string wav, stems;
    double seconds = 10, startMs = 0;
    SongAudio::Kind kind = SongAudio::Kind::Song;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--wav" && i + 1 < argc) wav = argv[++i];
        else if (a == "--stems" && i + 1 < argc) stems = argv[++i];
        else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a == "--start" && i + 1 < argc) startMs = std::atof(argv[++i]);
        else if (a == "--preview") kind = SongAudio::Kind::Preview;
        else {
            std::fprintf(stderr, "unknown argument %s\n", a.c_str());
            return 2;
        }
    }
    std::string err;
    auto disc = Disc::open(argv[1], err);
    if (!disc) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (!wav.empty() || !stems.empty()) return headless(*disc, argv[2], kind, seconds, startMs, wav, stems);
    return device(*disc, argv[2], kind, seconds, startMs);
}
