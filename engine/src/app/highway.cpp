// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#include "app/highway.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "app/session.h"

namespace {

constexpr float kW = 960, kH = 544;
constexpr float kCx = kW / 2;
constexpr float kHitY = 470;      // the play line
constexpr float kHorizonY = 40;   // where the far end would vanish
constexpr float kLaneW = 70;      // lane width at the play line
constexpr float kCamD = 1.0f;     // camera distance behind the play line (highway lengths / kDepth)
constexpr float kDepth = 3.2f;    // highway length in the same units
constexpr double kBehindMs = 120; // gems keep scrolling a little past the line

const SDL_FColor kFret[5] = {{0.15f, 0.8f, 0.2f, 1}, {0.9f, 0.15f, 0.15f, 1}, {0.95f, 0.85f, 0.1f, 1},
                             {0.15f, 0.4f, 0.95f, 1}, {0.95f, 0.5f, 0.1f, 1}};
const SDL_FColor kStar = {0.6f, 0.95f, 1.0f, 1};

// Screen scale and y for a point `ms` ahead of now (0 = the play line).
struct Proj {
    float s, y;
};
Proj project(double aheadMs, double travelMs) {
    const float z = float(aheadMs / travelMs) * kDepth;
    const float s = kCamD / (kCamD + std::max(z, -0.2f));
    return {s, kHorizonY + (kHitY - kHorizonY) * s};
}
float laneX(float lane, float s) { return kCx + (lane - 2.0f) * kLaneW * s; }

void quad(SDL_Renderer* r, SDL_FPoint a, SDL_FPoint b, SDL_FPoint c, SDL_FPoint d, SDL_FColor col) {
    SDL_Vertex v[4] = {{a, col, {}}, {b, col, {}}, {c, col, {}}, {d, col, {}}};
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

void ellipse(SDL_Renderer* r, float cx, float cy, float rx, float ry, SDL_FColor col) {
    constexpr int kSeg = 20;
    SDL_Vertex v[kSeg + 1];
    int idx[kSeg * 3];
    v[0] = {{cx, cy}, col, {}};
    for (int i = 0; i < kSeg; ++i) {
        const float a = float(i) / kSeg * 6.2831853f;
        v[i + 1] = {{cx + std::cos(a) * rx, cy + std::sin(a) * ry}, col, {}};
        idx[i * 3] = 0, idx[i * 3 + 1] = i + 1, idx[i * 3 + 2] = (i + 1) % kSeg + 1;
    }
    SDL_RenderGeometry(r, nullptr, v, kSeg + 1, idx, kSeg * 3);
}

SDL_FColor scale(SDL_FColor c, float k) { return {c.r * k, c.g * k, c.b * k, c.a}; }

}  // namespace

void drawText(SDL_Renderer* r, float x, float y, float sc, const char* text, unsigned rgba) {
    SDL_SetRenderDrawColor(r, Uint8(rgba >> 24), Uint8(rgba >> 16), Uint8(rgba >> 8), Uint8(rgba));
    SDL_SetRenderScale(r, sc, sc);
    SDL_RenderDebugText(r, x / sc, y / sc, text);
    SDL_SetRenderScale(r, 1, 1);
}

void drawHighway(SDL_Renderer* r, const Session& s) {
    const double now = s.nowMs(), travel = s.travelMs();
    const NoteTrack& t = s.track();
    const PlayerStats& st = s.stats();
    const bool sp = st.starPowerActive;

    // The board.
    const Proj nearP = project(-kBehindMs, travel), farP = project(travel, travel);
    const SDL_FColor board = sp ? SDL_FColor{0.10f, 0.16f, 0.28f, 1} : SDL_FColor{0.10f, 0.10f, 0.12f, 1};
    quad(r, {laneX(-0.5f, farP.s), farP.y}, {laneX(4.5f, farP.s), farP.y}, {laneX(4.5f, nearP.s), nearP.y},
         {laneX(-0.5f, nearP.s), nearP.y}, board);
    // Lane strings.
    SDL_SetRenderDrawColor(r, 70, 70, 80, 255);
    for (int k = 0; k < 5; ++k) SDL_RenderLine(r, laneX(float(k), farP.s), farP.y, laneX(float(k), nearP.s), nearP.y);
    // Fret bars (beats); the first of each measure brighter.
    for (size_t i = 0; i < t.fretbars.size(); ++i) {
        const double ahead = t.fretbars[i] - now;
        if (ahead < -kBehindMs || ahead > travel) continue;
        const Proj p = project(ahead, travel);
        const float m = t.measureAt(float(t.fretbars[i]));
        const bool measure = std::fabs(m - std::round(m)) < 0.01f;
        SDL_SetRenderDrawColor(r, measure ? 170 : 90, measure ? 170 : 90, measure ? 180 : 100, 255);
        SDL_RenderLine(r, laneX(-0.5f, p.s), p.y, laneX(4.5f, p.s), p.y);
    }
    // The play line and the fret buttons (lit while held, flash on a hit).
    const FrameInput& in = s.shownInput();
    const auto since = s.sinceHit();
    for (int k = 0; k < 5; ++k) {
        const Proj p = project(0, travel);
        const bool held = in.frets & (1 << k);
        ellipse(r, laneX(float(k), p.s), p.y, kLaneW * 0.42f, kLaneW * 0.18f, scale(kFret[k], held ? 1.0f : 0.35f));
        ellipse(r, laneX(float(k), p.s), p.y, kLaneW * 0.30f, kLaneW * 0.12f, {0.05f, 0.05f, 0.06f, 1});
        if (since[size_t(k)] >= 0 && since[size_t(k)] < 120) {
            const float a = 1.0f - float(since[size_t(k)] / 120.0);
            ellipse(r, laneX(float(k), p.s), p.y - 6, kLaneW * 0.5f, kLaneW * 0.32f, {1, 0.8f, 0.3f, a});
        }
    }
    // Notes, far to near so near ones draw on top.
    const size_t cur = s.match().player(0).current();
    const size_t first = cur > 8 ? cur - 8 : 0;
    std::vector<size_t> vis;
    for (size_t i = first; i < t.notes.size(); ++i) {
        const double ahead = t.notes[i].time - now;
        if (ahead > travel) break;
        const double tail = ahead + (t.notes[i].sustain ? t.notes[i].length : 0);
        if (tail < -kBehindMs) continue;
        vis.push_back(i);
    }
    const int sustaining = s.match().player(0).sustaining();
    for (auto it = vis.rbegin(); it != vis.rend(); ++it) {
        const size_t i = *it;
        const TrackNote& n = t.notes[i];
        const bool taken = i < cur;  // hit or missed already
        const bool hitNote = taken && int(i) == sustaining;
        const bool starNote = n.phrase >= 0 && !s.match().player(0).phraseLost(n.phrase);
        const double ahead = n.time - now;
        for (int k = 0; k < 5; ++k) {
            if (!(n.frets & (1 << k))) continue;
            SDL_FColor c = starNote ? kStar : kFret[k];
            if (sp) c = {0.3f, 0.75f, 1.0f, 1};
            // Sustain tail.
            if (n.sustain) {
                const double from = std::max(ahead, hitNote ? 0.0 : -kBehindMs);
                const double to = std::min(ahead + n.length, travel);
                if (to > from && (!taken || hitNote)) {
                    const Proj a = project(from, travel), b = project(to, travel);
                    const float w = kLaneW * 0.10f * (hitNote ? 1.4f : 1.0f);
                    quad(r, {laneX(float(k), b.s) - w * b.s, b.y}, {laneX(float(k), b.s) + w * b.s, b.y},
                         {laneX(float(k), a.s) + w * a.s, a.y}, {laneX(float(k), a.s) - w * a.s, a.y}, scale(c, hitNote ? 1.0f : 0.7f));
                }
            }
            if (taken) continue;  // the head disappears once judged
            const Proj p = project(ahead, travel);
            const float rx = kLaneW * 0.38f * p.s, ry = kLaneW * 0.16f * p.s;
            ellipse(r, laneX(float(k), p.s), p.y, rx, ry, c);
            // HOPOs: a white centre.
            ellipse(r, laneX(float(k), p.s), p.y, rx * (n.hopo ? 0.55f : 0.35f), ry * (n.hopo ? 0.55f : 0.35f),
                    n.hopo ? SDL_FColor{1, 1, 1, 1} : scale(c, 0.5f));
        }
    }
}

void drawHud(SDL_Renderer* r, const Session& s) {
    const PlayerStats& st = s.stats();
    char buf[96];
    std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(st.score));
    drawText(r, 20, 20, 3, buf);
    std::snprintf(buf, sizeof buf, "x%d", st.multiplier());
    drawText(r, 20, 56, 3, buf, st.starPowerActive ? 0x80d0ffff : 0xffd040ff);
    std::snprintf(buf, sizeof buf, "streak %d", st.currentRun);
    drawText(r, 20, 92, 2, buf, 0xc0c0c0ff);
    std::snprintf(buf, sizeof buf, "%d / %d notes", st.notesHit, st.totalNotes);
    drawText(r, 20, 116, 2, buf, 0xc0c0c0ff);

