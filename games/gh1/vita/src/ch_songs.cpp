// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: Clone Hero song folders as GH1 songs. See ch_songs.h.
#include "ch_songs.h"

// Log lines use %u with unsigned(): the Vita's SDL_Log prints %zu as "zu".

#include <SDL3/SDL.h>
#include <dirent.h>
#include <sys/stat.h>
#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#endif

#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>

// stb_vorbis (upstream's copy, gd-engine-core/gh2/src/third_party), compiled
// on its own in vita/CMakeLists.txt; here only its declarations.
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

// Opus stems: opusfile (vdpm opusfile, opus, libogg; BSD).
#include <opusfile.h>

// MP3 / WAV stems: dr_mp3 / dr_wav (public domain or MIT-0,
// vita/third_party/dr_libs), implemented in dr_libs_impl.c.
#include "dr_mp3.h"
#include "dr_wav.h"
extern "C" drmp3_uint32 ghvita_drmp3_scan(drmp3* mp3, drmp3_uint64 spacing, drmp3_seek_point* points, drmp3_uint32 capacity,
                                          drmp3_uint64* total);  // dr_libs_impl.c

#include "song_files.h"

namespace ch {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// A folder's files and subfolders (names as stored).
void listDir(const std::string& dir, std::vector<std::string>& files, std::vector<std::string>& dirs) {
    files.clear(), dirs.clear();
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        struct stat st {};
        if (stat((dir + name).c_str(), &st) != 0) continue;
        (S_ISDIR(st.st_mode) ? dirs : files).push_back(name);
    }
    closedir(d);
    std::sort(dirs.begin(), dirs.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
}

// GH1's fonts have ASCII only: Clone Hero's rich-text tags (<color=...>)
// are dropped, accented Latin letters lose their accent, curly quotes and
// dashes become plain ones, and other characters '?'.
std::string cleanText(const std::string& s) {
    // U+00C0-U+00FF and U+0100-U+017F, one letter each.
    static constexpr char kLatin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    static constexpr char kLatinA[] =
        "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    static_assert(sizeof kLatin1 == 64 + 1 && sizeof kLatinA == 128 + 1);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '<') {
            const size_t end = s.find('>', i);
            if (end != std::string::npos) {
                i = end;
                continue;
            }
        }
        if (c >= 0x20 && c < 0x7F) {
            out += char(c);
            continue;
        }
        if (c < 0xC0) continue;  // a control character or a UTF-8 continuation byte
        auto next = [&](size_t k) { return i + k < s.size() ? unsigned(static_cast<unsigned char>(s[i + k])) & 0x3F : 0u; };
        unsigned u = c < 0xE0 ? (c & 0x1Fu) << 6 | next(1) : c < 0xF0 ? (c & 0x0Fu) << 12 | next(1) << 6 | next(2) : 0xFFFFu;
        if (u >= 0xC0 && u < 0x100) out += kLatin1[u - 0xC0];
        else if (u >= 0x100 && u < 0x180) out += kLatinA[u - 0x100];
        else if (u == 0xA0) out += ' ';
        else if (u == 0x2018 || u == 0x2019) out += '\'';
        else if (u == 0x201C || u == 0x201D) out += '"';
        else if (u >= 0x2010 && u <= 0x2015) out += '-';
        else if (u == 0x2026) out += "...";
        else out += '?';
    }
    return trim(out);
}

int toInt(const std::string& s, int def) {
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    return end && end != s.c_str() ? int(v) : def;
}

double toDouble(const std::string& s, double def) {
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end && end != s.c_str() ? v : def;
}

// --- the chart, between the file formats and GH1's Song ---------------------

// One note or chord of a difficulty, before chords are joined.
struct RawNote {
    int tick = 0, len = 0;
    uint8_t frets = 0;  // bit 0 green .. 4 orange; 0 with `open`
    bool open = false;
    enum Force : uint8_t { None, Hopo, Strum, Toggle } force = None;  // Toggle: .chart's N 5
    bool tap = false;
};
struct RawDiff {
    std::vector<RawNote> notes;
    std::vector<std::pair<int, int>> starPower;  // tick ranges
    std::vector<std::pair<int, int>> forceHopo, forceStrum, tap;  // .mid's ranges
};
struct RawChart {
    MidiFile tempo;  // track 0: tempo and time signatures (the source MIDI's, or built from a .chart)
    int resolution = 480;
    std::array<RawDiff, kDifficultyCount> diffs;
    int endTick = -1;           // the "end" event, if any
    double offsetMs = 0;        // .chart Offset
    std::vector<std::pair<int, std::string>> lyrics;  // tick, syllable (as stored)
    std::vector<std::pair<int, int>> lyricPhrases;    // tick range; end -1: not given
    std::vector<int> bassNotes, drumNotes;            // the ticks of the band's own parts, where the song has them
};

bool inRange(const std::vector<std::pair<int, int>>& ranges, int tick) {
    for (const auto& [a, b] : ranges)
        if (tick >= a && tick < b) return true;
    return false;
}

// The chart's syllables as lines of text, with the time each is sung. In a
// syllable a '-' at the end joins it to the next, '=' does with a hyphen, '+'
// holds the one before (no text), and the rest of the signs mark how it is
// sung. `ms`: a chart tick's time.
template <class Ms>
Lyrics buildLyrics(RawChart& rc, Ms ms) {
    Lyrics out;
    auto byTick = [](const auto& a, const auto& b) { return a.first < b.first; };
    std::stable_sort(rc.lyrics.begin(), rc.lyrics.end(), byTick);
    std::stable_sort(rc.lyricPhrases.begin(), rc.lyricPhrases.end(), byTick);
    const auto& phrases = rc.lyricPhrases;
    size_t phrase = 0;       // phrases started so far
    std::vector<int> lineEnd;  // each line's phrase end tick, or -1
    bool joined = false;     // the next syllable continues the word
    double lastMs = 0;
    constexpr size_t kLongLine = 44;
    for (const auto& [tick, stored] : rc.lyrics) {
        std::string t = cleanText(stored);
        const bool held = !t.empty() && t[0] == '+';
        while (!t.empty() && std::strchr("#^*%$/+", t.back())) t.pop_back();
        bool join = false, hyphen = false;
        if (!t.empty() && (t.back() == '-' || t.back() == '=')) join = true, hyphen = t.back() == '=', t.pop_back();
        while (!t.empty() && std::strchr("#^*%$/+", t.back())) t.pop_back();
        if (held) t.clear();
        for (char& c : t) c = c == '_' ? ' ' : c == '=' ? '-' : c;
        t = trim(t);
        if (t.empty()) {
            if (held && join && !out.empty() && !out.back().text.empty() && out.back().text.back() == ' ') {  // "+-": the word goes on
                out.back().text.pop_back();
                out.back().marks.back().second = out.back().text.size();
                joined = true;
            }
            continue;
        }
        bool newLine = out.empty();
        while (phrase < phrases.size() && phrases[phrase].first <= tick) ++phrase, newLine = true;
        const double at = ms(tick);
        if (!newLine && at - lastMs > (phrases.empty() ? 1500 : 6000)) newLine = true;
        if (!newLine && !joined && out.back().text.size() >= kLongLine) newLine = true;
        if (newLine) {
            out.push_back({});
            out.back().startMs = float(at);
            lineEnd.push_back(phrase > 0 ? phrases[phrase - 1].second : -1);
        }
        LyricLine& line = out.back();
        line.text += t;
        line.text += hyphen ? "-" : join ? "" : " ";
        line.marks.push_back({float(at), line.text.size()});
        joined = join, lastMs = at;
    }
    for (size_t i = 0; i < out.size(); ++i) {
        LyricLine& line = out[i];
        while (!line.text.empty() && line.text.back() == ' ') line.text.pop_back();
        for (auto& m : line.marks) m.second = std::min(m.second, line.text.size());
        const float last = line.marks.back().first;
        float end = lineEnd[i] >= 0 ? float(ms(lineEnd[i])) : last + 1500.0f;
        if (i + 1 < out.size()) end = std::min(end, out[i + 1].startMs);
        line.endMs = std::max(end, last);
    }
    return out;
}

