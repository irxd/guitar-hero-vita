// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Desktop check of the Clone Hero song reader (vita/src/ch_songs.cpp):
// .chart and notes.mid parsing into GH1 charts (HOPO rules, forced / tap /
// open notes, Star Power, sustains, the end), song.ini, the folder scan
// (packs, labels, stem layout), .sng packages and WAV stems. Run by
// tools/ch-songs-check.sh.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "ch_songs.h"
#include "song_files.h"

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.6f; }

void writeFile(const std::string& path, const std::string& text) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) std::abort();
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

// A 16-bit PCM WAV: `seconds` of a 440 Hz tone (left) and silence (right).
std::string wavFile(int rate, double seconds) {
    const uint32_t frames = uint32_t(rate * seconds), bytes = frames * 4;
    std::string w;
    auto u32 = [&](uint32_t v) { for (int k = 0; k < 4; ++k) w += char((v >> (8 * k)) & 0xFF); };
    auto u16 = [&](uint32_t v) { w += char(v & 0xFF), w += char((v >> 8) & 0xFF); };
    w += "RIFF", u32(36 + bytes), w += "WAVEfmt ", u32(16), u16(1), u16(2), u32(uint32_t(rate)), u32(uint32_t(rate) * 4), u16(4), u16(16);
    w += "data", u32(bytes);
    for (uint32_t i = 0; i < frames; ++i) u16(uint16_t(int16_t(std::lround(12000 * std::sin(i * 2 * M_PI * 440 / rate))))), u16(0);
    return w;
}

// A .sng package (version 1) of `files`, with song.ini's keys as metadata.
std::string sngFile(const std::vector<std::pair<std::string, std::string>>& meta,
                    const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out = "SNGPKG";
    auto u = [](std::string& o, uint64_t v, int n) { for (int k = 0; k < n; ++k) o += char((v >> (8 * k)) & 0xFF); };
    u(out, 1, 4);
    uint8_t mask[16];
    for (int k = 0; k < 16; ++k) mask[k] = uint8_t(37 * k + 11), out += char(mask[k]);
    std::string m;
    u(m, meta.size(), 8);
    for (const auto& [k, v] : meta) u(m, k.size(), 4), m += k, u(m, v.size(), 4), m += v;
    u(out, m.size(), 8), out += m;
    uint64_t indexLen = 8;
    for (const auto& f : files) indexLen += 1 + f.first.size() + 16;
    uint64_t at = out.size() + 8 + indexLen + 8;  // past the index and the data length
    std::string idx;
    u(idx, files.size(), 8);
    for (const auto& [name, data] : files) idx += char(name.size()), idx += name, u(idx, data.size(), 8), u(idx, at, 8), at += data.size();
    u(out, idx.size(), 8), out += idx;
    uint64_t total = 0;
    for (const auto& f : files) total += f.second.size();
    u(out, total, 8);
    for (const auto& f : files)
        for (size_t i = 0; i < f.second.size(); ++i) out += char(uint8_t(f.second[i]) ^ mask[i & 15] ^ uint8_t(i & 0xFF));
    return out;
}

// Decodes `seconds` of `audio` from `fromFrame`; the peak of the first channel.
float peakOf(PcmSource& audio, uint64_t fromFrame, double seconds) {
    const int n = int(audio.sampleRate() * seconds);
    std::vector<std::vector<float>> bufs(size_t(audio.channels()), std::vector<float>(size_t(n)));
    std::vector<float*> ptr;
    for (auto& b : bufs) ptr.push_back(b.data());
    audio.seek(fromFrame);
    audio.decode(ptr.data(), n);
    float peak = 0;
    for (float v : bufs[0]) peak = std::max(peak, std::fabs(v));
    return peak;
}

const char* kChart = R"([Song]
{
  Resolution = 192
  Offset = 0
}
[SyncTrack]
{
  0 = TS 4
  0 = B 120000
}
[Events]
{
  1536 = E "end"
}
[ExpertSingle]
{
  0 = N 0 0
  0 = S 2 400
  64 = N 1 0
  192 = N 2 96
  384 = N 0 0
  384 = N 1 0
  448 = N 2 0
  448 = N 5 0
  576 = N 7 0
  768 = N 4 0
  768 = N 6 0
}
[EasySingle]
{
  0 = N 0 0
}
)";

