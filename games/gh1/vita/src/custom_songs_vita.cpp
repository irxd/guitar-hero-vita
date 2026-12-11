// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified by irxd on 2026-12-11: from gd-game-01's ui/custom_songs_panel.cpp, with search and sorting (difficulty, length, newest).
//
// PS Vita: the "Custom songs" overlay (ui/custom_songs_panel.h), compiled in
// place of upstream's ui/custom_songs_panel.cpp. Left / Right change how the
// songs are sorted; Triangle (the yellow fret) opens a keyboard that keeps the
// songs whose title, artist or pack has every word typed.
#include "ui/custom_songs_panel.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "game/song_db.h"
#include "ch_songs.h"
#include "vita_settings.h"
#include "render/renderer.h"

namespace {
constexpr float kScreenW = 1280, kScreenH = 720;
constexpr float kRowH = 40;  // PS Vita: rows for its larger text
// GH1 menu buttons (UiSystem::Button): Up 12, Right 13, Down 14, Left 15.
constexpr int kYellow = 2;  // L1: Triangle / the yellow fret (App::uiButton)
constexpr int kUp = 12, kRight = 13, kDown = 14, kLeft = 15;
using Color = std::array<float, 4>;
constexpr Color kTitle{0.95f, 0.4f, 0.2f, 1}, kGold{1.f, 0.82f, 0.3f, 1}, kFocused{1, 1, 1, 1}, kNormal{0.86f, 0.84f, 0.8f, 1},
    kDim{0.55f, 0.55f, 0.58f, 1}, kBox{0, 0, 0, 0.66f}, kEdge{1, 1, 1, 0.14f}, kBar{0.96f, 0.76f, 0.26f, 0.18f},
    kAccent{0.95f, 0.4f, 0.2f, 1};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

class CustomSongsPanel : public NativePanel {
public:
    explicit CustomSongsPanel(SelectHost& host) : host_(host) {}

    void enter() override {
        host_.menuBackdrop(true);
        // Back after playing a song from here: keep the view and put the
        // cursor on that song (its folder is still open), so it previews.
        if (lastChosen_ >= 0 && lastChosen_ < int(host_.menuSongs().size())) {
            searching_ = false;
            scroll_ = scrollTarget_ = 0;
            build();
            for (int i = 0; i < int(rows_.size()); ++i)
                if (!rows_[size_t(i)].folder && rows_[size_t(i)].song == lastChosen_) cursor_ = i;
            return;
        }
        // From the Quick Play list: sorted as last time, the search empty.
        searching_ = false;
        query_.clear();
        cursor_ = 0;
        scroll_ = scrollTarget_ = 0;
        build();
    }
    void exit() override {
        host_.menuBackdrop(false);
        lastPreview_.clear();
        host_.songPreview("");  // stop the hover preview; Quick Play resumes its own
    }

    void poll(float dtMs) override {
        updateTransition();
        keepVisible();
        previewHovered();  // loop the hovered song's preview, like the native song list
        scroll_ += (scrollTarget_ - scroll_) * std::min(1.0f, dtMs / 60.f);
    }

    // Previews the hovered song (host transcodes a foreign song's preview window
    // to VGS and loops it). Deduped so it starts once per song and stops on a folder.
    void previewHovered() {
        std::string id;
        if (cursor_ >= 0 && cursor_ < int(rows_.size())) {
            const Row& r = rows_[size_t(cursor_)];
            if (!searching_ && !r.folder && r.song >= 0) id = host_.menuSongs()[size_t(r.song)].id;
        }
        if (id == lastPreview_) return;
        lastPreview_ = id;
        host_.songPreview(id);
    }

    bool buttonDown(int button, int player) override {
        (void)player;
        if (button == kYellow) return setSearching(!searching_), true;
        if (searching_) return keyboardButton(button), true;
        if (host_.isBackButton(button)) {
            if (query_.empty()) return false;  // let the screen go back to Quick Play
            return setQuery(""), true;         // every song again first
        }
        if (host_.isSelectButton(button)) return activate(), true;
        if (button == kUp) return move(-1), true;
        if (button == kDown) return move(1), true;
        if (button == kLeft) return cycleView(-1), true;
        if (button == kRight) return cycleView(1), true;
        return true;  // the overlay owns the rest while it is open
    }

