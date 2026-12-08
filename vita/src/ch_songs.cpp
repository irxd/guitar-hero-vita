// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: Clone Hero song folders as GH1 songs. See ch_songs.h.
#include "ch_songs.h"

// Log lines use %u with unsigned(): the Vita's SDL_Log prints %zu as "zu".

#include <SDL3/SDL.h>
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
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
// are dropped and other characters become '?'.
std::string cleanText(const std::string& s) {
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
        if (c >= 0x20 && c < 0x7F) out += char(c);
        else if (c >= 0xC0) out += '?';  // a UTF-8 lead byte; continuation bytes (0x80-0xBF) are skipped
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
};

bool inRange(const std::vector<std::pair<int, int>>& ranges, int tick) {
    for (const auto& [a, b] : ranges)
        if (tick >= a && tick < b) return true;
    return false;
}

Song finish(RawChart& rc, const IniInfo& ini, const char* what) {
    Song song;
    song.tempo.build(rc.tempo);
    const int res = std::max(1, rc.resolution);
    // Clone Hero's natural HOPO distance: 65/192 of a beat, or the song's own.
    const int hopoTicks = ini.hopoFrequency > 0 ? ini.hopoFrequency : ini.eighthNoteHopo ? res / 2 : res * 65 / 192;
    // Shorter notes have no sustain: GH1's 161 of 480 ticks, or the song's own.
    const int cutoff = ini.sustainCutoff > 0 ? ini.sustainCutoff : res * 161 / 480;
    const double shift = ini.delayMs + rc.offsetMs;
    auto ms = [&](double tick) { return song.tempo.tickToMs(tick) + shift; };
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
            g.tick = c.tick;
            g.durationTicks = c.len;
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
        for (const auto& [a, b] : rd.starPower) chart.phrases.push_back({a, b});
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
        const double measure = song.tempo.tickToMeasure(tick);
        song.beats.push_back({float(ms(tick)), std::abs(measure - std::round(measure)) < 1e-6});
    }
    if (opens) SDL_Log("ch: %s: %d open notes dropped (GH1 has none)", what, opens);
    return song;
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
            if (t == "E" && value.find("end") != std::string::npos) {
                const size_t q = value.find('"');
                const std::string ev = q == std::string::npos ? "" : value.substr(q + 1, value.rfind('"') - q - 1);
                if (ev == "end" || ev == "[end]") rc.endTick = tick;
            }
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

bool endsWith(const std::string& s, const char* ext) {
    const size_t n = std::strlen(ext);
    return s.size() >= n && s.compare(s.size() - n, n, ext) == 0;
}

// The song's stems mixed in fixed pairs of channels (see ch_songs.h); each
// stem is Ogg Vorbis (stb_vorbis), Opus (opusfile, always 48 kHz), MP3
// (dr_mp3, with a seek table) or WAV (dr_wav).
class StemSource final : public PcmSource {
public:
    StemSource(const SongFiles& files, const std::vector<std::string>& names) {
        for (const std::string& name : names) {
            Stem s;
            s.name = name;
            if (!name.empty()) open(files, s);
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
    int channels() const override { return 2 * int(stems_.size()); }
    int sampleRate() const override { return rate_; }
    uint64_t lengthFrames() const override { return length_; }
    void decode(float* const* out, int frames) override {
        const uint64_t t0 = SDL_GetTicksNS();
        for (size_t i = 0; i < stems_.size(); ++i) {
            Stem& s = stems_[i];
            float* left = out[2 * i];
            float* right = out[2 * i + 1];
            int got = 0;
            if (s.vorbis) {
                float* bufs[2] = {left, right};
                got = stb_vorbis_get_samples_float(s.vorbis, std::min(s.channels, 2), bufs, frames);
                if (s.channels == 1) std::memcpy(right, left, sizeof(float) * size_t(got));
            } else if (s.open()) {
                got = decodeInterleaved(s, left, right, frames);
            }
            std::fill(left + got, left + frames, 0.0f);
            std::fill(right + got, right + frames, 0.0f);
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
        int channels = 0;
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
    std::vector<float> interleaved_;
    int rate_ = 0;
    uint64_t length_ = 0, pos_ = 0;
    uint64_t decodeNs_ = 0, decodedFrames_ = 0;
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
    const bool guitarStem = lower(stems[0]).rfind("guitar.", 0) == 0 && stems.size() > 1;
    for (size_t i = 0; i < stems.size(); ++i) {
        for (float pan : {-1.0f, 1.0f}) {
            s.pans.push_back(pan);
            s.vols.push_back(1.0f);
            s.cores.push_back(guitarStem && i == 0 ? 1 : 0);
        }
    }
    s.foreignDisc = 0;
    s.foreignSong = int(out.size());
    s.foreignLabel = label;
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

Song songFromChart(const std::string& chartText, const IniInfo& ini) {
    RawChart rc = parseChart(chartText);
    return finish(rc, ini, "notes.chart");
}

Song songFromMidi(const MidiFile& midi, const IniInfo& ini) {
    if (const MidiTrack* guitar = findTrack(midi, "PART GUITAR")) {
        RawChart rc = parseMidiChart(midi, *guitar);
        return finish(rc, ini, "notes.mid");
    }
    if (findTrack(midi, "T1 GEMS")) return buildSong(midi);  // a GH1-format MIDI
    throw std::runtime_error("notes.mid has no PART GUITAR track");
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
    Song song = midi ? songFromMidi(parseMidi(Bytes(chart.begin(), chart.end())), ini) : songFromChart(chart, ini);
    SDL_Log("ch: %s: %u / %u / %u / %u notes (easy..expert), %.0f ms", info.midiPath.c_str(),
            unsigned(song.charts[0].gems.size()), unsigned(song.charts[1].gems.size()), unsigned(song.charts[2].gems.size()),
            unsigned(song.charts[3].gems.size()),
            double(SDL_GetTicksNS() - t0) / 1e6);
    return song;
}

std::unique_ptr<PcmSource> openAudio(const SongInfo& info) {
    const std::unique_ptr<SongFiles> files = SongFiles::open(info.audioPath);
    if (!files) return nullptr;
    std::vector<std::string> stems = stemFiles(*files);
    // The layout was fixed at scan time (two channels per stem); a stem added
    // or removed since would shift it, so keep to the scanned count.
    stems.resize(info.pans.size() / 2, "");
    auto src = std::make_unique<StemSource>(*files, stems);
    if (!src->any()) return nullptr;
    return src;
}

}  // namespace ch