void chartCheck() {
    const Song s = ch::songFromChart(kChart, {});
    const Chart& x = s.charts[3];
    check(x.gems.size() == 6, ".chart: 6 expert gems (the open note dropped)");
    if (x.gems.size() != 6) return;
    check(near(x.gems[0].ms, 0) && !x.gems[0].hopo, ".chart: first gem at 0 ms, strummed");
    check(x.gems[1].hopo && near(x.gems[1].ms, 166.7f), ".chart: 64 ticks after a different fret: natural HOPO");
    check(!x.gems[2].hopo && near(x.gems[2].ms, 500) && !x.gems[2].noSustain && near(x.gems[2].durationMs, 250),
          ".chart: 128 ticks later: strummed, a 250 ms sustain");
    check(x.gems[2].tick == 480 && x.gems[2].durationTicks == 240, ".chart: 192 ticks a beat become the game's 480");
    check(x.gems[3].frets == 0x03 && !x.gems[3].hopo, ".chart: a chord, strummed");
    check(!x.gems[4].hopo, ".chart: N 5 turns a natural HOPO into a strum");
    check(x.gems[5].hopo && x.gems[5].frets == 0x10, ".chart: a tap note plays as a HOPO");
    check(x.phrases.size() == 1 && x.phrases[0].firstGem == 0 && x.phrases[0].lastGem == 3, ".chart: Star Power over gems 0-3");
    check(near(s.endMs, 4000), ".chart: the end event at 4000 ms");
    check(s.charts[0].gems.size() == 1, ".chart: easy has its own gem");
    check(s.charts[1].gems.size() == 1 && s.charts[2].gems.size() == 6,
          ".chart: missing medium plays easy, missing hard plays expert (the nearest chart the song has)");
    check(!s.beats.empty() && s.beats[0].measure && near(s.beats[1].ms, 500), ".chart: beat lines every 500 ms");
}

MidiEvent note(uint32_t tick, int n, bool on) {
    MidiEvent e;
    e.tick = tick;
    e.status = on ? 0x90 : 0x80;
    e.data1 = uint8_t(n);
    e.data2 = on ? 100 : 0;
    return e;
}

void midiCheck() {
    MidiFile m;
    m.division = 480;
    MidiTrack tempo;
    MidiEvent t;
    t.status = 0xFF, t.data1 = 0x51, t.text = {char(0x07), char(0xA1), char(0x20)};  // 500000 us a beat
    tempo.events.push_back(t);
    MidiTrack g;
    g.name = "PART GUITAR";
    for (MidiEvent e : {note(0, 116, true), note(0, 96, true), note(0, 84, true), note(120, 96, false), note(120, 84, false),
                        note(480, 101, true), note(480, 97, true), note(600, 97, false), note(600, 101, false),
                        note(960, 116, false), note(960, 98, true), note(1440, 98, false)})
        g.events.push_back(e);
    MidiTrack ev;
    ev.name = "EVENTS";
    MidiEvent end;
    end.tick = 1920, end.status = 0xFF, end.data1 = 0x01, end.text = "[end]";
    ev.events.push_back(end);
    m.tracks = {tempo, g, ev};
    const Song s = ch::songFromMidi(m, {});
    const Chart& x = s.charts[3];
    check(x.gems.size() == 3, ".mid: 3 expert gems");
    if (x.gems.size() != 3) return;
    check(x.gems[0].noSustain, ".mid: a 120-tick note has no sustain (GH1's cutoff)");
    check(x.gems[1].hopo, ".mid: note 101 forces a HOPO 480 ticks after the last");
    check(!x.gems[2].hopo && !x.gems[2].noSustain && near(x.gems[2].durationMs, 500), ".mid: a 480-tick sustain, strummed");
    check(x.phrases.size() == 1 && x.phrases[0].lastGem == 1, ".mid: note 116 Star Power over gems 0-1 (ends before 960)");
    check(s.charts[2].gems.size() == 1, ".mid: hard has its gem");
    check(near(s.endMs, 2000), ".mid: [end] at 2000 ms");
}