// The cues that set the band playing and resting. A disc song has them in its
// EVENTS track ("bass_on" ... "bass_off"); without any, the guitarist and the
// band stand idle for the whole song. `times`: when the part's notes (or sung
// words) start and end, in ms. A rest longer than `restBeats` is stood out.
void bandCues(Song& song, const char* part, std::vector<std::pair<double, double>> times, double restBeats) {
    if (times.empty()) return;
    std::sort(times.begin(), times.end());
    auto cue = [&](double tick, const char* what) {
        // The game acts on a cue a beat before it: one in the song's first
        // beat would be over before the song starts.
        const int t = std::max(490, int(std::llround(tick)));
        song.events.push_back({float(song.tempo.tickToMs(t)), t, std::string(part) + what});
    };
    double on = song.tempo.msToTick(times[0].first), off = on;
    for (const auto& [startMs, endMs] : times) {
        const double start = song.tempo.msToTick(startMs), end = song.tempo.msToTick(endMs);
        if (start - off > restBeats * 480) {
            cue(on, "_on"), cue(off + 480, "_off");  // a beat to finish the last note
            on = start;
        }
        off = std::max({off, start, end});
    }
    cue(on, "_on"), cue(off + 480, "_off");
}

void addBandCues(Song& song, const RawChart& rc, const Lyrics& lyrics, double shift) {
    std::vector<std::pair<double, double>> guitar, bass, drums, words;
    for (const Gem& g : song.charts[kDifficultyCount - 1].gems) guitar.push_back({g.ms, g.ms + (g.noSustain ? 0 : g.durationMs)});
    if (guitar.empty()) return;
    const double scale = 480.0 / std::max(1, rc.resolution);
    auto part = [&](const std::vector<int>& ticks, std::vector<std::pair<double, double>>& out) {
        for (int t : ticks) out.push_back({song.tempo.tickToMs(t * scale) + shift, song.tempo.tickToMs(t * scale) + shift});
        if (out.empty()) out.push_back({guitar.front().first, guitar.back().second});  // no such part: the whole song
    };
    part(rc.bassNotes, bass);
    part(rc.drumNotes, drums);
    for (const LyricLine& line : lyrics)
        for (size_t i = 0; i < line.marks.size(); ++i) {
            const double at = line.marks[i].first;
            const bool last = i + 1 == line.marks.size();
            words.push_back({at, std::min(at + 400.0, last ? double(line.endMs) : double(line.marks[i + 1].first))});
        }
    bandCues(song, "gtr", guitar, 8);
    bandCues(song, "bass", bass, 8);
    bandCues(song, "drum", drums, 8);
    bandCues(song, "sing", words, 4);
    std::stable_sort(song.events.begin(), song.events.end(), [](const SongEvent& a, const SongEvent& b) { return a.ms < b.ms; });
    // The singer's mouth: open on each word, shut a little before the next.
    for (size_t i = 0; i < words.size(); ++i) {
        double end = std::min(words[i].second, words[i].first + 250);
        if (i + 1 < words.size()) end = std::min(end, words[i + 1].first - 60);
        song.singerEvents.push_back({float(words[i].first), float(std::max(end, words[i].first + 30))});
    }
}

Song finish(RawChart& rc, const IniInfo& ini, const char* what, Lyrics* lyrics) {
    Song song;
    const int res = std::max(1, rc.resolution);
    // The game counts 480 ticks a beat everywhere (the score of a sustain, the
    // beat the characters move to); most .chart files have 192. The song gets
    // 480; the notes below are compared in the chart's own ticks.
    const double scale = 480.0 / res;
    auto gameTick = [&](int tick) { return int(std::llround(tick * scale)); };
    if (res != 480) {
        rc.tempo.division = 480;
        for (MidiTrack& t : rc.tempo.tracks)
            for (MidiEvent& e : t.events) e.tick = uint32_t(std::llround(e.tick * scale));
    }
    song.tempo.build(rc.tempo);
    // Clone Hero's natural HOPO distance: 65/192 of a beat, or the song's own.
    const int hopoTicks = ini.hopoFrequency > 0 ? ini.hopoFrequency : ini.eighthNoteHopo ? res / 2 : res * 65 / 192;
    // Shorter notes have no sustain: GH1's 161 of 480 ticks, or the song's own.
    const int cutoff = ini.sustainCutoff > 0 ? ini.sustainCutoff : res * 161 / 480;
    const double shift = ini.delayMs + rc.offsetMs;
    auto ms = [&](double tick) { return song.tempo.tickToMs(tick * scale) + shift; };  // a chart tick's time
    int lastTick = 0, opens = 0, gems = 0;
    for (int d = 0; d < kDifficultyCount; ++d) {
        RawDiff& rd = rc.diffs[size_t(d)];
        std::stable_sort(rd.notes.begin(), rd.notes.end(), [](const RawNote& a, const RawNote& b) { return a.tick < b.tick; });
        Chart& chart = song.charts[size_t(d)];
        const RawNote* prev = nullptr;
        RawNote prevChord;
        for (size_t i = 0; i < rd.notes.size();) {
            RawNote c = rd.notes[i];
            size_t j = i + 1;
            for (; j < rd.notes.size() && rd.notes[j].tick == c.tick; ++j) {  // one chord
                const RawNote& n = rd.notes[j];
                c.frets |= n.frets;
                c.len = std::max(c.len, n.len);
                c.open = c.open || n.open;
                c.tap = c.tap || n.tap;
                if (n.force != RawNote::None) c.force = n.force;
            }
            i = j;
            if (c.frets == 0) {  // an open note: GH1 has none
                if (c.open) ++opens;
                continue;
            }
            if (inRange(rd.forceHopo, c.tick)) c.force = RawNote::Hopo;
            if (inRange(rd.forceStrum, c.tick)) c.force = RawNote::Strum;
            if (inRange(rd.tap, c.tick)) c.tap = true;
            const int count = std::popcount(static_cast<unsigned>(c.frets));
            const bool natural = prev && count == 1 && (c.frets & prev->frets) == 0 && c.tick - prev->tick <= hopoTicks;
            bool hopo = natural;
            if (c.force == RawNote::Hopo) hopo = true;
            else if (c.force == RawNote::Strum) hopo = false;
            else if (c.force == RawNote::Toggle) hopo = !natural;
            if (c.tap) hopo = true;  // GH1 has no taps: the nearest is a HOPO
            Gem g;
            g.tick = gameTick(c.tick);
            g.durationTicks = gameTick(c.tick + c.len) - g.tick;
            g.ms = float(ms(c.tick));
            g.durationMs = std::trunc(float(ms(c.tick + c.len)) - g.ms);
            g.frets = c.frets;
            g.hopo = hopo;
            g.noSustain = c.len == 0 || c.len < cutoff;
            chart.gems.push_back(g);
            prevChord = c;
            prev = &prevChord;
            lastTick = std::max(lastTick, c.tick + c.len);
        }
        for (const auto& [a, b] : rd.starPower) chart.phrases.push_back({gameTick(a), gameTick(b)});
        for (size_t p = 0; p < chart.phrases.size(); ++p) {
            StarPhrase& ph = chart.phrases[p];
            for (size_t i = 0; i < chart.gems.size(); ++i) {
                Gem& g = chart.gems[i];
                if (g.tick < ph.startTick || g.tick >= ph.endTick) continue;
                g.phrase = int(p);
                if (ph.firstGem < 0) ph.firstGem = int(i);
                ph.lastGem = int(i);
            }
        }
        gems += int(chart.gems.size());
    }
    if (gems == 0) throw std::runtime_error("no guitar notes");
    // A difficulty the chart lacks (many charts are Expert only) plays the
    // nearest one it has (the harder on a tie): Clone Hero hides it instead,
    // but GH1's difficulty screen offers all four.
    std::array<bool, kDifficultyCount> has{};
    for (int d = 0; d < kDifficultyCount; ++d) has[size_t(d)] = !song.charts[size_t(d)].gems.empty();
    for (int d = 0; d < kDifficultyCount; ++d) {
        if (has[size_t(d)]) continue;
        for (int k = 1; k < kDifficultyCount; ++k) {
            const int pick = d + k < kDifficultyCount && has[size_t(d + k)] ? d + k
                             : d - k >= 0 && has[size_t(d - k)]              ? d - k
                                                                            : -1;
            if (pick < 0) continue;
            song.charts[size_t(d)] = song.charts[size_t(pick)];
            static const char* const kNames[] = {"easy", "medium", "hard", "expert"};
            SDL_Log("ch: %s: no %s chart; it plays %s", what, kNames[d], kNames[pick]);
            break;
        }
    }
    song.endMs = rc.endTick > lastTick ? float(ms(rc.endTick)) : float(ms(lastTick)) + 2000.0f;
    const int beatsTo = std::max(lastTick, rc.endTick) + 4 * res;
    for (int tick = 0; tick <= beatsTo; tick += res) {
        const double measure = song.tempo.tickToMeasure(tick * scale);
        song.beats.push_back({float(ms(tick)), std::abs(measure - std::round(measure)) < 1e-6});
    }
    Lyrics words = buildLyrics(rc, ms);
    addBandCues(song, rc, words, shift);
    if (lyrics) *lyrics = std::move(words);
    if (opens) SDL_Log("ch: %s: %d open notes dropped (GH1 has none)", what, opens);
    return song;
}

