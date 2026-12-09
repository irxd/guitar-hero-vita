// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// gh3ps2: Phase P1 of the GH3 PS2 reimplementation. Song select, a song on a plain highway with
// gd04's rules and the PS2 disc's audio, results. Headless modes for checks:
//   gh3ps2 <disc> --selftest [--difficulty N]     autoplay every chart (no window, no audio, simulated clock)
//   gh3ps2 <disc> --song <id> [--autoplay] [--difficulty N] [--no-fail] [--quit-at-end] [--no-audio]
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "app/highway.h"
#include "app/session.h"
#include "data/disc.h"
#include "game/song_db.h"
#include "script/globals.h"

namespace {

struct Args {
    std::string disc, song;
    int difficulty = 3;
    bool autoplay = false, noFail = false, quitAtEnd = false, selftest = false, noAudio = false;
};

bool parseArgs(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        auto next = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        std::string v;
        if (s == "--song") {
            if (!next(a.song)) return false;
        } else if (s == "--difficulty") {
            if (!next(v)) return false;
            a.difficulty = std::clamp(std::atoi(v.c_str()), 0, 3);
        } else if (s == "--autoplay") {
            a.autoplay = true;
        } else if (s == "--no-fail") {
            a.noFail = true;
        } else if (s == "--quit-at-end") {
            a.quitAtEnd = true;
        } else if (s == "--selftest") {
            a.selftest = true;
        } else if (s == "--no-audio") {
            a.noAudio = true;
        } else if (!s.empty() && s[0] != '-' && a.disc.empty()) {
            a.disc = s;
        } else {
            return false;
        }
    }
    return !a.disc.empty();
}

void usage() {
    std::printf(
        "usage: gh3ps2 <GH3 PS2 disc .iso or folder> [options]\n"
        "  --song <id>        play one song (e.g. slowride) instead of the song list\n"
        "  --difficulty <0-3> 0 Easy .. 3 Expert (default 3)\n"
        "  --autoplay         play the chart automatically\n"
        "  --no-fail          the rock meter cannot fail you\n"
        "  --quit-at-end      quit after the song (with --song)\n"
        "  --no-audio         silent clock\n"
        "  --selftest         autoplay every chart headless; exit 0 when every note of every song is hit\n"
        "Keys: frets 1-5 (or F1-F5), strum Enter / Up / Down, Star Power Space, pause Esc.\n"
        "Gamepad: A B Y X LB = frets, D-pad up/down = strum, Back = Star Power, Start = pause.\n");
}

// Autoplay every chart with a simulated 60 fps clock: the gameplay layer on the PS2 data.
int selftest(const Disc& disc, const Globals& g, const SongDb& db, int difficulty) {
    int bad = 0, played = 0;
    long long notes = 0, hit = 0;
    for (const SongInfo& song : db.songs()) {
        Session s;
        SessionOptions opt;
        opt.difficulty = difficulty;
        opt.autoplay = true;
        opt.audio = false;
        std::string err;
        if (!s.start(disc, g, song, opt, err)) {
            std::printf("  %-28s SKIP %s\n", song.name.c_str(), err.c_str());
            continue;
        }
        ++played;
        while (!s.finished()) s.update(FrameInput{}, 1000.0 / 60.0);
        const PlayerStats& st = s.stats();
        notes += st.totalNotes;
        hit += st.notesHit;
        const bool ok = st.notesHit == st.totalNotes && st.totalNotes > 0 && !st.failed;
        if (!ok) ++bad;
        std::printf("  %-28s %s %5d/%5d notes  score %8lld  best streak %d\n", song.name.c_str(), ok ? "ok  " : "FAIL",
                    st.notesHit, st.totalNotes, static_cast<long long>(st.score), st.bestRun);
    }
    std::printf("selftest (%s): %d songs played, %d with problems, %lld/%lld notes hit\n", difficultyName(difficulty), played,
                bad, hit, notes);
    return bad == 0 && played > 0 ? 0 : 1;
}

// Keyboard and gamepad to GH3's frame input. Strum is an edge (one frame).
struct Controls {
    uint8_t frets = 0;
    bool strum = false, starPower = false;
    float whammy = 0;