void lyricsCheck() {
    std::string c = kChart;
    c.replace(c.find("  1536 = E"), 0, R"(  0 = E "phrase_start"
  0 = E "lyric Hel-"
  96 = E "lyric lo"
  192 = E "lyric +"
  192 = E "lyric well="
  288 = E "lyric known#"
  384 = E "phrase_end"
  768 = E "phrase_start"
  768 = E "lyric The end"
)");
    ch::Lyrics l;
    ch::songFromChart(c, {}, &l);
    check(l.size() == 2, "lyrics: two lines");
    if (l.size() != 2) return;
    check(l[0].text == "Hello well-known" && l[1].text == "The end", "lyrics: syllables joined into words");
    check(l[0].marks.size() == 4 && l[0].marks[0].second == 3 && near(l[0].marks[1].first, 250) && l[0].marks[1].second == 6,
          "lyrics: how far each syllable gets, and when");
    check(near(l[0].startMs, 0) && near(l[0].endMs, 1000) && near(l[1].startMs, 2000) && near(l[1].endMs, 3500), "lyrics: the lines' times");
    ch::songFromChart(kChart, {}, &l);
    check(l.empty(), "lyrics: a chart without any has none");

    MidiFile m;
    m.division = 480;
    MidiTrack tempo, g, v;
    g.name = "PART GUITAR", v.name = "PART VOCALS";
    g.events = {note(0, 96, true), note(120, 96, false)};
    auto lyric = [](uint32_t tick, const char* t) {
        MidiEvent e;
        e.tick = tick, e.status = 0xFF, e.data1 = 0x05, e.text = t;
        return e;
    };
    v.events = {note(0, 105, true), lyric(0, "One"), lyric(0, "[idle]"), lyric(480, "two"), note(960, 105, false),
                note(1920, 105, true), lyric(1920, "three"), note(2400, 105, false)};
    m.tracks = {tempo, g, v};
    ch::songFromMidi(m, {}, &l);
    check(l.size() == 2 && l[0].text == "One two" && l[1].text == "three" && near(l[0].endMs, 1000), "lyrics: PART VOCALS, a line a phrase note");
}

// The cues the band plays by, as "name@tick".
std::string cues(const Song& s, const char* part) {
    std::string out;
    for (const SongEvent& e : s.events)
        if (e.text.rfind(part, 0) == 0) out += e.text + "@" + std::to_string(e.tick) + " ";
    return out;
}

void bandCheck() {
    const Song plain = ch::songFromChart(kChart, {});
    check(cues(plain, "gtr") == "gtr_on@490 gtr_off@2400 ", "band: the guitarist plays from the first note to the last");
    check(cues(plain, "bass") == "bass_on@490 bass_off@2400 " && cues(plain, "drum") == "drum_on@490 drum_off@2400 ",
          "band: bass and drums play the whole song when it has no parts for them");
    check(cues(plain, "sing").empty() && plain.singerEvents.empty(), "band: nobody sings a song without lyrics");
    std::string c = kChart;
    c += "[ExpertDrums]\n{\n  768 = N 0 0\n  960 = N 1 0\n  9600 = N 0 0\n}\n[ExpertDoubleBass]\n{\n  384 = N 0 0\n}\n";
    c.replace(c.find("  1536 = E"), 0, "  768 = E \"lyric La\"\n  960 = E \"lyric la\"\n  3840 = E \"lyric oh\"\n");
    ch::IniInfo late;
    const Song s = ch::songFromChart(c, late);
    check(cues(s, "drum") == "drum_on@1920 drum_off@2880 drum_on@24000 drum_off@24480 ", "band: the drummer follows the drum part, resting in its gaps");
    check(cues(s, "bass") == "bass_on@960 bass_off@1440 ", "band: the bassist follows the bass part");
    check(cues(s, "sing").rfind("sing_on@1920 sing_off@", 0) == 0 && cues(s, "sing").find("sing_on@9600") != std::string::npos,
          "band: the singer follows the lyrics");
    check(s.singerEvents.size() == 3 && near(s.singerEvents[0].first, 2000) && s.singerEvents[0].second < s.singerEvents[1].first,
          "band: the mouth opens on each word");
    check(std::is_sorted(s.events.begin(), s.events.end(), [](const SongEvent& a, const SongEvent& b) { return a.ms < b.ms; }), "band: cues in time order");
    late.delayMs = 500;
    check(cues(ch::songFromChart(c, late), "bass") == "bass_on@1440 bass_off@1920 ", "band: the song's delay moves the cues");
}