    bool mouse(float x, float y, bool click) override {
        if (x >= boxX0_ + 24 && x < boxX1_ - 24 && y >= searchY_ && y < searchY_ + 30) {
            if (click) setSearching(!searching_);
            return true;
        }
        if (searching_ && y >= keysTop_ && x >= keysX_ && x < keysX_ + kKeyCols * keyW_) {
            const int row = int((y - keysTop_) / kKeyH), col = int((x - keysX_) / keyW_);
            if (row < kKeyRows) {
                keyRow_ = row, keyCol_ = col;
                if (click) typeKey();
            }
            return true;
        }
        for (int v = 0; v < kViews; ++v)
            if (x >= tabX(v) && x < tabX(v + 1) - 8 && y >= tabsY_ && y < tabsY_ + 28) {
                if (click && int(view_) != v) setView(View(v));
                return true;
            }
        for (int r = 0; r < int(rows_.size()); ++r) {
            const float ry = listTop_ + float(r) * kRowH - scroll_;
            if (ry < listTop_ - kRowH || ry + kRowH > listBottom() + kRowH * 0.5f) continue;
            if (y >= ry && y < ry + kRowH && x >= boxX0_ && x <= scrollX_ - 6) {
                cursor_ = r;
                if (click) activate();
                return true;
            }
        }
        return false;
    }

    void drawBefore() override {
        updateTransition();
        Renderer& r = host_.renderer();
        float fx = 0, fy = 0;
        if (!host_.drawMenuBackdrop(fx, fy))  // the still venue + band behind the overlay (black when none)
            r.fillRect(offset_, 0, kScreenW, kScreenH, {0, 0, 0, uint8_t(255 * fade_)});
        else
            r.fillRect(0, 0, kScreenW, kScreenH, {0, 0, 0, uint8_t(255 * (1 - fade_))});  // the transition fade only
    }
    void drawAfter() override { drawAll(); }

private:
    enum class View { Folders = 0, Title, Artist, Difficulty, Length, Newest };
    static constexpr int kViews = 6;
    struct Row {
        bool folder = false;
        std::string label;
        int song = -1;
    };

    void setView(View v) {
        view_ = v, cursor_ = 0, scroll_ = scrollTarget_ = 0;
        build();
    }
    void cycleView(int d) { setView(View((int(view_) + d + kViews) % kViews)); }

    // ---- the search keyboard ----
    static constexpr int kKeyCols = 10, kKeyRows = 5;
    static constexpr const char* kKeys[kKeyRows - 1] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM-.&"};
    struct WideKey {
        const char* label;
        int col, cols;
    };
    static constexpr WideKey kWide[4] = {{"SPACE", 0, 4}, {"DELETE", 4, 2}, {"CLEAR", 6, 2}, {"DONE", 8, 2}};
    static int wideAt(int col) { return col < 4 ? 0 : col < 6 ? 1 : col < 8 ? 2 : 3; }

    void setSearching(bool on) {
        searching_ = on;
        if (on) keyRow_ = 1, keyCol_ = 0;
        cursor_ = 0, scroll_ = scrollTarget_ = 0;
    }
    void setQuery(std::string q) {
        query_ = std::move(q);
        cursor_ = 0, scroll_ = scrollTarget_ = 0;
        build();
    }
    void keyboardButton(int button) {
        if (host_.isBackButton(button)) {
            if (query_.empty()) return setSearching(false);
            return setQuery(query_.substr(0, query_.size() - 1));
        }
        if (host_.isSelectButton(button)) return typeKey();
        if (button == kUp) keyRow_ = (keyRow_ + kKeyRows - 1) % kKeyRows;
        if (button == kDown) keyRow_ = (keyRow_ + 1) % kKeyRows;
        if (button == kLeft || button == kRight) {
            const int d = button == kRight ? 1 : -1;
            if (keyRow_ == kKeyRows - 1) keyCol_ = kWide[(wideAt(keyCol_) + d + 4) % 4].col;
            else keyCol_ = (keyCol_ + d + kKeyCols) % kKeyCols;
        }
    }
    void typeKey() {
        if (keyRow_ < kKeyRows - 1) {
            if (query_.size() < 32) setQuery(query_ + kKeys[keyRow_][keyCol_]);
            return;
        }
        switch (wideAt(keyCol_)) {
        case 0:
            if (!query_.empty() && query_.back() != ' ' && query_.size() < 32) setQuery(query_ + " ");
            break;
        case 1:
            if (!query_.empty()) setQuery(query_.substr(0, query_.size() - 1));
            break;
        case 2: setQuery(""); break;
        default: setSearching(false);
        }
    }