    void begin() { strum = starPower = false; }
    // Returns true if the event was a game control.
    bool event(const SDL_Event& e) {
        auto fretOfKey = [](SDL_Keycode k) -> int {
            switch (k) {
                case SDLK_1: case SDLK_F1: case SDLK_A: return 0;
                case SDLK_2: case SDLK_F2: case SDLK_S: return 1;
                case SDLK_3: case SDLK_F3: case SDLK_J: return 2;
                case SDLK_4: case SDLK_F4: case SDLK_K: return 3;
                case SDLK_5: case SDLK_F5: case SDLK_L: return 4;
                default: return -1;
            }
        };
        auto fretOfButton = [](Uint8 b) -> int {
            switch (b) {
                case SDL_GAMEPAD_BUTTON_SOUTH: return 0;
                case SDL_GAMEPAD_BUTTON_EAST: return 1;
                case SDL_GAMEPAD_BUTTON_NORTH: return 2;
                case SDL_GAMEPAD_BUTTON_WEST: return 3;
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return 4;
                default: return -1;
            }
        };
        if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
            const bool down = e.type == SDL_EVENT_KEY_DOWN;
            if (int f = fretOfKey(e.key.key); f >= 0) {
                frets = down ? uint8_t(frets | (1 << f)) : uint8_t(frets & ~(1 << f));
                return true;
            }
            if (down && !e.key.repeat && (e.key.key == SDLK_RETURN || e.key.key == SDLK_UP || e.key.key == SDLK_DOWN)) return strum = true;
            if (down && !e.key.repeat && e.key.key == SDLK_SPACE) return starPower = true;
        }
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
            const bool down = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
            if (int f = fretOfButton(e.gbutton.button); f >= 0) {
                frets = down ? uint8_t(frets | (1 << f)) : uint8_t(frets & ~(1 << f));
                return true;
            }
            if (down && (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP || e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN)) return strum = true;
            if (down && e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) return starPower = true;
        }
        if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTX) {
            whammy = std::clamp(std::abs(float(e.gaxis.value)) / 32767.0f, 0.0f, 1.0f);
            return true;
        }
        return false;
    }
    FrameInput frame() const {
        FrameInput in;
        in.frets = frets;
        in.strum = strum;
        in.starPower = starPower;
        in.whammy = whammy;
        return in;
    }
};

enum class Screen { SongList, Playing, Results };

}  // namespace