// A real song's cues, to read.
void printCues(const Song& s) {
    std::string line;
    for (const SongEvent& e : s.events) line += " " + e.text + "@" + std::to_string(int(e.ms / 1000)) + "s";
    std::printf("     cues:%s\n", line.c_str());
}

void iniCheck() {
    const ch::IniInfo ini = ch::parseIni(
        "\xEF\xBB\xBF[Song]\r\nname = <color=red>Caf\xC3\xA9</color> Song\r\nartist = Band\r\npreview_start_time = 45000\r\n"
        "delay = 120\r\ndiff_guitar = 4\r\n[other]\r\nname = wrong\r\n");
    check(ini.name == "Cafe Song", "song.ini: rich text dropped, accents dropped");
    check(ch::parseIni("[song]\nname = \xE6\x97\xA5 \xC5\x81\xE2\x80\x99s\n").name == "? L's", "song.ini: other letters as '?'");
    check(ini.artist == "Band" && ini.previewStartMs == 45000 && ini.delayMs == 120 && ini.diffGuitar == 4, "song.ini: fields");
    ch::IniInfo late;
    late.delayMs = 100;
    check(near(ch::songFromChart(kChart, late).charts[3].gems[0].ms, 100), "song.ini: delay moves the notes later");
}

void scanCheck(const std::string& root) {
    const std::string r = root + "/";
    mkdir(r.c_str(), 0777);
    mkdir((r + "My Pack").c_str(), 0777);
    mkdir((r + "My Pack/Song One").c_str(), 0777);
    writeFile(r + "My Pack/Song One/song.ini", "[song]\nname = One\nartist = A\n");
    writeFile(r + "My Pack/Song One/notes.chart", kChart);
    writeFile(r + "My Pack/Song One/song.ogg", "x");
    mkdir((r + "Two").c_str(), 0777);
    writeFile(r + "Two/song.ini", "[song]\nname = Two\n");
    writeFile(r + "Two/notes.chart", kChart);
    writeFile(r + "Two/Guitar.ogg", "x");
    writeFile(r + "Two/song.ogg", "x");
    writeFile(r + "Two/drums.mp3", "x");
    mkdir((r + "NoAudio").c_str(), 0777);
    writeFile(r + "NoAudio/song.ini", "[song]\nname = Silent\n");
    writeFile(r + "NoAudio/notes.chart", kChart);
    writeFile(r + "NoAudio/song.m4a", "x");
    mkdir((r + "Wav").c_str(), 0777);
    writeFile(r + "Wav/song.ini", "[song]\nname = Wave\n");
    writeFile(r + "Wav/notes.chart", kChart);
    writeFile(r + "Wav/song.wav", wavFile(44100, 3));
    // .sng packages: one in the pack, one at the top (a song of "Custom Songs").
    const std::string sng = sngFile({{"name", "Packed"}, {"artist", "P"}, {"delay", "100"}},
                                    {{"notes.chart", kChart}, {"guitar.wav", wavFile(44100, 3)}, {"song.wav", wavFile(44100, 3)}});
    writeFile(r + "My Pack/packed.sng", sng);
    writeFile(r + "Loose.sng", sngFile({}, {{"notes.chart", kChart}, {"song.wav", wavFile(44100, 1)}}));
    writeFile(r + "Broken.sng", "SNGPKG\1\0\0\0 cut short");
    const std::vector<SongInfo> songs = ch::scan(r);
    check(songs.size() == 5, "scan: five songs (no audio and a broken .sng skipped)");
    auto byName = [&](const char* n) -> const SongInfo* {
        for (const SongInfo& s : songs)
            if (s.name == n) return &s;
        return nullptr;
    };
    const SongInfo *one = byName("One"), *two = byName("Two"), *wav = byName("Wave"), *packed = byName("Packed"), *loose = byName("Loose");
    check(one && two && wav && packed && loose, "scan: the five by name (a package without a name: its file name)");
    if (!one || !two || !wav || !packed || !loose) return;
    check(one->foreignLabel == "My Pack" && two->foreignLabel == "Custom Songs", "scan: pack label, and Custom Songs for a top-level song");
    check(packed->foreignLabel == "My Pack" && loose->foreignLabel == "Custom Songs", "scan: .sng labels as folders'");
    check(one->pans.size() == 2 && one->cores == std::vector<int>{0, 0}, "scan: song.ogg alone: 2 channels, none muted on a miss");
    check(two->pans.size() == 4 && two->cores == std::vector<int>{1, 1, 0, 0}, "scan: guitar.ogg first and muted on a miss, the other stems mixed");
    const ch::SongMeta* meta = ch::songMeta(*one);
    check(meta && meta->difficulty == -1 && meta->addedTime > 0, "scan: what the song list sorts by");
    check(one->foreign() && one->id == "ch_my_pack_song_one_", "scan: id and foreign");
    check(ch::loadSong(*two).charts[3].gems.size() == 6, "scan: loadSong reads the chart");
    check(ch::openAudio(*one) == nullptr, "scan: a stem that is not Ogg does not open");
    if (auto a = ch::openAudio(*wav)) {
        check(a->sampleRate() == 44100 && a->lengthFrames() == 3 * 44100, "wav: 44100 Hz, 3 s");
        check(peakOf(*a, 44100, 1) > 0.3f, "wav: a tone after a seek");
    } else {
        check(false, "wav: opens");
    }
    // The package: its metadata as song.ini, its chart and masked stems.
    check(packed->pans.size() == 4 && packed->cores == std::vector<int>{1, 1, 0, 0}, ".sng: guitar.wav first and muted on a miss");
    const Song ps = ch::loadSong(*packed);
    check(ps.charts[3].gems.size() == 6 && near(ps.charts[3].gems[0].ms, 100), ".sng: the chart, moved by its metadata's delay");
    if (auto a = ch::openAudio(*packed)) {
        check(a->lengthFrames() == 3 * 44100, ".sng: the stems' length");
        check(peakOf(*a, 0, 1) > 0.3f && peakOf(*a, 2 * 44100, 0.5) > 0.3f, ".sng: unmasked sound, from the start and after a seek");
    } else {
        check(false, ".sng: audio opens");
    }
    if (auto f = ch::SongFiles::open(r + "My Pack/packed.sng")) {
        std::string chart;
        check(f->read("notes.chart", chart) && chart == kChart, ".sng: a file reads back byte for byte");
        check(f->iniText().find("delay = 100") != std::string::npos, ".sng: metadata as song.ini text");
    } else {
        check(false, ".sng: opens");
    }
}