    // Rock meter (health 0..2): red / yellow / green thirds.
    const float mx = 800, my = 330, mw = 24, mh = 160;
    const SDL_FRect thirds[3] = {{mx, my + mh * 2 / 3, mw, mh / 3}, {mx, my + mh / 3, mw, mh / 3}, {mx, my, mw, mh / 3}};
    const Uint8 cols[3][3] = {{140, 30, 30}, {140, 130, 30}, {30, 130, 40}};
    for (int i = 0; i < 3; ++i) {
        SDL_SetRenderDrawColor(r, cols[i][0], cols[i][1], cols[i][2], 255);
        SDL_RenderFillRect(r, &thirds[i]);
    }
    const float hy = my + mh * (1.0f - std::clamp(st.health / 2.0f, 0.0f, 1.0f));
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    const SDL_FRect needle{mx - 6, hy - 2, mw + 12, 4};
    SDL_RenderFillRect(r, &needle);
    drawText(r, mx - 4, my - 22, 1.5f, "RK");

    // Star Power meter (0..100; 50 to deploy).
    const SDL_FRect spBack{840, my, 16, mh};
    SDL_SetRenderDrawColor(r, 30, 40, 60, 255);
    SDL_RenderFillRect(r, &spBack);
    const float f = std::clamp(st.starPower / 100.0f, 0.0f, 1.0f);
    const SDL_FRect spFill{840, my + mh * (1 - f), 16, mh * f};
    SDL_SetRenderDrawColor(r, st.starPower >= 50 ? 120 : 60, st.starPower >= 50 ? 210 : 110, 255, 255);
    SDL_RenderFillRect(r, &spFill);
    drawText(r, 836, my - 22, 1.5f, "SP");

    // Title, and the song's position.
    std::snprintf(buf, sizeof buf, "%s - %s", s.song().title.c_str(), s.song().artist.c_str());
    drawText(r, 20, 520, 1.5f, buf, 0x909090ff);
    const double pos = std::max(0.0, s.nowMs()) / 1000.0, len = s.endMs() / 1000.0;
    std::snprintf(buf, sizeof buf, "%d:%02d / %d:%02d", int(pos) / 60, int(pos) % 60, int(len) / 60, int(len) % 60);
    drawText(r, 820, 520, 1.5f, buf, 0x909090ff);
    if (s.nowMs() < 0) {
        std::snprintf(buf, sizeof buf, "%d", int(-s.nowMs() / 1000.0) + 1);
        drawText(r, 465, 220, 5, buf);
    }
    if (s.paused()) drawText(r, 380, 240, 4, "PAUSED", 0xffffffff);
}
