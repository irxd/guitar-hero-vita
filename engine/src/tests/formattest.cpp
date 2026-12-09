// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// formattest <PS2 disc image or folder>: checks the data layer against the PS2 disc.
//   - opens the disc (timed), loads the QB globals, the song list (89 songs) and the tuning;
//   - loads every song chart (songs/<id>.pak.ps2 except *_gfx / *_sfx) and counts the notes the way
//     tools/ps2/chart_compare.py does (expect 423,237);
//   - decodes every QB file (.qb / .mqb / .sqb / .nqb) in every .pak.ps2 (expect 1,439, 0 bad, 0 unused bytes);
//   - every guitarist body pak links gd04's highway material to its highway image;
//   - every listed song's audio opens as six MSVp channels (87; 2 sync tests have none; 8 with a shorter stem).
// Exit 0 only when every check passes.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "audio/msv.h"
#include "audio/song_player.h"
#include "data/disc.h"
#include "data/pak.h"
#include "data/qb.h"
#include "data/qbkey.h"
#include "data/scene.h"
#include "game/chart.h"
#include "game/song_db.h"
#include "game/tuning.h"
#include "script/globals.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}

double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

bool endsWith(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = s[s.size() - suffix.size() + i];
        if (a >= 'A' && a <= 'Z') a = char(a - 'A' + 'a');
        if (a != suffix[i]) return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: formattest <GH3 PS2 disc image (.iso) or folder>\n");
        return 2;
    }
    try {
        auto t0 = std::chrono::steady_clock::now();
        std::string error;
        auto disc = Disc::open(argv[1], error);
        const double openMs = msSince(t0);
        if (!disc) {
            std::printf("disc: %s\n", error.c_str());
            return 1;
        }
        const std::vector<std::string> files = disc->list();
        std::printf("disc: %s opened in %.1f ms, %zu files\n", argv[1], openMs, files.size());
        check(disc->exists("MUSIC/F/FC3DB2E8.IMF") || disc->exists("pak/qb.pak.ps2"), "pak/qb.pak.ps2 present");
        check(disc->exists("songs\\SlowRide.pak.ps2") && disc->exists("/Pak/QB.PAK.PS2"), "case / slash-insensitive lookup");

        t0 = std::chrono::steady_clock::now();
        disc->loadNames();
        std::printf("names: %zu (%.0f ms)\n", qbkey::names().size(), msSince(t0));

        t0 = std::chrono::steady_clock::now();
        Globals globals;
        globals.load(*disc);
        std::printf("globals: %zu from %zu QB files (%.0f ms)\n", globals.size(), globals.files(), msSince(t0));
        check(globals.files() > 0 && globals.size() > 0, "globals loaded");

        SongDb songs;
        const bool songsOk = songs.load(globals);
        std::printf("songs: %zu:", songs.songs().size());
        for (size_t i = 0; i < songs.songs().size() && i < 6; ++i) std::printf(" %s", songs.songs()[i].name.c_str());
        std::printf(" ...\n");
        check(songsOk && songs.songs().size() == 89, "89 songs in the song list");

        Tuning tuning;
        const bool tuningOk = tuning.load(globals);
        std::printf("tuning: check_time_early %.3f late %.3f, hammer early %.3f late %.3f\n", tuning.checkTimeEarly,
                    tuning.checkTimeLate, tuning.hammerTimeEarly, tuning.hammerTimeLate);
        check(tuningOk, "Tuning::load");

        // Charts: every song pak (as chart_compare.py lists them), notes summed over parts and difficulties.
        t0 = std::chrono::steady_clock::now();
        size_t charts = 0, chartFail = 0;
        uint64_t notes = 0;
        for (const std::string& f : files) {
            if (f.size() < 6 || !endsWith(f, ".pak.ps2") || f.find('/') == std::string::npos) continue;
            const std::string dir = f.substr(0, f.rfind('/'));
            if (dir != "songs" && dir != "SONGS") continue;
            if (endsWith(f, "_gfx.pak.ps2") || endsWith(f, "_sfx.pak.ps2")) continue;
            const std::string id = f.substr(dir.size() + 1, f.size() - dir.size() - 1 - 8);
            try {
                Chart c = loadChart(*disc, id);
                ++charts;
                for (size_t p = 0; p < size_t(Part::Count); ++p)
                    for (int d = 0; d < kDifficulties; ++d) notes += c.notes(Part(p), d).size();
            } catch (const std::exception& e) {
                ++chartFail;
                std::printf("  chart %s: %s\n", id.c_str(), e.what());
            }
        }
        size_t songChartFail = 0;
        for (const SongInfo& s : songs.songs()) {
            try {
                loadChart(*disc, s.name);
            } catch (const std::exception& e) {
                ++songChartFail;
                std::printf("  song %s: %s\n", s.name.c_str(), e.what());
            }
        }
        std::printf("charts: %zu loaded, %zu failed, %llu notes; song list charts failed: %zu (%.0f ms)\n", charts, chartFail,
                    static_cast<unsigned long long>(notes), songChartFail, msSince(t0));
        check(charts == 90 && chartFail == 0, "90 song paks load");
        check(songChartFail == 0, "every listed song has a chart");
        check(notes == 423237, "423,237 notes (tools/ps2/chart_compare.py)");

        // Every listed song's audio opens as six channels; 8 have a stem shorter than the others.
        // Only sync-test songs (synctest*) may have none on the disc.
        size_t audioOk = 0, uneven = 0, noAudio = 0, audioFail = 0;
        for (const SongInfo& s : songs.songs()) {
            MsvSource src;
            MsvStream msv;
            std::string err;
            if (!songAudioSource(*disc, s.name, SongAudio::Kind::Song, src, err)) {
                if (s.name.rfind("synctest", 0) == 0) {
                    ++noAudio;
                } else {
                    ++audioFail;
                    std::printf("  song %s audio: %s\n", s.name.c_str(), err.c_str());
                }
                continue;
            }
            if (!msv.open(src, err) || msv.channels() != 6) {
                ++audioFail;
                std::printf("  song %s audio: %s\n", s.name.c_str(), err.empty() ? "not 6 channels" : err.c_str());
                continue;
            }
            ++audioOk;
            // Each channel's ADPCM byte count, at 0x0C of its header (block k).
            uint8_t h0[16], h[16];
            src.read(0, h0, 16);
            for (int k = 1; k < 6; ++k) {
                src.read(uint64_t(k) * MsvStream::kBlock, h, 16);
                if (std::memcmp(h0 + 12, h + 12, 4) != 0) {
                    ++uneven;
                    break;
                }
            }
        }
        std::printf("song audio: %zu of %zu open (6 channels), %zu with uneven stems, %zu sync tests without\n", audioOk,
                    songs.songs().size(), uneven, noAudio);
        check(audioFail == 0 && audioOk == 87 && uneven == 8, "every song's audio opens (87; 8 with uneven stems)");

        // Every QB in every pak.
        t0 = std::chrono::steady_clock::now();
        const uint32_t qbTypes[] = {qbkey::key(".qb"), qbkey::key(".mqb"), qbkey::key(".sqb"), qbkey::key(".nqb")};
        size_t paks = 0, dummies = 0, pakFail = 0, qbFiles = 0, qbBad = 0, sections = 0, scripts = 0, imgRenamed = 0;
        uint64_t unusedTotal = 0;
        for (const std::string& f : files) {
            if (!endsWith(f, ".pak.ps2")) continue;
            if (disc->size(f).value_or(0) < 64) {  // the 47-byte "Dummy file" stubs (song _gfx / _sfx)
                char head[13] = {};
                if (disc->size(f).value_or(0) >= 12) disc->readRange(f, 0, head, 12);
                if (std::string(head) == "\\\\Dummy file") {
                    ++dummies;
                    continue;
                }
            }
            try {
                Pak pak = Pak::load(*disc, f);
                ++paks;
                for (const PakEntry& e : pak.entries()) {
                    if (e.type == qbkey::key(".img") && e.name != e.fullName) ++imgRenamed;
                    bool isQb = false;
                    for (uint32_t t : qbTypes) isQb |= e.type == t;
                    if (!isQb) continue;
                    ++qbFiles;
                    try {
                        size_t unused = 0;
                        auto span = pak.data(e);
                        qb::File q = qb::decode(span.first, span.second, &unused);
                        sections += q.sections.size();
                        for (const qb::Section& s : q.sections) scripts += s.value.type == qb::Type::Script;
                        unusedTotal += unused;
                        if (unused) {
                            ++qbBad;
                            if (qbBad <= 10) std::printf("  %s entry at %#zx: %zu unused bytes\n", f.c_str(), e.pos, unused);
                        }
                    } catch (const std::exception& ex) {
                        ++qbBad;
                        if (qbBad <= 10) std::printf("  %s entry at %#zx: %s\n", f.c_str(), e.pos, ex.what());
                    }
                }
            } catch (const std::exception& ex) {
                ++pakFail;
                std::printf("  pak %s: %s\n", f.c_str(), ex.what());
            }
        }
        std::printf("paks: %zu + %zu dummy stubs (%zu failed); qb files %zu, sections %zu, scripts %zu, bad %zu, unused bytes %llu (%.0f ms)\n",
                    paks, dummies, pakFail, qbFiles, sections, scripts, qbBad, static_cast<unsigned long long>(unusedTotal), msSince(t0));
        check(paks == 704 && dummies == 180 && pakFail == 0, "884 .pak.ps2 files: 704 paks load, 180 dummy stubs");
        check(qbFiles == 1439 && qbBad == 0 && unusedTotal == 0, "1,439 QB files, 0 bad, 0 unused bytes");

        // Images known by a second name: 879 named by their pak's loader script (LoadAsset desc,
        // e.g. the main menu's backdrop) and 166 zone-pak entries carrying two keys of their own
        // (end credits, global, soundcheck) [C: data].
        std::printf("pak images with a second name: %zu\n", imgRenamed);
        check(imgRenamed == 879 + 166, "1,045 pak images with a second name (879 from loader scripts)");
        {
            bool backdrop = false;
            try {
                const Pak menu = Pak::load(*disc, "pak/flow_state/main_menu_fs/main_menu_fs.pak.ps2");
                for (const PakEntry& e : menu.entries())
                    backdrop |= e.type == qbkey::key(".img") && e.fullName == qbkey::key("menu_main_bg") && e.name == qbkey::key("GH3_Main_Menu_BG");
            } catch (const std::exception& ex) {
                std::printf("  main_menu_fs: %s\n", ex.what());
            }
            check(backdrop, "main_menu_fs names menu_main_bg GH3_Main_Menu_BG (its loader script)");
        }
        // The fonts under the names gd04 asks for: text_a1 (its fallback) and buttonsxenon (the
        // "\b<n>" glyphs) are the PS2's text_a4 and buttonsps2 (data/pak.cpp).
        {
            bool a1 = false, buttons = false;
            try {
                const Pak global = Pak::load(*disc, "zones/global/global.pak.ps2");
                for (const PakEntry& e : global.entries()) {
                    a1 |= e.type == qbkey::key(".fnt") && e.fullName == qbkey::key("text_a1");
                    buttons |= e.type == qbkey::key(".fnt") && e.fullName == qbkey::key("buttonsxenon");
                }
            } catch (const std::exception& ex) {
                std::printf("  global: %s\n", ex.what());
            }
            check(a1 && buttons, "global pak has the fonts text_a1 and buttonsxenon (PS2 text_a4, buttonsps2)");
        }

        // Highway surfaces: every guitarist body's pak (musician_body desc_id Guitarist_<Name>_Outfit*,
        // its `pak` path as gd04's band::pakPath writes it) gives gd04's highway material
        // sys_<Name>_1_highway_sys_<Name>_1_highway, linked to an .img of that pak (data/pak.cpp).
        {
            size_t bodies = 0, linked = 0, absent = 0;
            const qb::Value* arr = globals.find(qbkey::key("musician_body"));
            if (arr && arr->arr)
                for (const qb::Value& d : arr->arr->values) {
                    if (!d.st) continue;
                    const qb::Value* id = d.st->find(qbkey::key("desc_id"));
                    const qb::Value* pak = d.st->find(qbkey::key("pak"));
                    if (!id || !pak || (pak->type != qb::Type::String && pak->type != qb::Type::WString)) continue;
                    const std::string desc = qbkey::name(id->key);
                    const size_t o = desc.find("_Outfit");
                    if (desc.rfind("Guitarist_", 0) != 0 || o == std::string::npos) continue;
                    const std::string name = desc.substr(10, o - 10);
                    const size_t slash = pak->str.find_last_of("\\/");
                    const std::string path = "DATA/COMPRESSED/PAK/" + (slash == std::string::npos ? pak->str : pak->str.substr(slash + 1)) + ".xen";
                    if (!disc->exists(path)) {  // a cut character (BoneMan_*): its pak is not on the PS2 disc
                        ++absent;
                        continue;
                    }
                    ++bodies;
                    try {
                        const Pak p = Pak::load(*disc, path);
                        const uint32_t want = qbkey::key("sys_" + name + "_1_highway_sys_" + name + "_1_highway");
                        bool ok = false;
                        for (const PakEntry& e : p.entries()) {
                            if (e.type != qbkey::key(".scn")) continue;
                            auto [b, n] = p.data(e);
                            for (const scene::Material& m : scene::parse(b, n, scene::Kind::Scn).materials)
                                if (m.key == want && !m.textures.empty())
                                    for (const PakEntry& i : p.entries())
                                        if (i.type == qbkey::key(".img") && (i.fullName == m.textures[0] || i.name == m.textures[0])) ok = true;
                        }
                        if (ok) ++linked;
                        else std::printf("  highway: %s (%s): no linked material\n", desc.c_str(), path.c_str());
                    } catch (const std::exception& e) {
                        std::printf("  highway: %s (%s): %s\n", desc.c_str(), path.c_str(), e.what());
                    }
                }
            std::printf("highway surfaces: %zu of %zu guitarist bodies (%zu more without a pak on the disc)\n", linked, bodies, absent);
            check(bodies > 0 && linked == bodies, "every guitarist body pak links gd04's highway material");
        }

        // A stream read from the disc's own files.
        uint8_t magic[4] = {0, 0, 0, 0};
        if (disc->exists("MUSIC/F/FC3DB2E8.IMF")) {
            disc->readRange("music\\f\\fc3db2e8.imf", 0, magic, 4);
            std::printf("MUSIC/F/FC3DB2E8.IMF: %llu bytes, magic %.4s\n",
                        static_cast<unsigned long long>(*disc->size("MUSIC/F/FC3DB2E8.IMF")), reinterpret_cast<char*>(magic));
            check(magic[0] == 'M' && magic[1] == 'S' && magic[2] == 'V' && magic[3] == 'p', "IMF readRange (MSVp)");
        } else {
            std::printf("MUSIC/F/FC3DB2E8.IMF: not in this source (folder without MUSIC/)\n");
        }
    } catch (const std::exception& e) {
        std::printf("error: %s\n", e.what());
        return 1;
    }
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