// A lyrics event: "phrase_start", "phrase_end" or "lyric Hel-".
void songEvent(RawChart& rc, int tick, const std::string& ev) {
    if (ev.rfind("lyric ", 0) == 0) rc.lyrics.push_back({tick, ev.substr(6)});
    else if (ev == "phrase_start") rc.lyricPhrases.push_back({tick, -1});
    else if (ev == "phrase_end" && !rc.lyricPhrases.empty() && rc.lyricPhrases.back().second < 0) rc.lyricPhrases.back().second = tick;
}

// --- .chart (text) ----------------------------------------------------------

RawChart parseChart(const std::string& text) {
    RawChart rc;
    rc.resolution = 192;
    std::string section;
    std::vector<MidiEvent> sync;
    static const std::map<std::string, int> kDiffs = {
        {"easysingle", 0}, {"mediumsingle", 1}, {"hardsingle", 2}, {"expertsingle", 3}};
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = trim(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.size() >= 3 && uint8_t(line[0]) == 0xEF) line = trim(line.substr(3));  // UTF-8 BOM
        if (line.empty() || line == "{" || line == "}") continue;
        if (line.front() == '[' && line.back() == ']') {
            section = lower(line.substr(1, line.size() - 2));
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (section == "song") {
            if (lower(key) == "resolution") rc.resolution = std::max(1, toInt(value, 192));
            else if (lower(key) == "offset") rc.offsetMs = toDouble(value, 0) * 1000.0;
            continue;
        }
        const int tick = toInt(key, -1);
        if (tick < 0) continue;
        char type[8] = {};
        long a = 0, b = 0;
        const int n = std::sscanf(value.c_str(), "%7s %ld %ld", type, &a, &b);
        if (n < 1) continue;
        const std::string t = type;
        if (section == "synctrack") {
            MidiEvent e;
            e.tick = uint32_t(tick);
            e.status = 0xFF;
            if (t == "B" && n >= 2 && a > 0) {  // beats per minute x 1000
                const uint32_t us = uint32_t(std::llround(60000000000.0 / double(a)));
                e.data1 = 0x51;
                e.text = {char((us >> 16) & 0xFF), char((us >> 8) & 0xFF), char(us & 0xFF)};
                sync.push_back(e);
            } else if (t == "TS" && n >= 2 && a > 0) {  // numerator [denominator as a power of 2]
                e.data1 = 0x58;
                e.text = {char(a), char(n >= 3 ? b : 2), 24, 8};
                sync.push_back(e);
            }
        } else if (section == "events") {
            if (t == "E") {
                const size_t q = value.find('"'), q2 = value.rfind('"');
                const std::string ev = q == std::string::npos || q2 <= q ? "" : value.substr(q + 1, q2 - q - 1);
                if (ev == "end" || ev == "[end]") rc.endTick = tick;
                else songEvent(rc, tick, ev);
            }
        } else if (t == "N" && (section == "expertdrums" || section == "expertdoublebass")) {
            (section == "expertdrums" ? rc.drumNotes : rc.bassNotes).push_back(tick);
        } else if (auto it = kDiffs.find(section); it != kDiffs.end()) {
            RawDiff& rd = rc.diffs[size_t(it->second)];
            if (t == "N" && n >= 2) {
                RawNote note;
                note.tick = tick;
                note.len = n >= 3 ? int(std::max(0L, b)) : 0;
                if (a >= 0 && a <= 4) note.frets = uint8_t(1 << a);
                else if (a == 5) note.force = RawNote::Toggle;
                else if (a == 6) note.tap = true;
                else if (a == 7) note.open = true;
                else continue;
                rd.notes.push_back(note);
            } else if (t == "S" && n >= 3 && a == 2) {  // Star Power phrase
                rd.starPower.push_back({tick, tick + int(std::max(0L, b))});
            }
        }
    }
    std::stable_sort(sync.begin(), sync.end(), [](const MidiEvent& x, const MidiEvent& y) { return x.tick < y.tick; });
    rc.tempo.division = uint16_t(std::min(rc.resolution, 65535));
    rc.tempo.tracks.push_back({"", std::move(sync)});
    return rc;
}

// --- notes.mid --------------------------------------------------------------

const MidiTrack* findTrack(const MidiFile& midi, const char* name) {
    for (const MidiTrack& t : midi.tracks)
        if (t.name == name) return &t;
    return nullptr;
}