int main(int argc, char** argv) {
    Args args;
    if (!parseArgs(argc, argv, args)) {
        usage();
        return 2;
    }
    std::string err;
    const uint64_t t0 = SDL_GetTicksNS();
    std::unique_ptr<Disc> disc = Disc::open(args.disc, err);
    if (!disc) {
        std::fprintf(stderr, "gh3ps2: %s: %s\n", args.disc.c_str(), err.c_str());
        return 1;
    }
    Globals globals;
    try {
        globals.load(*disc);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "gh3ps2: scripts: %s\n", e.what());
        return 1;
    }
    SongDb db;
    if (!db.load(globals) || db.songs().empty()) {
        std::fprintf(stderr, "gh3ps2: no song list on this disc\n");
        return 1;
    }
    SDL_Log("gh3ps2: %s: %zu globals, %zu songs, loaded in %.0f ms", args.disc.c_str(), globals.size(), db.songs().size(),
            double(SDL_GetTicksNS() - t0) / 1e6);

    if (args.selftest) return selftest(*disc, globals, db, args.difficulty);

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "gh3ps2: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    if (!SDL_CreateWindowAndRenderer("GH3 PS2 (P1)", 960, 544, SDL_WINDOW_RESIZABLE, &win, &ren)) {
        std::fprintf(stderr, "gh3ps2: window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderLogicalPresentation(ren, 960, 544, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    Screen screen = Screen::SongList;
    int selected = 0, difficulty = args.difficulty;
    std::unique_ptr<Session> session;
    Controls controls;
    std::string message;

    auto startSong = [&](const SongInfo& song) {
        auto s = std::make_unique<Session>();
        SessionOptions opt;
        opt.difficulty = difficulty;
        opt.autoplay = args.autoplay;
        opt.noFail = args.noFail;
        opt.audio = !args.noAudio;
        std::string e;
        if (!s->start(*disc, globals, song, opt, e)) {
            message = e;
            SDL_Log("gh3ps2: %s", e.c_str());
            return false;
        }
        message.clear();
        session = std::move(s);
        screen = Screen::Playing;
        return true;
    };
    if (!args.song.empty()) {
        const SongInfo* s = db.find(args.song);
        if (!s) {
            std::fprintf(stderr, "gh3ps2: no song '%s' on this disc\n", args.song.c_str());
            return 1;
        }
        if (!startSong(*s) && args.quitAtEnd) return 1;
        selected = int(s - db.songs().data());
    }

    // Frame pacing: vsync, plus a 240 fps cap that always applies (with working vsync it never
    // triggers). Drivers may report vsync and not honour it: WSL's offscreen GL said vsync 1, ran
    // ~3,700 frames a second and its memory grew past 2 GB.
    int vsync = 0;
    SDL_GetRenderVSync(ren, &vsync);
    const uint64_t minFrameNs = 1000000000ull / 240;
    // Development aid: GH3_SCREENSHOT=<file.bmp> GH3_SCREENSHOT_AT=<song ms> saves one frame.
    const char* shotFile = SDL_getenv("GH3_SCREENSHOT");
    const double shotAt = SDL_getenv("GH3_SCREENSHOT_AT") ? std::atof(SDL_getenv("GH3_SCREENSHOT_AT")) : 10000.0;
    bool shotDone = false;
    uint64_t frameStart = SDL_GetTicksNS();
    // GH3_STATS=1: frames a second and the slowest frame, every 5 s.
    const bool stats = SDL_getenv("GH3_STATS") != nullptr;
    uint64_t statsStart = frameStart, worstNs = 0;
    int statsFrames = 0;
    SDL_Log("gh3ps2: vsync %d, frame cap 240 fps", vsync);

    bool running = true;
    while (running) {
        if (minFrameNs) {
            const uint64_t spent = SDL_GetTicksNS() - frameStart;
            if (spent < minFrameNs) SDL_DelayNS(minFrameNs - spent);
        }
        const uint64_t now = SDL_GetTicksNS();
        worstNs = std::max(worstNs, now - frameStart);
        frameStart = now;
        if (stats && ++statsFrames && now - statsStart >= 5000000000ull) {
            SDL_Log("stats: %.1f fps, slowest frame %.1f ms", statsFrames * 1e9 / double(now - statsStart), double(worstNs) / 1e6);
            statsStart = now, statsFrames = 0, worstNs = 0;
        }
        controls.begin();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) SDL_OpenGamepad(e.gdevice.which);
            const bool key = e.type == SDL_EVENT_KEY_DOWN;
            const bool pad = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
            const SDL_Keycode k = key ? e.key.key : 0;
            const Uint8 b = pad ? e.gbutton.button : 0xff;
            if (screen == Screen::SongList && (key || pad)) {
                const int n = int(db.songs().size());
                if (k == SDLK_DOWN || b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) selected = (selected + 1) % n;
                if (k == SDLK_UP || b == SDL_GAMEPAD_BUTTON_DPAD_UP) selected = (selected + n - 1) % n;
                if (k == SDLK_PAGEDOWN) selected = std::min(n - 1, selected + 10);
                if (k == SDLK_PAGEUP) selected = std::max(0, selected - 10);
                if (k == SDLK_LEFT || b == SDL_GAMEPAD_BUTTON_DPAD_LEFT) difficulty = std::max(0, difficulty - 1);
                if (k == SDLK_RIGHT || b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) difficulty = std::min(3, difficulty + 1);
                if (k == SDLK_RETURN || b == SDL_GAMEPAD_BUTTON_SOUTH || b == SDL_GAMEPAD_BUTTON_START) startSong(db.songs()[size_t(selected)]);
                if (k == SDLK_ESCAPE) running = false;
            } else if (screen == Screen::Playing) {
                if ((k == SDLK_ESCAPE || b == SDL_GAMEPAD_BUTTON_START) && !(key && e.key.repeat)) {
                    session->pause(!session->paused());
                } else if (session->paused() && (k == SDLK_Q || b == SDL_GAMEPAD_BUTTON_EAST)) {
                    session.reset();
                    screen = Screen::SongList;
                } else {
                    controls.event(e);
                }
            } else if (screen == Screen::Results && (key || pad)) {
                if (args.quitAtEnd) running = false;
                session.reset();
                screen = Screen::SongList;
            }
        }

        SDL_SetRenderDrawColor(ren, 8, 8, 12, 255);
        SDL_RenderClear(ren);
        if (screen == Screen::Playing && session) {
            session->update(controls.frame());
            drawHighway(ren, *session);
            drawHud(ren, *session);
            if (session->paused()) drawText(ren, 330, 290, 2, "Esc / Start: resume   Q / B: quit song", 0xc0c0c0ff);
            if (session->finished()) {
                const PlayerStats& st = session->stats();
                std::printf("result: %s %s score %lld, %d/%d notes, best streak %d%s\n", session->song().name.c_str(),
                            difficultyName(session->difficulty()), static_cast<long long>(st.score), st.notesHit, st.totalNotes,
                            st.bestRun, st.failed ? " (failed)" : "");
                std::fflush(stdout);
                screen = Screen::Results;
                if (args.quitAtEnd) running = false;
            }
        } else if (screen == Screen::Results && session) {
            const PlayerStats& st = session->stats();
            char buf[128];
            drawText(ren, 60, 60, 3, st.failed ? "SONG FAILED" : "SONG COMPLETE", st.failed ? 0xff6060ff : 0x80ff80ff);
            drawText(ren, 60, 110, 2, (session->song().title + " - " + session->song().artist).c_str());
            std::snprintf(buf, sizeof buf, "Score %lld", static_cast<long long>(st.score));
            drawText(ren, 60, 160, 3, buf);
            std::snprintf(buf, sizeof buf, "Notes %d / %d (%d%%)", st.notesHit, st.totalNotes,
                          st.totalNotes ? st.notesHit * 100 / st.totalNotes : 0);
            drawText(ren, 60, 200, 2, buf);
            std::snprintf(buf, sizeof buf, "Best streak %d", st.bestRun);
            drawText(ren, 60, 230, 2, buf);
            drawText(ren, 60, 480, 2, "Press any button", 0x909090ff);
        } else {
            static const char* const kDiff[4] = {"Easy", "Medium", "Hard", "Expert"};
            drawText(ren, 40, 24, 3, "GH3 PS2 - Quick Play (Phase P1)");
            char buf[160];
            std::snprintf(buf, sizeof buf, "< %s >   Left/Right: difficulty   Enter: play   Esc: quit", kDiff[difficulty]);
            drawText(ren, 40, 64, 1.5f, buf, 0xc0c0c0ff);
            const int n = int(db.songs().size()), rows = 18;
            const int top = std::clamp(selected - rows / 2, 0, std::max(0, n - rows));
            for (int i = top; i < std::min(n, top + rows); ++i) {
                const SongInfo& s = db.songs()[size_t(i)];
                std::snprintf(buf, sizeof buf, "%s%-40.40s %s", i == selected ? "> " : "  ", s.title.c_str(), s.artist.c_str());
                drawText(ren, 40, 100 + float(i - top) * 22, 2, buf, i == selected ? 0xffd040ff : 0xd0d0d0ff);
            }
            if (!message.empty()) drawText(ren, 40, 510, 1.5f, message.c_str(), 0xff8080ff);
        }
        if (shotFile && !shotDone && screen == Screen::Playing && session && session->nowMs() >= shotAt) {
            if (SDL_Surface* shot = SDL_RenderReadPixels(ren, nullptr)) {
                SDL_SaveBMP(shot, shotFile);
                SDL_DestroySurface(shot);
                SDL_Log("gh3ps2: screenshot %s at %.0f ms", shotFile, session->nowMs());
            }
            shotDone = true;
        }
        SDL_RenderPresent(ren);
    }
    session.reset();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