// A real song folder (given on the command line, read only): scanned
// through a link in the scratch root, its chart loaded and 10 s of its audio
// decoded from the middle, timed.
void realSong(const std::string& root, const std::string& folder) {
    const std::string r = root + "/real/";
    mkdir(r.c_str(), 0777);
    const bool sng = folder.size() > 4 && folder.compare(folder.size() - 4, 4, ".sng") == 0;
    const std::string link = r + (sng ? "song.sng" : "song");
    unlink((r + "song").c_str());
    unlink((r + "song.sng").c_str());
    if (symlink(folder.c_str(), link.c_str()) != 0) return check(false, ("real: link " + folder).c_str());
    const std::vector<SongInfo> songs = ch::scan(r);
    check(songs.size() == 1, ("real: scanned " + folder).c_str());
    if (songs.size() != 1) return;
    const SongInfo& s = songs[0];
    const Song song = ch::loadSong(s);
    check(!song.charts[3].gems.empty(), ("real: " + s.name + " has expert notes").c_str());
    printCues(song);
    auto audio = ch::openAudio(s);
    check(audio != nullptr, ("real: " + s.name + " audio opens").c_str());
    if (!audio) return;
    const int rate = audio->sampleRate(), channels = audio->channels(), n = rate * 10;
    std::vector<std::vector<float>> bufs(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(n)));
    std::vector<float*> ptr;
    for (auto& b : bufs) ptr.push_back(b.data());
    audio->seek(audio->lengthFrames() / 2);
    const auto t0 = std::chrono::steady_clock::now();
    audio->decode(ptr.data(), n);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    float peak = 0;
    for (const auto& b : bufs)
        for (float v : b) peak = std::max(peak, std::fabs(v));
    std::printf("     %s - %s: %d Hz, %d channels, %.1f s long, %.0f ms song end; 10 s decoded in %.1f ms, peak %.2f\n",
                s.artist.c_str(), s.name.c_str(), rate, channels, double(audio->lengthFrames()) / rate, double(song.endMs), ms, peak);
    check(peak > 0.01f, ("real: " + s.name + " decodes sound").c_str());
    // A seek lands where decoding from the start gets to (MP3: the seek table).
    const uint64_t at = audio->lengthFrames() / 3 + 12345;
    const int win = 8192, settle = rate / 20;  // Opus decoders settle over the first ms after a seek: 50 ms not compared
    std::vector<std::vector<float>> a(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(win))), b = a;
    std::vector<float*> pa, pb;
    for (auto& v : a) pa.push_back(v.data());
    for (auto& v : b) pb.push_back(v.data());
    audio->seek(at);
    audio->decode(pa.data(), win);
    auto linear = ch::openAudio(s);
    std::vector<std::vector<float>> skip(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(rate)));
    std::vector<float*> ps;
    for (auto& v : skip) ps.push_back(v.data());
    for (uint64_t done = 0; done < at;) {
        const int n = int(std::min<uint64_t>(uint64_t(rate), at - done));
        linear->decode(ps.data(), n);
        done += uint64_t(n);
    }
    linear->decode(pb.data(), win);
    float diff = 0;
    for (size_t c = 0; c < a.size(); ++c)
        for (int i = settle; i < win; ++i) diff = std::max(diff, std::fabs(a[c][size_t(i)] - b[c][size_t(i)]));
    std::printf("     seek to %.2f s vs decoding up to it: largest difference %.5f\n", double(at) / rate, double(diff));
    check(diff < 0.05f, ("real: " + s.name + " seeks to the right sample (Opus: not bit-exact after a seek)").c_str());
    // Opened again (an MP3: its index from the cache): the same length and the same samples after the seek.
    auto again = ch::openAudio(s);
    std::vector<std::vector<float>> c = a;
    std::vector<float*> pc;
    for (auto& v : c) pc.push_back(v.data());
    again->seek(at);
    again->decode(pc.data(), win);
    bool same = again->lengthFrames() == audio->lengthFrames();
    for (size_t k = 0; k < a.size(); ++k) same = same && c[k] == a[k];
    check(same, ("real: " + s.name + " opened again: same length and samples").c_str());
}

}  // namespace

int main(int argc, char** argv) {
    chartCheck();
    midiCheck();
    iniCheck();
    lyricsCheck();
    bandCheck();
    const std::string root = argc > 1 ? argv[1] : "/tmp/ch_songs_check";
    scanCheck(root);
    mkdir((root + "/cache").c_str(), 0777);
    ch::setCacheDir(root + "/cache/");
    for (int i = 2; i < argc; ++i) realSong(root, argv[i]);
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "all passed", failures);
    return failures ? 1 : 0;
}