RawChart parseMidiChart(const MidiFile& midi, const MidiTrack& guitar) {
    RawChart rc;
    rc.resolution = midi.division;
    rc.tempo.division = midi.division;
    if (!midi.tracks.empty()) rc.tempo.tracks.push_back(midi.tracks[0]);
    // Star Power: note 116 for every difficulty (Rock Band / Clone Hero
    // charts), else GH1 / GH2's own note per difficulty (base + 7).
    bool has116 = false;
    for (const MidiEvent& e : guitar.events) has116 = has116 || (e.isNoteOn() && e.data1 == 116);
    std::array<int, 128> on;
    on.fill(-1);
    for (const MidiEvent& e : guitar.events) {
        if (!e.isNoteOn() && !e.isNoteOff()) continue;
        const int note = e.data1, tick = int(e.tick);
        if (note >= 128) continue;
        if (e.isNoteOn()) {
            if (on[size_t(note)] < 0) on[size_t(note)] = tick;
            continue;
        }
        const int start = on[size_t(note)];
        on[size_t(note)] = -1;
        if (start < 0) continue;
        if (note == 116) {
            for (RawDiff& rd : rc.diffs) rd.starPower.push_back({start, tick});
            continue;
        }
        if (note == 104) {  // tap section (all difficulties)
            for (RawDiff& rd : rc.diffs) rd.tap.push_back({start, std::max(tick, start + 1)});
            continue;
        }
        for (int d = 0; d < kDifficultyCount; ++d) {
            RawDiff& rd = rc.diffs[size_t(d)];
            const int rel = note - (60 + 12 * d);
            if (rel >= 0 && rel <= 4) {
                RawNote n;
                n.tick = start;
                n.len = tick - start;
                n.frets = uint8_t(1 << rel);
                rd.notes.push_back(n);
            } else if (rel == -1) {  // ENHANCED_OPENS
                RawNote n;
                n.tick = start;
                n.len = tick - start;
                n.open = true;
                rd.notes.push_back(n);
            } else if (rel == 5) {
                rd.forceHopo.push_back({start, std::max(tick, start + 1)});
            } else if (rel == 6) {
                rd.forceStrum.push_back({start, std::max(tick, start + 1)});
            } else if (rel == 7 && !has116) {
                rd.starPower.push_back({start, tick});
            }
        }
    }
    if (const MidiTrack* events = findTrack(midi, "EVENTS"))
        for (const MidiEvent& e : events->events)
            if (e.status == 0xFF && e.data1 == 0x01 && (e.text == "end" || e.text == "[end]")) rc.endTick = int(e.tick);
    // The band's own parts: any note of the Expert chart (2x kick included).
    auto partNotes = [&](const char* name, std::vector<int>& out) {
        if (const MidiTrack* t = findTrack(midi, name))
            for (const MidiEvent& e : t->events)
                if (e.isNoteOn() && e.data1 >= 95 && e.data1 <= 100) out.push_back(int(e.tick));
    };
    partNotes("PART BASS", rc.bassNotes);
    partNotes("PART DRUMS", rc.drumNotes);
    // Lyrics: the vocals' text events, a line per phrase note (105, or 106
    // for the second player's).
    if (const MidiTrack* vocals = findTrack(midi, "PART VOCALS")) {
        int start105 = -1, start106 = -1;
        std::vector<std::pair<int, int>> second;
        for (const MidiEvent& e : vocals->events) {
            if (e.status == 0xFF && (e.data1 == 0x05 || e.data1 == 0x01)) {
                if (!e.text.empty() && e.text[0] != '[') rc.lyrics.push_back({int(e.tick), e.text});
            } else if ((e.isNoteOn() || e.isNoteOff()) && (e.data1 == 105 || e.data1 == 106)) {
                int& start = e.data1 == 105 ? start105 : start106;
                if (e.isNoteOn()) start = int(e.tick);
                else if (start >= 0) (e.data1 == 105 ? rc.lyricPhrases : second).push_back({start, int(e.tick)}), start = -1;
            }
        }
        if (rc.lyricPhrases.empty()) rc.lyricPhrases = std::move(second);
    }
    return rc;
}

// --- audio ------------------------------------------------------------------

// opusfile reading a stdio FILE (with our larger buffer), as its own
// op_fopen does but without reopening the file.
int opusRead(void* f, unsigned char* ptr, int n) {
    const size_t got = std::fread(ptr, 1, size_t(n), static_cast<std::FILE*>(f));
    return got == 0 && std::ferror(static_cast<std::FILE*>(f)) ? -1 : int(got);
}
int opusSeek(void* f, opus_int64 offset, int whence) { return fseeko(static_cast<std::FILE*>(f), off_t(offset), whence); }
opus_int64 opusTell(void* f) { return opus_int64(ftello(static_cast<std::FILE*>(f))); }
int opusClose(void* f) { return std::fclose(static_cast<std::FILE*>(f)); }
constexpr OpusFileCallbacks kOpusFileCallbacks = {opusRead, opusSeek, opusTell, opusClose};

// dr_mp3 / dr_wav reading a stdio FILE (the two libraries' callbacks match).
size_t drRead(void* f, void* out, size_t n) { return std::fread(out, 1, n, static_cast<std::FILE*>(f)); }
template <class Origin>
unsigned drSeek(void* f, int offset, Origin origin) {
    const int whence = int(origin) == 0 ? SEEK_SET : int(origin) == 1 ? SEEK_CUR : SEEK_END;  // DR*_SEEK_SET / CUR / END
    return fseeko(static_cast<std::FILE*>(f), off_t(offset), whence) == 0;
}
template <class Int64>
unsigned drTell(void* f, Int64* cursor) {
    const off_t at = ftello(static_cast<std::FILE*>(f));
    *cursor = Int64(at);
    return at >= 0;
}

// --- MP3 index cache ----------------------------------------------------------
//
// An MP3's length and seek table take a pass over the whole file (~0.65 s
// for a 4-minute song on the Vita's card), and a song preview opens the song
// each time the cursor comes to it. The result is kept per file (identified
// by its path, size and modification time): in memory for the session, and
// as a small file in the cache folder (ux0:data/ghvita/cache/) for the next.

struct Mp3Index {
    uint64_t total = 0;
    std::vector<drmp3_seek_point> points;
};
std::string gCacheDir;  // "" : no files, memory only
bool gPeriodicLogs = false;  // setPeriodicLogs
SDL_Mutex* gMp3Lock = nullptr;
std::map<std::string, Mp3Index> gMp3Indexes;
constexpr char kMp3IndexMagic[8] = {'G', 'H', 'V', 'M', 'P', '3', 'I', '1'};

std::string mp3IndexFile(const std::string& key) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a
    for (unsigned char c : key) h = (h ^ c) * 1099511628211ull;
    char name[32];
    std::snprintf(name, sizeof(name), "mp3_%016llx.idx", static_cast<unsigned long long>(h));
    return gCacheDir + name;
}

struct Mp3Lock {
    Mp3Lock() {
        if (!gMp3Lock) gMp3Lock = SDL_CreateMutex();  // setCacheDir makes it before any thread
        SDL_LockMutex(gMp3Lock);
    }
    ~Mp3Lock() { SDL_UnlockMutex(gMp3Lock); }
};

bool loadMp3Index(const std::string& key, Mp3Index& out) {
    {
        Mp3Lock lock;
        if (auto it = gMp3Indexes.find(key); it != gMp3Indexes.end()) {
            out = it->second;
            return true;
        }
    }
    if (gCacheDir.empty()) return false;
    std::FILE* f = std::fopen(mp3IndexFile(key).c_str(), "rb");
    if (!f) return false;
    std::string data;
    char buf[8192];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) data.append(buf, n);
    std::fclose(f);
    size_t at = 0;
    auto u = [&](int n) -> uint64_t {
        uint64_t v = 0;
        if (at + size_t(n) > data.size()) return at = data.size() + 1, 0;
        for (int k = 0; k < n; ++k) v |= uint64_t(uint8_t(data[at + size_t(k)])) << (8 * k);
        at += size_t(n);
        return v;
    };
    if (data.size() < 8 || std::memcmp(data.data(), kMp3IndexMagic, 8) != 0) return false;
    at = 8;
    const uint64_t keyLen = u(4);
    if (keyLen > 4096 || at + keyLen > data.size() || data.compare(at, keyLen, key) != 0) return false;  // another file's
    at += keyLen;
    Mp3Index idx;
    idx.total = u(8);
    const uint64_t count = u(4);
    if (count > 100000) return false;
    idx.points.resize(size_t(count));
    for (drmp3_seek_point& p : idx.points) {
        p.seekPosInBytes = u(8), p.pcmFrameIndex = u(8);
        p.mp3FramesToDiscard = drmp3_uint16(u(2)), p.pcmFramesToDiscard = drmp3_uint16(u(2));
    }
    if (at > data.size()) return false;
    Mp3Lock lock;
    gMp3Indexes[key] = idx;
    out = std::move(idx);
    return true;
}

