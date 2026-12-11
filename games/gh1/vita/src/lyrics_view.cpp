// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: song lyrics. See lyrics_view.h.
#include "lyrics_view.h"

#include <algorithm>

#include "render/renderer.h"
#include "ui/ui_system.h"

namespace vita {
namespace {
constexpr const char* kFont = "impactor.font";
constexpr float kCentre = 640, kMaxWidth = 1160, kTop = 12;
constexpr float kLine = 36, kNext = 26;        // line heights
constexpr float kLeadMs = 2500, kGapMs = 5000;  // a line shows this long before it starts; the next one within this of its end
}  // namespace

void LyricsView::draw(UiSystem& ui, Renderer& renderer, float ms) {
    // The first line not over yet (their ends only go up).
    const auto it = std::upper_bound(lyrics_.begin(), lyrics_.end(), ms, [](float t, const ch::LyricLine& l) { return t < l.endMs; });
    if (it == lyrics_.end() || it->startMs - ms > kLeadMs) return;
    const size_t at = size_t(it - lyrics_.begin());
    const ch::LyricLine& line = *it;
    if (at != line_) {  // measured once a line
        line_ = at;
        auto fit = [&](const std::string& text, float height, float& h, float& w) {
            h = height, w = ui.textWidth(kFont, text, h);
            if (w > kMaxWidth) h *= kMaxWidth / w, w = kMaxWidth;
        };
        fit(line.text, kLine, height_, width_);
        next_ = at + 1 < lyrics_.size() && lyrics_[at + 1].startMs - line.endMs < kGapMs;
        nextWidth_ = 0;
        if (next_) fit(lyrics_[at + 1].text, kNext, nextHeight_, nextWidth_);
    }
    const float box = std::max(width_, nextWidth_) + 48;
    renderer.fillRect(kCentre - box / 2, kTop, box, next_ ? kLine + kNext + 20 : kLine + 12, {0, 0, 0, 150});
    const float x = kCentre - width_ / 2, mid = kTop + 6 + kLine / 2;
    size_t sung = 0;
    for (const auto& [t, end] : line.marks)
        if (t <= ms) sung = end;
    if (sung < line.text.size()) ui.drawText(kFont, line.text, x, mid, height_, {1, 1, 1, 1}, 0x21);
    if (sung) ui.drawText(kFont, line.text.substr(0, sung), x, mid, height_, {1.0f, 0.82f, 0.3f, 1}, 0x21);
    if (next_) ui.drawText(kFont, lyrics_[at + 1].text, kCentre, kTop + 12 + kLine + kNext / 2, nextHeight_, {0.85f, 0.85f, 0.88f, 1}, 0x22);
}

}  // namespace vita
