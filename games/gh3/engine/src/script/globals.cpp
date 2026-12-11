// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: loads the PS2 pak/qb.pak.ps2 (+ its .pab).
#include "script/globals.h"
#include "script/bytecode.h"
#include "script/pc_strings.h"

#include "data/disc.h"
#include "data/pak.h"
#include "data/qbkey.h"

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

#include <cstring>
#include <cstdlib>
#include <exception>
#include <memory>
#include <utility>

namespace {

// Moves one fixed position in a script's bytecode: every pair (x, y) becomes (toX, toY).
// A script that no longer has it is logged, and drawn as the disc has it.
void movePair(Globals& g, uint32_t script, float x, float y, float toX, float toY) {
    qb::Value* v = g.find(script) ? g.ensure(script) : nullptr;
    int moved = 0;
    if (v && v->type == qb::Type::Script && v->script) {
        auto fixed = std::make_shared<qb::ScriptCode>(*v->script);
        uint8_t from[9], to[9];
        from[0] = to[0] = uint8_t(qs::kPair);
        std::memcpy(from + 1, &x, 4), std::memcpy(from + 5, &y, 4);  // little-endian, as the PS2 and our targets
        std::memcpy(to + 1, &toX, 4), std::memcpy(to + 5, &toY, 4);
        Bytes& c = fixed->code;
        for (size_t i = 0; i + sizeof from <= c.size(); ++i)
            if (std::memcmp(&c[i], from, sizeof from) == 0) std::memcpy(&c[i], to, sizeof to), ++moved;
        if (moved) v->script = fixed;
    }
    if (!moved) SDL_Log("scripts: %08x has no (%g, %g) to move", unsigned(script), double(x), double(y));
}

// The menus' look, where the PS2's own numbers draw badly here.
void fixMenuLayout(Globals& g) {
    // The button bar: the script puts each pill's right end 0.4 of its height inside the
    // body, whose square corners then show behind the round end. It belongs on the body's edge.
    movePair(g, qbkey::key("user_control_build_pills"), -1.0f, -0.5f, 0.0f, -0.5f);
    // The warning popups' box behind two choices (quit song, ...): 60 units below its words here.
    // The one-choice popups' offset puts it on them.
    movePair(g, qbkey::key("create_popup_warning_menu"), 0.0f, 32.0f, 0.0f, -28.0f);
    // The quit menu's SONG ENDED: the script gives its place in the badge, (643, 212), and then
    // (0, -10) over it, meant to move it from there: drawn at the screen's corner instead.
    movePair(g, qbkey::key("create_song_ended_menu"), 0.0f, -10.0f, 643.0f, 202.0f);
#if defined(__vita__)
    const bool padGlyphs = true;  // as data/font.cpp
#else
    const bool padGlyphs = std::getenv("GH3_PAD_GLYPHS") != nullptr;
#endif
    // The setlist tabs: the pad's round buttons are wider than the frets they replace, and
    // ran into the tabs' words.
    if (padGlyphs)
        for (auto [x, y] : {std::pair{260.0f, 65.0f}, std::pair{580.0f, 90.0f}, std::pair{830.0f, 110.0f}, std::pair{830.0f, 150.0f}})
            movePair(g, 0xbea8c597u, x, y, x - 14.0f, y);
}

}  // namespace

void Globals::add(const qb::File& file) {
    for (const qb::Section& s : file.sections) values_[s.name] = s.value;
    ++files_;
}

void Globals::load(const Disc& disc) {
    // PS2: DATAP member pak/qb.pak.ps2 with pak/qb.pab.ps2 (Pak::load appends it); every
    // entry of type .qb, as on the 360 [C: 459 entries, docs/ps2-survey.md].
    // gd04's loadData only shows a failure here on screen: logged too (the Vita has no console).
    const uint64_t t0 = SDL_GetTicksNS();
    try {
        Pak pak = Pak::load(disc, "pak/qb.pak.ps2");
        constexpr uint32_t kQb = qbkey::key(".qb");
        for (const PakEntry& e : pak.entries()) {
            if (e.type != kQb) continue;
            auto span = pak.data(e);
            add(qb::decode(span.first, span.second));
        }
        fixMenuLayout(*this);
        pcstrings::applyToGlobals(*this);  // PC wording (GD04-039)
    } catch (const std::exception& ex) {
        SDL_Log("scripts: pak/qb.pak.ps2: %s", ex.what());
        throw;
    }
    SDL_Log("scripts: %d QB files, %d globals (%.0f ms)", int(files_), int(values_.size()), double(SDL_GetTicksNS() - t0) / 1e6);
}

std::vector<qb::Item> Globals::expand(const qb::Struct& st) const {
    std::vector<qb::Item> out;
    out.reserve(st.items.size());
    for (const qb::Item& it : st.items) {
        // `$name`, or an evaluated key (`( <arg> default_topscores )`, setup_songtags),
        // naming a global struct: its fields [C data; I: plain keys too].
        if (it.name == 0 && (it.value.type == qb::Type::KeyPtr || it.value.type == qb::Type::Key)) {
            const qb::Value* inc = find(it.value.key);
            if (inc && inc->type == qb::Type::Struct && inc->st) {
                std::vector<qb::Item> sub = expand(*inc->st);
                out.insert(out.end(), sub.begin(), sub.end());
                continue;
            }
        }
        // An unnamed struct (`{ ( $ default_bandtags ) }`) is included the
        // same way [C data: setup_bandtags' band info tags; I: the rule].
        if (it.name == 0 && it.value.type == qb::Type::Struct && it.value.st) {
            std::vector<qb::Item> sub = expand(*it.value.st);
            out.insert(out.end(), sub.begin(), sub.end());
            continue;
        }
        out.push_back(it);
    }
    return out;
}

const qb::Value* Globals::field(const qb::Struct& st, uint32_t name) const {
    const qb::Value* found = nullptr;
    for (const qb::Item& it : st.items) {
        if (it.name == name) found = &it.value;
        else if (it.name == 0 && it.value.type == qb::Type::KeyPtr) {
            const qb::Value* inc = find(it.value.key);
            if (inc && inc->type == qb::Type::Struct && inc->st)
                if (const qb::Value* v = field(*inc->st, name)) found = v;
        }
    }
    return found;
}

const qb::Value* Globals::resolve(const qb::Value& v) const {
    const qb::Value* cur = &v;
    for (int depth = 0; depth < 8 && cur->type == qb::Type::KeyPtr; ++depth) {
        const qb::Value* next = find(cur->key);
        if (!next) return nullptr;
        cur = next;
    }
    return cur;
}

float qbNumber(const Globals& g, uint32_t name, float fallback) {
    const qb::Value* v = g.find(name);
    if (!v) return fallback;
    if (v->type == qb::Type::Float) return v->f[0];
    if (v->type == qb::Type::Int) return float(v->i);
    return fallback;
}

int qbInt(const Globals& g, uint32_t name, int fallback) {
    const qb::Value* v = g.find(name);
    if (!v) return fallback;
    if (v->type == qb::Type::Int) return v->i;
    if (v->type == qb::Type::Float) return int(v->f[0]);
    return fallback;
}