void saveMp3Index(const std::string& key, const Mp3Index& idx) {
    {
        Mp3Lock lock;
        if (gMp3Indexes.size() >= 64) gMp3Indexes.clear();
        gMp3Indexes[key] = idx;
    }
    if (gCacheDir.empty()) return;
    std::string data(kMp3IndexMagic, 8);
    auto u = [&](uint64_t v, int n) {
        for (int k = 0; k < n; ++k) data += char((v >> (8 * k)) & 0xFF);
    };
    u(key.size(), 4), data += key, u(idx.total, 8), u(idx.points.size(), 4);
    for (const drmp3_seek_point& p : idx.points) u(p.seekPosInBytes, 8), u(p.pcmFrameIndex, 8), u(p.mp3FramesToDiscard, 2), u(p.pcmFramesToDiscard, 2);
    const std::string path = mp3IndexFile(key), tmp = path + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    if (std::fclose(f) == 0 && ok) {
        std::remove(path.c_str());  // the Vita's rename does not replace
        std::rename(tmp.c_str(), path.c_str());
    } else {
        std::remove(tmp.c_str());
    }
}

bool isGuitarStem(const std::string& file) { return lower(file).rfind("guitar.", 0) == 0; }

bool endsWith(const std::string& s, const char* ext) {
    const size_t n = std::strlen(ext);
    return s.size() >= n && s.compare(s.size() - n, n, ext) == 0;
}

// The song's stems as one or two pairs of channels (see ch_songs.h): with
// `guitarApart`, the guitar stem in the first and the others mixed in the
// second; else all mixed in one. Each stem is Ogg Vorbis (stb_vorbis), Opus (opusfile, always 48 kHz), MP3
// (dr_mp3, with a seek table) or WAV (dr_wav).
class StemSource final : public PcmSource {
public:
    StemSource(const SongFiles& files, const std::vector<std::string>& names, bool guitarApart) : pairs_(guitarApart ? 2 : 1) {
        for (const std::string& name : names) {
            Stem s;
            s.name = name;
            s.pair = guitarApart && !isGuitarStem(name) ? 1 : 0;
            open(files, s);
            stems_.push_back(std::move(s));
        }
        if (rate_ == 0) rate_ = 44100;
    }
    ~StemSource() override {
        for (Stem& s : stems_) close(s);
    }
    bool any() const {
        for (const Stem& s : stems_)
            if (s.open()) return true;
        return false;
    }
    int channels() const override { return 2 * pairs_; }
    int sampleRate() const override { return rate_; }
    uint64_t lengthFrames() const override { return length_; }
    void decode(float* const* out, int frames) override {
        const uint64_t t0 = SDL_GetTicksNS();
        for (int c = 0; c < 2 * pairs_; ++c) std::fill(out[c], out[c] + frames, 0.0f);
        left_.resize(std::max(left_.size(), size_t(frames)));
        right_.resize(left_.size());
        float *left = left_.data(), *right = right_.data();
        for (Stem& s : stems_) {
            int got = 0;
            if (s.vorbis) {
                float* bufs[2] = {left, right};
                got = stb_vorbis_get_samples_float(s.vorbis, std::min(s.channels, 2), bufs, frames);
                if (s.channels == 1) std::memcpy(right, left, sizeof(float) * size_t(got));
            } else if (s.open()) {
                got = decodeInterleaved(s, left, right, frames);
            }
            float *l = out[2 * s.pair], *r = out[2 * s.pair + 1];
            for (int i = 0; i < got; ++i) l[i] += left[i], r[i] += right[i];
        }
        pos_ += uint64_t(frames);
        // The decode cost, once per 10 s of audio.
        decodeNs_ += SDL_GetTicksNS() - t0;
        decodedFrames_ += uint64_t(frames);
        if (decodedFrames_ >= uint64_t(rate_) * 10) {
            const double audioS = double(decodedFrames_) / rate_;
            if (gPeriodicLogs) SDL_Log("ch audio: %u stems, decode %.1f ms per s of audio", unsigned(stems_.size()), double(decodeNs_) / 1e6 / audioS);
            decodeNs_ = 0, decodedFrames_ = 0;
        }
    }
    void seek(uint64_t frame) override {
        if (frame == pos_) return;  // already there (the preview worker seeks ahead)
        for (Stem& s : stems_) {
            const uint64_t f = std::min<uint64_t>(frame, s.length);
            if (s.vorbis) stb_vorbis_seek(s.vorbis, unsigned(f));
            else if (s.opus) op_pcm_seek(s.opus, ogg_int64_t(f));
            else if (s.mp3) drmp3_seek_to_pcm_frame(s.mp3.get(), f);
            else if (s.wav) drwav_seek_to_pcm_frame(s.wav.get(), f);
        }
        pos_ = frame;
    }

private:
    struct Stem {
        std::string name;
        stb_vorbis* vorbis = nullptr;
        OggOpusFile* opus = nullptr;
        std::unique_ptr<drmp3> mp3;
        std::unique_ptr<drwav> wav;
        std::vector<drmp3_seek_point> seekPoints;  // bound to mp3
        std::FILE* file = nullptr;                 // mp3 / wav's (the others own theirs)
        bool indexCached = false;                  // mp3: its index came from the cache
        int channels = 0, pair = 0;
        uint64_t length = 0;
        bool open() const { return vorbis || opus || mp3 || wav; }
    };

