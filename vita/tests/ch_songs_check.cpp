// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Desktop check of the Clone Hero song reader (vita/src/ch_songs.cpp):
// .chart and notes.mid parsing into GH1 charts (HOPO rules, forced / tap /
// open notes, Star Power, sustains, the end), song.ini, and the folder scan
// (packs, labels, stem layout). Run by tools/ch-songs-check.sh.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "ch_songs.h"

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

void iniCheck() {
    const ch::IniInfo ini = ch::parseIni(
        "\xEF\xBB\xBF[Song]\r\nname = <color=red>Caf\xC3\xA9</color> Song\r\nartist = Band\r\npreview_start_time = 45000\r\n"
        "delay = 120\r\ndiff_guitar = 4\r\n[other]\r\nname = wrong\r\n");
    check(ini.name == "Caf? Song", "song.ini: rich text dropped, non-ASCII as '?'");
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
    writeFile(r + "NoAudio/song.mp3", "x");
    const std::vector<SongInfo> songs = ch::scan(r);
    check(songs.size() == 2, "scan: two songs (one without .ogg audio skipped)");
    if (songs.size() != 2) return;
    const SongInfo& one = songs[0].name == "One" ? songs[0] : songs[1];
    const SongInfo& two = songs[0].name == "One" ? songs[1] : songs[0];
    check(one.foreignLabel == "My Pack" && two.foreignLabel == "Custom Songs", "scan: pack label, and Custom Songs for a top-level song");
    check(one.pans.size() == 2 && one.cores == std::vector<int>{0, 0}, "scan: song.ogg alone: 2 channels, none muted on a miss");
    check(two.pans.size() == 4 && two.cores == std::vector<int>{1, 1, 0, 0}, "scan: guitar.ogg first and muted on a miss");
    check(one.foreign() && one.id == "ch_my_pack_song_one_", "scan: id and foreign");
    check(ch::loadSong(two).charts[3].gems.size() == 6, "scan: loadSong reads the chart");
    check(ch::openAudio(one) == nullptr, "scan: a stem that is not Ogg does not open");
}

// A real song folder (given on the command line, read only): scanned
// through a link in the scratch root, its chart loaded and 10 s of its audio
// decoded from the middle, timed.
void realSong(const std::string& root, const std::string& folder) {
    const std::string r = root + "/real/";
    mkdir(r.c_str(), 0777);
    const std::string link = r + "song";
    unlink(link.c_str());
    if (symlink(folder.c_str(), link.c_str()) != 0) return check(false, ("real: link " + folder).c_str());
    const std::vector<SongInfo> songs = ch::scan(r);
    check(songs.size() == 1, ("real: scanned " + folder).c_str());
    if (songs.size() != 1) return;
    const SongInfo& s = songs[0];
    const Song song = ch::loadSong(s);
    check(!song.charts[3].gems.empty(), ("real: " + s.name + " has expert notes").c_str());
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
}

}  // namespace

int main(int argc, char** argv) {
    chartCheck();
    midiCheck();
    iniCheck();
    scanCheck(argc > 1 ? argv[1] : "/tmp/ch_songs_check");
    for (int i = 2; i < argc; ++i) realSong(argv[1], argv[i]);
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "all passed", failures);
    return failures ? 1 : 0;
}
