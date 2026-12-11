// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: a Clone Hero song's lyrics at the top of the screen, as it plays
// (Enhanced Settings > Song Lyrics). The line being sung, gold as far as it
// has got, and the next one under it.
#pragma once

#include "ch_songs.h"

class Renderer;
class UiSystem;

namespace vita {

class LyricsView {
public:
    void set(ch::Lyrics lyrics) { lyrics_ = std::move(lyrics), line_ = size_t(-1); }
    // At song time `ms`, in 1280 x 720 menu units.
    void draw(UiSystem& ui, Renderer& renderer, float ms);

private:
    ch::Lyrics lyrics_;
    size_t line_ = size_t(-1);  // the line the sizes below are for
    bool next_ = false;         // the line after it is shown too
    float height_ = 0, width_ = 0, nextHeight_ = 0, nextWidth_ = 0;
};

}  // namespace vita