    void open(const SongFiles& files, Stem& s) {
        const std::string what = files.path() + s.name;
        // A 64 KB stdio buffer: the default one would read the memory card
        // in many small pieces from the audio thread.
        std::FILE* f = files.openFile(s.name);
        if (!f) {
            SDL_Log("ch: %s: cannot open; silent", what.c_str());
            return;
        }
        int err = 0, rate = 0;
        const std::string name = lower(s.name);
        const uint64_t t0 = SDL_GetTicksNS();
        if (endsWith(name, ".opus")) {
            s.opus = op_open_callbacks(f, &kOpusFileCallbacks, nullptr, 0, &err);  // owns `f` once open
            if (!s.opus) {
                std::fclose(f);
                SDL_Log("ch: %s: cannot decode (opusfile error %d); silent", what.c_str(), err);
                return;
            }
            rate = 48000;
            s.channels = op_channel_count(s.opus, -1);
            const ogg_int64_t total = op_pcm_total(s.opus, -1);
            s.length = total > 0 ? uint64_t(total) : 0;
        } else if (endsWith(name, ".mp3")) {
            s.file = f;
            s.mp3 = std::make_unique<drmp3>();
            if (!drmp3_init(s.mp3.get(), drRead, drSeek, drTell, nullptr, f, nullptr)) {
                s.mp3.reset();
                close(s);
                SDL_Log("ch: %s: cannot decode (not MP3); silent", what.c_str());
                return;
            }
            rate = int(s.mp3->sampleRate);
            s.channels = int(s.mp3->channels);
            // One pass over the frame headers gives the length and a seek
            // table (a point a second, up to 20 minutes): seeking (previews,
            // restarts) then decodes from the nearest point, not from the start.
            // Kept per file (see Mp3Index), so the pass is made once.
            const std::string key = files.stamp(s.name);
            Mp3Index idx;
            const bool cached = loadMp3Index(key, idx);
            if (!cached) {
                idx.points.resize(1200);
                drmp3_uint64 total = 0;
                idx.points.resize(ghvita_drmp3_scan(s.mp3.get(), drmp3_uint64(std::max(1, rate)), idx.points.data(),
                                                    drmp3_uint32(idx.points.size()), &total));
                idx.total = total;
                saveMp3Index(key, idx);
            }
            s.seekPoints = std::move(idx.points);
            s.length = idx.total;
            if (!s.seekPoints.empty()) drmp3_bind_seek_table(s.mp3.get(), drmp3_uint32(s.seekPoints.size()), s.seekPoints.data());
            drmp3_seek_to_pcm_frame(s.mp3.get(), 0);
            s.indexCached = cached;
        } else if (endsWith(name, ".wav")) {
            s.file = f;
            s.wav = std::make_unique<drwav>();
            if (!drwav_init(s.wav.get(), drRead, drSeek, drTell, f, nullptr)) {
                s.wav.reset();
                close(s);
                SDL_Log("ch: %s: cannot decode (not a WAV dr_wav reads); silent", what.c_str());
                return;
            }
            rate = int(s.wav->sampleRate);
            s.channels = int(s.wav->channels);
            s.length = s.wav->totalPCMFrameCount;
        } else {
            s.vorbis = stb_vorbis_open_file(f, 1, &err, nullptr);  // closes `f` when it fails or is closed
            if (!s.vorbis) {
                SDL_Log("ch: %s: cannot decode (stb_vorbis error %d); silent", what.c_str(), err);
                return;
            }
            const stb_vorbis_info vi = stb_vorbis_get_info(s.vorbis);
            rate = int(vi.sample_rate);
            s.channels = vi.channels;
            s.length = stb_vorbis_stream_length_in_samples(s.vorbis);
        }
        if (s.mp3)
            SDL_Log("ch: %s: MP3 %d Hz, %.0f s, %u seek points (%s), opened in %.0f ms", what.c_str(), rate,
                    double(s.length) / std::max(1, rate), unsigned(s.seekPoints.size()), s.indexCached ? "cached" : "scanned",
                    double(SDL_GetTicksNS() - t0) / 1e6);
        if (rate_ == 0) rate_ = rate;
        if (rate != rate_) {
            SDL_Log("ch: %s: %d Hz, the song is %d Hz; silent", what.c_str(), rate, rate_);
            close(s);
            return;
        }
        length_ = std::max<uint64_t>(length_, s.length);
        if (s.channels > 2) SDL_Log("ch: %s: %d channels; only the first two play", what.c_str(), s.channels);
    }

    static void close(Stem& s) {
        if (s.vorbis) stb_vorbis_close(s.vorbis);
        if (s.opus) op_free(s.opus);
        if (s.mp3) drmp3_uninit(s.mp3.get());
        if (s.wav) drwav_uninit(s.wav.get());
        if (s.file) std::fclose(s.file);
        s.vorbis = nullptr, s.opus = nullptr, s.file = nullptr;
        s.mp3.reset(), s.wav.reset();
    }

    // Up to `frames` frames of an Opus / MP3 / WAV stem into left / right; the count.
    int decodeInterleaved(Stem& s, float* left, float* right, int frames) {
        const int ch = std::max(1, s.channels);
        if (interleaved_.size() < size_t(frames) * size_t(ch)) interleaved_.resize(size_t(frames) * size_t(ch));
        int got = 0;
        while (got < frames) {
            int n = 0;
            if (s.opus) {
                n = op_read_float(s.opus, interleaved_.data(), (frames - got) * ch, nullptr);
                if (n == OP_HOLE) continue;  // a gap in the stream: skip it
            } else if (s.mp3) {
                n = int(drmp3_read_pcm_frames_f32(s.mp3.get(), drmp3_uint64(frames - got), interleaved_.data()));
            } else if (s.wav) {
                n = int(drwav_read_pcm_frames_f32(s.wav.get(), drwav_uint64(frames - got), interleaved_.data()));
            }
            if (n <= 0) break;  // the end, or an error
            for (int i = 0; i < n; ++i) {
                left[got + i] = interleaved_[size_t(i * ch)];
                right[got + i] = interleaved_[size_t(i * ch + (ch > 1 ? 1 : 0))];
            }
            got += n;
        }
        return got;
    }

    std::vector<Stem> stems_;
    std::vector<float> interleaved_, left_, right_;
    int pairs_ = 1;
    int rate_ = 0;
    uint64_t length_ = 0, pos_ = 0;
    uint64_t decodeNs_ = 0, decodedFrames_ = 0;
};

// A source decoded ahead on its own thread, so the audio callback only
// copies. A song of 8 Opus stems (Neversoft's and Harmonix's charts: the
// drums alone are four) costs the Vita ~0.5 s per second of audio, in bursts
// that overran the callback's 23 ms, with memory card reads among them: the
// song stuttered. decode() waits only when the thread has fallen behind.
class ReadAhead final : public PcmSource {
public:
    static std::unique_ptr<PcmSource> wrap(std::unique_ptr<PcmSource> src) {
        std::unique_ptr<ReadAhead> r(new ReadAhead());
        r->channels_ = src->channels(), r->rate_ = src->sampleRate(), r->length_ = src->lengthFrames();
        r->ring_.assign(size_t(r->channels_), std::vector<float>(kFrames));
        r->lock_ = SDL_CreateMutex();
        r->cond_ = SDL_CreateCondition();
        if (!r->lock_ || !r->cond_) return src;
        r->src_ = std::move(src);
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, reinterpret_cast<void*>(&ReadAhead::threadMain));
        SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, r.get());
        SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "ghvita song audio");
        SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, 256 * 1024);  // the decoders' arrays are on the stack
        r->thread_ = SDL_CreateThreadWithProperties(props);
        SDL_DestroyProperties(props);
        if (!r->thread_) {
            SDL_Log("ch: no audio thread (%s); the song decodes in the audio callback", SDL_GetError());
            return std::move(r->src_);
        }
        return r;
    }
    ~ReadAhead() override {
        if (thread_) {
            SDL_LockMutex(lock_);
            quit_ = true;
            SDL_BroadcastCondition(cond_);
            SDL_UnlockMutex(lock_);
            SDL_WaitThread(thread_, nullptr);
        }
        if (cond_) SDL_DestroyCondition(cond_);
        if (lock_) SDL_DestroyMutex(lock_);
    }
    int channels() const override { return channels_; }
    int sampleRate() const override { return rate_; }
    uint64_t lengthFrames() const override { return length_; }
    void decode(float* const* out, int frames) override {
        SDL_LockMutex(lock_);
        for (int done = 0; done < frames;) {
            if (count_ == 0) {
                const uint64_t t0 = SDL_GetTicksNS();
                while (count_ == 0) SDL_WaitCondition(cond_, lock_);
                ++waits_, waitNs_ += SDL_GetTicksNS() - t0;
            }
            const size_t n = std::min({size_t(frames - done), count_, kFrames - read_});
            for (size_t c = 0; c < ring_.size(); ++c) std::copy_n(ring_[c].data() + read_, n, out[c] + done);
            read_ = (read_ + n) % kFrames, count_ -= n, pos_ += n, done += int(n);
        }
        low_ = std::min(low_, count_);
        SDL_BroadcastCondition(cond_);
        SDL_UnlockMutex(lock_);
    }
