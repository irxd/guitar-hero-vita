// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// One song being played: the chart, gd04's Match (judge, scoring, Star Power, health), the song's
// audio and the song clock. The rules are gd04's, compiled unchanged; this file only wires them
// to the PS2 data and the clock, as gd04's ui/song_screen.cpp does.
#pragma once

#include <SDL3/SDL_stdinc.h>

#include <array>
#include <memory>
#include <string>

#include "audio/song_audio.h"
#include "game/chart.h"
#include "game/match.h"
#include "game/song_db.h"
#include "game/tuning.h"

class Disc;
class Globals;

struct SessionOptions {
    int difficulty = 3;       // 0 Easy .. 3 Expert
    bool autoplay = false;
    bool noFail = false;
    bool audio = true;        // false: a silent clock (headless tests)
    double leadInMs = 2000;   // time before the song's 0 ms (notes scroll in)
};

class Session {
public:
    bool start(const Disc& disc, const Globals& g, const SongInfo& song, const SessionOptions& opt, std::string& error);

    // Advances the song: reads the clock, runs the match for this frame with `input` (ignored when
    // autoplay), handles the guitar stem's mute on hits and misses. `simulatedDtMs` > 0 drives
    // the clock by that step instead of real time (headless).
    void update(const FrameInput& input, double simulatedDtMs = 0);
    void pause(bool paused);
    bool paused() const { return paused_; }

    double nowMs() const { return now_; }
    double travelMs() const { return travelMs_; }
    double endMs() const { return endMs_; }
    bool finished() const;
    const SongInfo& song() const { return song_; }
    int difficulty() const { return opt_.difficulty; }
    const Match& match() const { return *match_; }
    const NoteTrack& track() const { return match_->track(0); }
    const PlayerStats& stats() const { return match_->player(0).stats(); }
    const FrameInput& shownInput() const { return match_->shownInput(0); }
    // ms since each fret last hit a note (flame effect); large when never.
    std::array<double, 5> sinceHit() const;
    bool audioOk() const { return audio_ != nullptr; }

private:
    double clockMs() const;

    SongInfo song_;
    SessionOptions opt_;
    Chart chart_;
    Tuning tuning_;
    std::unique_ptr<Match> match_;
    std::unique_ptr<SongAudio> audio_;
    double travelMs_ = 1500;
    double endMs_ = 0;
    double now_ = 0, last_ = 0;
    uint64_t startTicks_ = 0, pausedAt_ = 0, pausedTotal_ = 0;
    double simClock_ = 0;
    bool audioStarted_ = false, paused_ = false, failed_ = false;
    bool logMisses_ = SDL_getenv("GH3_LOG_MISSES") != nullptr;  // development aid
    std::array<double, 5> lastHitMs_{-1e9, -1e9, -1e9, -1e9, -1e9};
};
