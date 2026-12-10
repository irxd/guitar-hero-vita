// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The judge (game/player.cpp) on a pad: a held note that runs straight into a held note of a lower fret
// ("Before I Forget" has ~30 of them), the second button pressed `press` ms from its time and the first
// let go `overlap` ms after that. No game data: made-up notes, guitar_tweaks.qb's windows (FINDINGS.md).
#include <cstdio>

#include "game/player.h"

namespace {

int failures = 0;

struct Result {
    bool hit = false, held = false;
    int misses = 0, overstrums = 0;
};

Tuning tuning() {
    Tuning t;
    t.checkTimeEarly = 0.116f, t.checkTimeLate = 0.1f, t.hammerTimeEarly = t.hammerTimeLate = 0.083f;
    t.splitLatePercent = 0.5f, t.defaultHammerOnMeasureScale = 2.95f;
    t.strumBeforeForming = 0.034f, t.formBeforeStrumming = 0.025f;
    t.disallowToleranceStrums = true, t.clearHistoryOnHit = true;
    t.whammyShorten = 0.25f, t.whammyMinHoldPct = 10, t.whammyMinHoldMuteMs = 500, t.whammyMinHoldPctShort = 35;
    t.healthMediumGood = 1.33f, t.healthPoorMedium = 0.66f;
    return t;
}

NoteTrack track(uint8_t first, uint8_t second) {
    NoteTrack tr;
    for (int32_t b = 0; b < 6000; b += 440) tr.fretbars.push_back(b);
    tr.firstBeatMs = 440;
    auto add = [&](int32_t at, uint8_t frets) {
        TrackNote n;
        n.time = at, n.length = 440, n.frets = frets, n.sustain = true, n.holdMs = 330;
        tr.notes.push_back(n);
    };
    add(1000, first), add(1440, second);
    return tr;
}

Result play(uint8_t first, uint8_t second, double press, double overlap, bool pad) {
    const Tuning tu = tuning();
    const NoteTrack tr = track(first, second);
    Player p(tr, tu, 1, true);
    Result r;
    const double step = 1000.0 / 60.0, down2 = 1440 + press, up1 = down2 + overlap, up2 = 1440 + 400;
    uint8_t was = 0;
    for (double t = 0; t < 2500; t += step) {
        FrameInput in;
        if (t >= 1000 && t < up1) in.frets |= first;
        if (t >= down2 && t < up2) in.frets |= second;
        const bool pressed = (in.frets & ~was) != 0;
        if (pressed) in.strum = true, in.fretStrum = pad;
        was = in.frets;
        p.frame(t, step, in);
        for (const PlayerEvent& e : p.events()) {
            if (e.note == 1 && (e.kind == PlayerEvent::Kind::Hit || e.kind == PlayerEvent::Kind::Hopo)) r.hit = true;
            if (e.note == 1 && e.kind == PlayerEvent::Kind::SustainDone) r.held = true;
        }
        p.clearEvents();
    }
    r.misses = p.stats().misses, r.overstrums = p.stats().overstrums;
    return r;
}

void expect(const char* what, const Result& r, bool hit, bool held) {
    const bool ok = r.hit == hit && r.held == held && (!hit || r.overstrums == 0) && r.misses == (hit ? 0 : 1);
    if (!ok) ++failures;
    std::printf("%s %s: %s%s, %d misses, %d overstrums\n", ok ? "ok  " : "FAIL", what, r.hit ? "hit" : "missed", r.held ? ", held to its end" : "", r.misses,
                r.overstrums);
}

}  // namespace

int main() {
    constexpr uint8_t G = 1, R = 2, Y = 4;
    char what[96];
    for (double press : {-60.0, -30.0, 0.0, 30.0})
        for (double overlap : {-20.0, 10.0, 30.0, 50.0, 70.0}) {
            std::snprintf(what, sizeof what, "pad, yellow to green, pressed %+.0f ms, yellow up %+.0f ms later", press, overlap);
            const bool inWindow = press + overlap < 100;  // let go as the window closes: missed
            expect(what, play(Y, G, press, overlap, true), inWindow, inWindow);
        }
    // Let go too late for the note's window (100 ms): missed, as a wrong fret.
    expect("pad, yellow to green, yellow up 200 ms later", play(Y, G, 0, 200, true), false, false);
    // Pressed before the note's window: the press is not kept for it.
    expect("pad, yellow to green, pressed 160 ms early, yellow up on time", play(Y, G, -160, 160, true), false, false);
    // Upwards nothing is hidden.
    expect("pad, red to yellow, red up 70 ms later", play(R, Y, 0, 70, true), true, true);
    // A guitar keeps the original's windows.
    expect("guitar, yellow to green, yellow up 70 ms after the strum", play(Y, G, 0, 70, false), false, false);
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