#if defined(__vita__)  // upstream patch 0081; tools/ch-songs-check.sh builds this file for the PC
    bool ready(uint64_t frames) override {
        SDL_LockMutex(lock_);
        const bool yes = count_ >= std::min<uint64_t>(frames, kFrames - kChunk);
        SDL_UnlockMutex(lock_);
        return yes;
    }
#endif
    // At once; ready() tells when the sound from there is decoded (decode() waits for it).
    void seek(uint64_t frame) override {
        SDL_LockMutex(lock_);
        if (frame != pos_) {
            pos_ = seekTo_ = frame;
            seeking_ = true;
            read_ = count_ = 0;
            SDL_BroadcastCondition(cond_);
        }
        SDL_UnlockMutex(lock_);
    }

private:
    static constexpr size_t kFrames = 1u << 17;  // 2.7 s at 48 kHz (2 MB for 4 channels)
    static constexpr size_t kChunk = 2048;       // divides kFrames
    ReadAhead() = default;
    static int SDLCALL threadMain(void* self) {
#if defined(__vita__)
        // The game's thread is on core 0, the GL thread on core 2.
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_1);
        // A new preview's thread decodes 2.7 s flat out while the one before
        // still plays. Equal threads take no turns on a core: the playing
        // one's stood still meanwhile, some of it holding lock_, the audio
        // callback waited for that and the game thread for the mixer (up to
        // 0.8 s at each move in Custom Songs). The new one gives way until
        // its sound is there.
        auto* r = static_cast<ReadAhead*>(self);
        r->normalPriority_ = sceKernelGetThreadCurrentPriority();
        r->givesWay_ = gThreads.fetch_add(1) > 0;
        if (r->givesWay_) sceKernelChangeThreadPriority(sceKernelGetThreadId(), r->normalPriority_ + 1);
        r->run();
        gThreads.fetch_sub(1);
        return 0;
#endif
        static_cast<ReadAhead*>(self)->run();
        return 0;
    }
    void run() {
        std::vector<std::vector<float>> chunk(ring_.size(), std::vector<float>(kChunk));
        std::vector<float*> ptr;
        for (auto& c : chunk) ptr.push_back(c.data());
        uint64_t reported = 0;
        SDL_LockMutex(lock_);
        while (!quit_) {
            if (seeking_) {
                seeking_ = false;
                const uint64_t to = seekTo_;
                SDL_UnlockMutex(lock_);
                src_->seek(to);
                SDL_LockMutex(lock_);
                continue;
            }
            if (kFrames - count_ < kChunk) {
#if defined(__vita__)
                if (givesWay_) {
                    givesWay_ = false;
                    sceKernelChangeThreadPriority(sceKernelGetThreadId(), normalPriority_);
                }
#endif
                SDL_WaitCondition(cond_, lock_);
                continue;
            }
            SDL_UnlockMutex(lock_);
            src_->decode(ptr.data(), int(kChunk));
            SDL_LockMutex(lock_);
            if (seeking_) continue;  // that chunk is from before the seek
            size_t at = (read_ + count_) % kFrames;
            for (size_t i = 0; i < kChunk;) {
                const size_t n = std::min(kChunk - i, kFrames - at);
                for (size_t c = 0; c < ring_.size(); ++c) std::copy_n(chunk[c].data() + i, n, ring_[c].data() + at);
                at = (at + n) % kFrames, i += n;
            }
            count_ += kChunk;
            SDL_BroadcastCondition(cond_);
            if (gPeriodicLogs && pos_ >= reported + uint64_t(rate_) * 10) {
                reported = pos_;
                const int low = int(low_ * 1000 / size_t(rate_)), waits = waits_, waitMs = int(waitNs_ / 1000000);
                low_ = kFrames, waits_ = 0, waitNs_ = 0;
                SDL_UnlockMutex(lock_);
                SDL_Log("ch audio: read ahead: lowest %d ms, %d waits (%d ms)", low, waits, waitMs);
                SDL_LockMutex(lock_);
            }
        }
        SDL_UnlockMutex(lock_);
    }

    std::unique_ptr<PcmSource> src_;  // the thread's
    int channels_ = 0, rate_ = 0;
    uint64_t length_ = 0;
    SDL_Thread* thread_ = nullptr;
    SDL_Mutex* lock_ = nullptr;
    SDL_Condition* cond_ = nullptr;  // sound arrived / was taken / seek / quit
    // Under lock_:
    std::vector<std::vector<float>> ring_;
    size_t read_ = 0, count_ = 0;
    uint64_t pos_ = 0, seekTo_ = 0;  // the next frame decode() gives
    bool seeking_ = false, quit_ = false;
    size_t low_ = kFrames;  // since the last log line
    int waits_ = 0;
    uint64_t waitNs_ = 0;
#if defined(__vita__)
    static inline std::atomic<int> gThreads{0};  // running now
    int normalPriority_ = 0;  // the thread's own
    bool givesWay_ = false;
#endif
};

// The stem files of a song, in stemNames() order: "<stem>.ogg", else .opus,
// .mp3, .wav (the first a stem has).
std::vector<std::string> stemFiles(const SongFiles& files) {
    std::map<std::string, std::string> byLower;
    for (const std::string& f : files.names()) byLower[lower(f)] = f;
    std::vector<std::string> out;
    for (const std::string& stem : stemNames())
        for (const char* ext : {".ogg", ".opus", ".mp3", ".wav"})
            if (auto it = byLower.find(stem + ext); it != byLower.end()) {
                out.push_back(it->second);
                break;
            }
    return out;
}

// What the menus know of each scanned song, by its path; the last loaded
// song's lyrics (both the main thread's only).
std::map<std::string, SongMeta> gMeta;
std::string gLyricsPath;
Lyrics gLyrics;

std::string idOf(const std::string& rel) {
    std::string id = "ch_";
    for (char c : lower(rel)) id += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    return id;
}

// The chart of a song's files: notes.mid, else notes.chart; "" when none.
std::string chartFile(const SongFiles& files) {
    const std::string mid = files.find("notes.mid");
    return mid.empty() ? files.find("notes.chart") : mid;
}

// A song folder or .sng at `path` (`rel` from the songs root) as a song, if it is one.
void addSong(const std::string& path, const std::string& rel, const std::string& label, std::vector<SongInfo>& out) {
    const std::unique_ptr<SongFiles> files = SongFiles::open(path);
    if (!files) return;
    const std::string chart = chartFile(*files);
    if (chart.empty()) {
        SDL_Log("ch: skipped %s: no notes.mid or notes.chart", path.c_str());
        return;
    }
    const std::vector<std::string> stems = stemFiles(*files);
    if (stems.empty()) {
        SDL_Log("ch: skipped %s: no audio (.ogg / .opus / .mp3 / .wav stems)", path.c_str());
        return;
    }
    const IniInfo ini = parseIni(files->iniText());
    if (ini.diffGuitar == -1) {
        SDL_Log("ch: skipped %s: no guitar part (diff_guitar -1)", path.c_str());
        return;
    }
    SongInfo s;
    s.id = idOf(rel);
    std::string base = rel;
    if (!base.empty() && base.back() == '/') base.pop_back();
    base = base.substr(base.find_last_of('/') + 1);
    if (files->package() && endsWith(lower(base), ".sng")) base.resize(base.size() - 4);
    s.name = ini.name.empty() ? cleanText(base) : ini.name;
    s.artist = ini.artist;
    s.audioPath = path;  // the folder (ending in '/') or the .sng
    s.midiPath = files->package() ? path + "/" + chart : path + chart;
    s.previewStartMs = float(ini.previewStartMs >= 0 ? ini.previewStartMs
                             : ini.songLengthMs > 0 ? ini.songLengthMs * 0.35 : 30000.0);
    s.previewEndMs = s.previewStartMs + 30000.0f;
    const bool guitarStem = isGuitarStem(stems[0]) && stems.size() > 1;
    for (int i = 0; i < (guitarStem ? 2 : 1); ++i) {
        for (float pan : {-1.0f, 1.0f}) {
            s.pans.push_back(pan);
            s.vols.push_back(1.0f);
            s.cores.push_back(guitarStem && i == 0 ? 1 : 0);
        }
    }
    s.foreignDisc = 0;
    s.foreignSong = int(out.size());
    s.foreignLabel = label;
    SongMeta meta;
    meta.difficulty = std::max(-1, ini.diffGuitar);
    meta.lengthMs = ini.songLengthMs;
    struct stat st {};
    if (stat((path.back() == '/' ? path.substr(0, path.size() - 1) : path).c_str(), &st) == 0) meta.addedTime = int64_t(st.st_mtime);
    gMeta[path] = meta;
    out.push_back(std::move(s));
}