    // What the songs are sorted and searched by, in lower case, made once.
    struct Key {
        std::string name, artist, all;
        int difficulty = -1;
        double lengthMs = 0;
        int64_t added = 0;
    };
    const std::vector<Key>& keys() {
        const auto& songs = host_.menuSongs();
        if (keys_.size() != songs.size()) {
            keys_.clear();
            for (const SongInfo& s : songs) {
                Key k;
                k.name = lower(s.name), k.artist = lower(s.artist);
                k.all = k.name + "\n" + k.artist ;
                if (s.foreign() && s.foreignLabel != "Custom Songs") k.all += "\n" + lower(s.foreignLabel);  // its pack
                if (const ch::SongMeta* m = ch::songMeta(s)) k.difficulty = m->difficulty, k.lengthMs = m->lengthMs, k.added = m->addedTime;
                keys_.push_back(std::move(k));
            }
        }
        return keys_;
    }
    // The song has every word of the search.
    static bool found(const Key& k, std::string_view query) {
        while (!query.empty()) {
            const size_t space = query.find(' ');
            if (k.all.find(query.substr(0, space)) == std::string::npos) return false;
            if (space == std::string_view::npos) break;
            query.remove_prefix(space + 1);
        }
        return true;
    }

    void build() {
        rows_.clear();
        const auto& songs = host_.menuSongs();
        if (view_ == View::Folders && query_.empty()) {
            std::vector<std::string> order;
            std::map<std::string, std::vector<int>> groups;
            auto add = [&](bool foreign) {
                for (int i = 0; i < int(songs.size()); ++i)
                    if (songs[size_t(i)].foreign() == foreign) {
                        const std::string g = foreign ? songs[size_t(i)].foreignLabel : "Guitar Hero";
                        if (!groups.count(g)) order.push_back(g);
                        groups[g].push_back(i);
                    }
            };
            add(true);
            add(false);
            // Canonical order by game id (01 GH1 host, 02 GH2, 03 Rocks the 80s,
            // 04 GH3, 05 Rock Band), not disc-scan/config order. Sort the folders
            // explicitly by the label's canonical rank.
            auto rank = [](const std::string& label) {
                if (label == "Guitar Hero") return 1;      // host GH1 (gd-game-01)
                if (label == "Guitar Hero II") return 2;   // gd-game-02
                if (label == "Rocks the 80s") return 3;    // gd-game-03
                if (label == "Guitar Hero III") return 4;  // gd-game-04
                if (label == "Rock Band") return 5;        // gd-game-05
                return 99;
            };
            std::stable_sort(order.begin(), order.end(),
                             [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
            for (const std::string& g : order) {
                expanded_.try_emplace(g, false);
                rows_.push_back({true, g, -1});
                if (expanded_[g])
                    for (int si : groups[g]) rows_.push_back({false, g, si});
            }
        } else {
            const std::vector<Key>& k = keys();
            const std::string query = lower(query_);
            std::vector<int> idx;
            for (int i = 0; i < int(songs.size()); ++i)
                if (found(k[size_t(i)], query)) idx.push_back(i);
            std::sort(idx.begin(), idx.end(), [&](int a, int b) {
                const Key &x = k[size_t(a)], &y = k[size_t(b)];
                switch (view_) {
                case View::Artist:
                    if (x.artist != y.artist) return x.artist < y.artist;
                    break;
                case View::Difficulty:  // easiest first; the songs that do not say last, as below
                    if (x.difficulty != y.difficulty) return unsigned(x.difficulty) < unsigned(y.difficulty);
                    break;
                case View::Length:  // shortest first
                    if (x.lengthMs != y.lengthMs) return (x.lengthMs > 0 ? x.lengthMs : 1e18) < (y.lengthMs > 0 ? y.lengthMs : 1e18);
                    break;
                case View::Newest:
                    if (x.added != y.added) return x.added > y.added;
                    break;
                default: break;
                }
                return x.name != y.name ? x.name < y.name : a < b;
            });
            for (int i : idx) rows_.push_back({false, "", i});
        }
        cursor_ = std::clamp(cursor_, 0, std::max(0, int(rows_.size()) - 1));
    }

    void move(int d) { cursor_ = std::clamp(cursor_ + d, 0, std::max(0, int(rows_.size()) - 1)); }
    void activate() {
        if (rows_.empty()) return;
        const Row& r = rows_[size_t(cursor_)];
        if (r.folder) {
            expanded_[r.label] = !expanded_[r.label];
            const std::string keep = r.label;
            build();
            for (int i = 0; i < int(rows_.size()); ++i)
                if (rows_[size_t(i)].folder && rows_[size_t(i)].label == keep) {
                    cursor_ = i;
                    break;
                }
            return;
        }
        // A song: choose it by engine index and go to the difficulty screen.
        lastChosen_ = r.song;
        host_.sendTo("game", "set_engine_song", {Value::integer(r.song)});
        host_.gotoScreen("qp_diff");
    }

    void keepVisible() {
        const float view = listBottom() - listTop_;
        const float cy = float(cursor_) * kRowH;
        if (cy < scrollTarget_) scrollTarget_ = cy;
        if (cy + kRowH > scrollTarget_ + view) scrollTarget_ = cy + kRowH - view;
        const float content = float(rows_.size()) * kRowH;
        scrollTarget_ = std::clamp(scrollTarget_, 0.f, std::max(0.f, content - view));
    }

    int folderCount(const std::string& label) const {
        int n = 0;
        for (const SongInfo& s : host_.menuSongs())
            if ((label == "Guitar Hero") ? !s.foreign() : (s.foreign() && s.foreignLabel == label)) ++n;
        return n;
    }

    void drawAll() {
        const auto& songs = host_.menuSongs();
        const float o = offset_;
        const float bx0 = boxX0_ + o, bx1 = boxX1_ + o;
        quad(bx0, boxY0_, bx1, boxY1_, kBox);
        frame(bx0, boxY0_, bx1, boxY1_, 1.5f, kEdge);
        quad(bx0, boxY0_, bx1, boxY0_ + 5, kAccent);
        text("rokk.font", "CUSTOM SONGS", (bx0 + bx1) / 2, boxY0_ + 28, 30, kTitle, 0x22);
        quad(bx0 + 24, searchY_, bx1 - 24, searchY_ + 30, {0.02f, 0.02f, 0.03f, 0.9f});
        frame(bx0 + 24, searchY_, bx1 - 24, searchY_ + 30, 1.2f, kEdge);
        if (searching_) frame(bx0 + 24, searchY_, bx1 - 24, searchY_ + 30, 2, kAccent);
        const bool guitar = vita::menuGuitar();
        if (searching_ || !query_.empty()) {
            text("impactor.font", query_ + (searching_ ? "_" : ""), bx0 + 36, searchY_ + 15, 16, kFocused, 0x21);
            const size_t n = rows_.size();
            if (!query_.empty()) text("impactor.font", n == 1 ? "1 song" : std::to_string(n) + " songs", bx1 - 36, searchY_ + 15, 14, kDim, 0x24);
        } else {
            text("impactor.font", guitar ? "Search  (Yellow)" : "Search  (Triangle)", bx0 + 36, searchY_ + 15, 16, kDim, 0x21);
        }
        static const char* kTabs[kViews] = {"FOLDERS", "TITLE", "ARTIST", "DIFFICULTY", "LENGTH", "NEWEST"};
        for (int v = 0; v < kViews; ++v) {
            const float tx0 = tabX(v) + o, tx1 = tabX(v + 1) - 8 + o;
            const bool on = int(view_) == v;
            quad(tx0, tabsY_, tx1, tabsY_ + 28, on ? kBar : Color{0.04f, 0.04f, 0.05f, 0.8f});
            frame(tx0, tabsY_, tx1, tabsY_ + 28, 1.2f, on ? kAccent : kEdge);
            text("impactor.font", kTabs[v], (tx0 + tx1) / 2, tabsY_ + 14, 15, on ? kFocused : kDim, 0x22);
        }
        const float nameX = boxX0_ + 54 + o;
        const float markRight = scrollX_ - 16 + o;
        for (int r = 0; r < int(rows_.size()); ++r) {
            const float ry = listTop_ + float(r) * kRowH - scroll_;
            if (ry < listTop_ - kRowH * 0.5f || ry + kRowH > listBottom() + kRowH * 0.5f) continue;  // no row over the tabs or the hint line
            const Row& row = rows_[size_t(r)];
            const bool cur = r == cursor_;
            if (cur) quad(bx0 + 10, ry + 1, scrollX_ - 6 + o, ry + kRowH - 1, kBar);
            const float midY = ry + kRowH / 2;  // middle-aligned text (0x21/0x24)
            if (row.folder) {
                text("impactor.font", expanded_[row.label] ? "v" : ">", bx0 + 30, midY, 18, kGold, 0x21);
                text("impactor.font", row.label, bx0 + 54, midY, 22, cur ? kFocused : kGold, 0x21);
                text("impactor.font", std::to_string(folderCount(row.label)) + " songs", markRight, midY, 15, kDim, 0x24);
            } else {
                const SongInfo& s = songs[size_t(row.song)];
                // The value sorted by, when it is not in the row already.
                std::string value;
                if (row.label.empty() && (view_ == View::Difficulty || view_ == View::Length)) {
                    const Key& k = keys()[size_t(row.song)];
                    value = "-";
                    if (view_ == View::Difficulty && k.difficulty >= 0) value = std::to_string(k.difficulty);
                    if (view_ == View::Length && k.lengthMs > 0) {
                        const int sec = int(k.lengthMs / 1000);
                        value = std::to_string(sec / 60) + (sec % 60 < 10 ? ":0" : ":") + std::to_string(sec % 60);
                    }
                    text("impactor.font", value, markRight, midY, 17, cur ? kFocused : kGold, 0x24);
                }
                const float artX = value.empty() ? markRight : markRight - 70;
                const std::string name = fit("impactor.font", s.name, 19, artX - 220 - nameX);
                text("impactor.font", name, nameX, midY, 19, cur ? kFocused : kNormal, 0x21);
                if (!s.artist.empty()) text("impactor.font", fit("impactor.font", s.artist, 15, 210), artX, midY, 15, kDim, 0x24);
            }
        }
        // Scrollbar.
        const float view = listBottom() - listTop_, content = float(rows_.size()) * kRowH;
        quad(scrollX_ + o, listTop_, scrollX_ + o + 8, listBottom(), {1, 1, 1, 0.06f});
        if (content > view) {
            const float th = std::max(30.f, view * view / content);
            const float ty = listTop_ + (view - th) * (scroll_ / (content - view));
            quad(scrollX_ + o, ty, scrollX_ + o + 8, ty + th, {0.8f, 0.72f, 0.5f, 0.6f});
        }
        if (rows_.empty()) text("impactor.font", "No songs found", (bx0 + bx1) / 2, listTop_ + 40, 20, kDim, 0x22);
        if (searching_) drawKeyboard(o);
        const char* hint = searching_ ? (guitar ? "GREEN  type      RED  delete      YELLOW  done" : "CROSS  type      CIRCLE  delete      TRIANGLE  done")
                           : guitar   ? "GREEN  select      RED  back      YELLOW  search      LEFT/RIGHT  sort"
                                      : "CROSS  select      CIRCLE  back      TRIANGLE  search      LEFT/RIGHT  sort";
        text("impactor.font", hint, (bx0 + bx1) / 2, boxY1_ - 26, 15, kDim, 0x22);
    }

    // All the keys' boxes in one draw, then their letters.
    void drawKeyboard(float o) {
        std::vector<Vertex> boxes;
        auto key = [&](int row, int col, int cols) {
            const bool on = row == keyRow_ && (row < kKeyRows - 1 ? col == keyCol_ : wideAt(col) == wideAt(keyCol_));
            const Color c = faded(on ? kAccent : Color{0.1f, 0.1f, 0.12f, 0.95f});
            const uint8_t r = uint8_t(c[0] * 255), g = uint8_t(c[1] * 255), b = uint8_t(c[2] * 255), a = uint8_t(c[3] * 255);
            const float x0 = keysX_ + float(col) * keyW_ + 2 + o, x1 = keysX_ + float(col + cols) * keyW_ - 2 + o;
            const float y0 = keysTop_ + float(row) * kKeyH + 2, y1 = y0 + kKeyH - 4;
            for (const auto& [x, y] : {std::pair{x0, y0}, {x1, y0}, {x1, y1}, {x0, y0}, {x1, y1}, {x0, y1}})
                boxes.push_back({x, y, 0, 0, 0, r, g, b, a});
        };
        for (int row = 0; row < kKeyRows - 1; ++row)
            for (int col = 0; col < kKeyCols; ++col) key(row, col, 1);
        for (const WideKey& w : kWide) key(kKeyRows - 1, w.col, w.cols);
        host_.renderer().draw(boxes.data(), boxes.size(), 0, Blend::Alpha);
        for (int row = 0; row < kKeyRows - 1; ++row)
            for (int col = 0; col < kKeyCols; ++col)
                text("impactor.font", std::string(1, kKeys[row][col]), keysX_ + (float(col) + 0.5f) * keyW_ + o,
                     keysTop_ + (float(row) + 0.5f) * kKeyH, 18, kFocused, 0x22);
        for (const WideKey& w : kWide)
            text("impactor.font", w.label, keysX_ + (float(w.col) + float(w.cols) / 2) * keyW_ + o, keysTop_ + (kKeyRows - 0.5f) * kKeyH, 16,
                 kFocused, 0x22);
    }

    // ---- GH1 port-draw helpers (as gamepad_panel.cpp) ----
    void updateTransition() {
        int phase = 0;
        float t = 1;
        bool back = false;
        host_.transition(phase, t, back);
        const float e = t * t * (3 - 2 * t);
        offset_ = 0, fade_ = 1;
        if (phase == 2) offset_ = (back ? -1.f : 1.f) * (1 - e) * kScreenW * 0.6f, fade_ = e;
        if (phase == 1) offset_ = (back ? 1.f : -1.f) * e * kScreenW * 0.6f, fade_ = 1 - e;
    }
    Color faded(Color c) const { return c[3] *= fade_, c; }
    void text(const char* font, const std::string& s, float x, float y, float h, const Color& c, uint32_t align) {
        host_.drawText(font, s, x, y, vt(h), faded(c), align);
    }
    // PS Vita: the 1280 x 720 menu is shown at 960 x 544, where its small text
    // is hard to read; text under 30 units is drawn (and measured) 30% larger.
    static float vt(float h) { return h < 30 ? h * 1.3f : h; }

    std::string fit(const char* font, std::string s, float h, float width) {
        if (host_.textWidth(font, s, vt(h)) <= width) return s;
        while (s.size() > 1 && host_.textWidth(font, s + "...", vt(h)) > width) s.pop_back();
        return s + "...";
    }
    void quad(float x0, float y0, float x1, float y1, const Color& c) {
        const Color f = faded(c);
        const uint8_t r = uint8_t(f[0] * 255), g = uint8_t(f[1] * 255), b = uint8_t(f[2] * 255), a = uint8_t(f[3] * 255);
        const Vertex v[6] = {{x0, y0, 0, 0, 0, r, g, b, a}, {x1, y0, 0, 0, 0, r, g, b, a}, {x1, y1, 0, 0, 0, r, g, b, a},
                             {x0, y0, 0, 0, 0, r, g, b, a}, {x1, y1, 0, 0, 0, r, g, b, a}, {x0, y1, 0, 0, 0, r, g, b, a}};
        host_.renderer().draw(v, 6, 0, Blend::Alpha);
    }
    void frame(float x0, float y0, float x1, float y1, float t, const Color& c) {
        quad(x0, y0, x1, y0 + t, c), quad(x0, y1 - t, x1, y1, c), quad(x0, y0 + t, x0 + t, y1 - t, c), quad(x1 - t, y0 + t, x1, y1 - t, c);
    }

    SelectHost& host_;
    View view_ = View::Folders;
    bool searching_ = false;
    std::string query_;
    int keyRow_ = 1, keyCol_ = 0;
    std::vector<Key> keys_;
    std::vector<Row> rows_;
    std::map<std::string, bool> expanded_;
    int cursor_ = 0;
    std::string lastPreview_;  // the song id currently previewing (dedupe)
    int lastChosen_ = -1;  // the song last chosen here (engine index), where the cursor comes back
    float scroll_ = 0, scrollTarget_ = 0, offset_ = 0, fade_ = 1;
    static constexpr float boxX0_ = 180, boxX1_ = 1100, boxY0_ = 70, boxY1_ = 660;
    static constexpr float searchY_ = 118, tabsY_ = 160, listTop_ = 206, scrollX_ = 1066;
    // The search keyboard covers the list's lower half.
    static constexpr float keysTop_ = 418, kKeyH = 39, keysX_ = 205, keyW_ = 87;
    float listBottom() const { return searching_ ? 406 : 614; }
    static constexpr float tabX(int v) { return 204 + float(v) * 872 / kViews; }
};

}  // namespace

std::unique_ptr<NativePanel> makeCustomSongsPanel(SelectHost& host) { return std::make_unique<CustomSongsPanel>(host); }
