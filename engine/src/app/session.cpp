// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "app/session.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <stdexcept>

#include "data/qbkey.h"
#include "script/globals.h"

namespace {

// scroll_time (difficulty_list_props.<diff>) - destroy_time, in ms: how long a gem takes from the
// top of the highway to the play line [gd04 render/highway2d.cpp, C script setup_highway].
double travelTime(const Globals& g, int difficulty) {
    static const char* const kDiff[4] = {"easy", "medium", "hard", "expert"};
    float scroll = 2.5f;
    if (const qb::Value* props = g.find(qbkey::key("difficulty_list_props")); props && props->st)
        if (const qb::Value* d = g.field(*props->st, qbkey::key(kDiff[std::clamp(difficulty, 0, 3)])); d && d->st)
            if (const qb::Value* s = d->st->find(qbkey::key("scroll_time"))) scroll = s->number();
    return (scroll - qbNumber(g, qbkey::key("destroy_time"), 1.0f)) * 1000.0;
}

}  // namespace

bool Session::start(const Disc& disc, const Globals& g, const SongInfo& song, const SessionOptions& opt, std::string& error) {
    song_ = song;
    opt_ = opt;
    try {
        chart_ = loadChart(disc, song.name);
    } catch (const std::exception& e) {
        error = std::string("chart: ") + e.what();
        return false;
    }
    if (!tuning_.load(g)) {
        error = "the gameplay tuning (guitar_tweaks) is incomplete";
        return false;
    }
    travelMs_ = travelTime(g, opt.difficulty);

    MatchSetup ms;
    ms.mode = GameMode::Solo;
    ms.players = 1;
    ms.difficulty = {opt.difficulty, opt.difficulty};
    ms.autoplay = {opt.autoplay, opt.autoplay};
    ms.travelMs = {travelMs_, travelMs_};
    ms.hopoScale = song.hammerOnMeasureScale > 0 ? song.hammerOnMeasureScale : tuning_.defaultHammerOnMeasureScale;
    ms.noFail = opt.noFail;
    ms.useCoopTracks = song.useCoopNotetracks;
    ms.inputOffsetMs = float(song.inputOffset);  // as gd04: the song's input_offset, no 360 default [D7]
    match_ = std::make_unique<Match>();
    if (!match_->start(chart_, tuning_, &g, ms, 0, error)) return false;
    if (match_->lastNoteEndMs() <= 0) {
        error = song.name + ": no " + difficultyName(opt.difficulty) + " chart";
        return false;
    }
    // The song ends 2 s (Song_Win_Delay) after the last note [gd04 ui/song_screen.cpp].
    endMs_ = match_->lastNoteEndMs() + qbNumber(g, qbkey::key("Song_Win_Delay"), 2.0f) * 1000.0;

    if (opt.audio) {
        std::string aerr;
        audio_ = SongAudio::open(disc, song.name, SongAudio::Kind::Song, aerr);
        if (!audio_) {
            SDL_Log("session: no audio for %s (%s): playing silent", song.name.c_str(), aerr.c_str());
        } else {
            audio_->setVolumes(song.guitarVolume, song.bandVolume);
            endMs_ = std::max(endMs_, audio_->lengthMs());
        }
    }
    startTicks_ = SDL_GetTicksNS();
    simClock_ = -opt.leadInMs;
    now_ = last_ = -opt.leadInMs;
    return true;
}

double Session::clockMs() const {
    if (audioStarted_ && audio_) return audio_->positionMs();
    const uint64_t t = (paused_ ? pausedAt_ : SDL_GetTicksNS()) - startTicks_ - pausedTotal_;
    return double(t) / 1e6 - opt_.leadInMs;
}

void Session::update(const FrameInput& input, double simulatedDtMs) {
    if (paused_) return;
    if (simulatedDtMs > 0) {
        simClock_ += simulatedDtMs;
        now_ = simClock_;
    } else {
        now_ = clockMs();
        // The audio starts at the song's 0 ms; until then the lead-in runs on the system clock.
        if (audio_ && !audioStarted_ && now_ >= 0) {
            audio_->play(now_);
            audioStarted_ = true;
        }
    }
    const double dt = std::max(0.0, now_ - last_);
    last_ = now_;
    match_->frame(now_, dt, {input, FrameInput{}});

    Player& p = match_->player(0);
    for (const PlayerEvent& e : p.events()) {
        switch (e.kind) {
            case PlayerEvent::Kind::Hit:
            case PlayerEvent::Kind::Hopo:
                if (audio_) audio_->setGuitarMuted(false);
                if (e.note >= 0 && size_t(e.note) < track().notes.size())
                    for (int f = 0; f < 5; ++f)
                        if (track().notes[size_t(e.note)].frets & (1 << f)) lastHitMs_[size_t(f)] = now_;
                break;
            case PlayerEvent::Kind::Miss:
            case PlayerEvent::Kind::Overstrum:
            case PlayerEvent::Kind::SustainLost:
                if (audio_) audio_->setGuitarMuted(true);
                if (logMisses_ && e.kind != PlayerEvent::Kind::SustainLost) {
                    const bool valid = e.note >= 0 && size_t(e.note) < track().notes.size();
                    SDL_Log("session: %s note %d (at %d ms, frets 0x%02x, hopo %d) now %.1f ms, frame %.1f ms",
                            e.kind == PlayerEvent::Kind::Miss ? "miss" : "overstrum", e.note,
                            valid ? track().notes[size_t(e.note)].time : -1, valid ? track().notes[size_t(e.note)].frets : 0,
                            valid ? int(track().notes[size_t(e.note)].hopo) : 0, now_, dt);
                }
                break;
            case PlayerEvent::Kind::Failed:
                failed_ = true;
                break;
            default:
                break;
        }
    }
    match_->clearEvents();
}

void Session::pause(bool paused) {
    if (paused == paused_) return;
    paused_ = paused;
    if (paused) {
        pausedAt_ = SDL_GetTicksNS();
    } else {
        pausedTotal_ += SDL_GetTicksNS() - pausedAt_;
    }
    if (audio_ && audioStarted_) audio_->pause(paused);
}

bool Session::finished() const {
    if (failed_ || stats().failed) return true;
    return now_ >= endMs_;
}

std::array<double, 5> Session::sinceHit() const {
    std::array<double, 5> out{};
    for (size_t f = 0; f < 5; ++f) out[f] = now_ - lastHitMs_[f];
    return out;
}