void scanDir(const std::string& root, const std::string& rel, const std::string& label, int depth, std::vector<SongInfo>& out) {
    const std::string dir = root + rel;
    std::vector<std::string> files, dirs;
    listDir(dir, files, dirs);
    bool folderSong = false;
    for (const std::string& f : files) folderSong = folderSong || lower(f) == "song.ini";
    if (folderSong) {
        addSong(dir, rel, label, out);
        return;
    }
    // .sng packages here: songs of this folder's label.
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    for (const std::string& f : files)
        if (endsWith(lower(f), ".sng")) addSong(dir + f, rel + f, label, out);
    if (depth >= 6) return;
    for (const std::string& d : dirs) {
        std::string childLabel = label;
        if (depth == 0) {  // a song directly in songs/, or a pack
            std::vector<std::string> f2, d2;
            listDir(dir + d + "/", f2, d2);
            bool isSong = false;
            for (const std::string& f : f2) isSong = isSong || lower(f) == "song.ini";
            childLabel = isSong ? "Custom Songs" : cleanText(d);
        }
        scanDir(root, rel + d + "/", childLabel, depth + 1, out);
    }
}

}  // namespace

IniInfo parseIni(const std::string& text) {
    IniInfo ini;
    bool inSong = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = trim(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.size() >= 3 && uint8_t(line[0]) == 0xEF) line = trim(line.substr(3));  // UTF-8 BOM
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[') {
            inSong = lower(line) == "[song]";
            continue;
        }
        if (!inSong) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = lower(trim(line.substr(0, eq)));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "name") ini.name = cleanText(value);
        else if (key == "artist") ini.artist = cleanText(value);
        else if (key == "charter" || key == "frets") {
            if (ini.charter.empty()) ini.charter = cleanText(value);
        } else if (key == "preview_start_time") ini.previewStartMs = toDouble(value, -1);
        else if (key == "song_length") ini.songLengthMs = toDouble(value, 0);
        else if (key == "delay") ini.delayMs = toDouble(value, 0);
        else if (key == "video_start_time") ini.videoStartMs = toDouble(value, 0);
        else if (key == "hopo_frequency") ini.hopoFrequency = std::max(0, toInt(value, 0));
        else if (key == "eighthnote_hopo") ini.eighthNoteHopo = value == "1" || lower(value) == "true";
        else if (key == "sustain_cutoff_threshold") ini.sustainCutoff = std::max(0, toInt(value, 0));
        else if (key == "diff_guitar") ini.diffGuitar = toInt(value, -2);
    }
    return ini;
}

void setPeriodicLogs(bool on) { gPeriodicLogs = on; }

void setCacheDir(const std::string& dir) {
    if (!gMp3Lock) gMp3Lock = SDL_CreateMutex();
    gCacheDir = dir.empty() || dir.back() == '/' ? dir : dir + "/";
}

const std::vector<std::string>& stemNames() {
    static const std::vector<std::string> k = {"guitar", "song",     "rhythm",  "bass",    "keys",    "vocals",  "vocals_1",
                                               "vocals_2", "drums", "drums_1", "drums_2", "drums_3", "drums_4", "backing"};
    return k;
}

std::vector<SongInfo> scan(const std::string& root) {
    std::vector<SongInfo> out;
    const uint64_t t0 = SDL_GetTicksNS();
    scanDir(root, "", "Custom Songs", 0, out);
    SDL_Log("ch: %u Clone Hero songs in %s (%.0f ms)", unsigned(out.size()), root.c_str(), double(SDL_GetTicksNS() - t0) / 1e6);
    return out;
}

Song songFromChart(const std::string& chartText, const IniInfo& ini, Lyrics* lyrics) {
    RawChart rc = parseChart(chartText);
    return finish(rc, ini, "notes.chart", lyrics);
}

Song songFromMidi(const MidiFile& midi, const IniInfo& ini, Lyrics* lyrics) {
    if (const MidiTrack* guitar = findTrack(midi, "PART GUITAR")) {
        RawChart rc = parseMidiChart(midi, *guitar);
        return finish(rc, ini, "notes.mid", lyrics);
    }
    if (findTrack(midi, "T1 GEMS")) return buildSong(midi);  // a GH1-format MIDI
    throw std::runtime_error("notes.mid has no PART GUITAR track");
}

const Lyrics* loadedLyrics(const SongInfo& info) {
    return info.audioPath == gLyricsPath && !gLyrics.empty() ? &gLyrics : nullptr;
}

const SongMeta* songMeta(const SongInfo& info) {
    const auto it = gMeta.find(info.audioPath);
    return it == gMeta.end() ? nullptr : &it->second;
}

Song loadSong(const SongInfo& info) {
    const std::unique_ptr<SongFiles> files = SongFiles::open(info.audioPath);
    if (!files) throw std::runtime_error("cannot read " + info.audioPath);
    const IniInfo ini = parseIni(files->iniText());
    const std::string chartName = chartFile(*files);
    std::string chart;
    if (chartName.empty() || !files->read(chartName, chart)) throw std::runtime_error("cannot read " + info.midiPath);
    const uint64_t t0 = SDL_GetTicksNS();
    const bool midi = endsWith(lower(chartName), ".mid");
    gLyricsPath = info.audioPath, gLyrics.clear();
    Song song = midi ? songFromMidi(parseMidi(Bytes(chart.begin(), chart.end())), ini, &gLyrics) : songFromChart(chart, ini, &gLyrics);
    SDL_Log("ch: %s: %u / %u / %u / %u notes (easy..expert), %u lines of lyrics, %.0f ms", info.midiPath.c_str(),
            unsigned(song.charts[0].gems.size()), unsigned(song.charts[1].gems.size()), unsigned(song.charts[2].gems.size()),
            unsigned(song.charts[3].gems.size()), unsigned(gLyrics.size()),
            double(SDL_GetTicksNS() - t0) / 1e6);
    return song;
}

std::unique_ptr<PcmSource> openAudio(const SongInfo& info) {
    const std::unique_ptr<SongFiles> files = SongFiles::open(info.audioPath);
    if (!files) return nullptr;
    // The channel layout was fixed at scan time.
    auto src = std::make_unique<StemSource>(*files, stemFiles(*files), info.pans.size() == 4);
    if (!src->any()) return nullptr;
    return ReadAhead::wrap(std::move(src));
}

}  // namespace ch
