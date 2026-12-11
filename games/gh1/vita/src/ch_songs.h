// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: Clone Hero song folders as GH1 songs (issue #5, proof of concept).
//
// The player drops Clone Hero song folders or .sng packages under
// ux0:data/ghvita/songs/ (packs of them in folders allowed); each with a
// song.ini (a package: its metadata), a notes.mid or notes.chart and Ogg
// Vorbis, Opus, MP3 or WAV stems becomes a song in upstream's Custom Songs
// overlay (the yellow fret on the quick play song list), one folder per pack.
// The files are read through SongFiles (song_files.h), either kind alike.
// They go through upstream's additive-songs path (game/foreign_songs.h),
// implemented for the Vita in foreign_songs_vita.cpp.
//
// Only the guitar part (PART GUITAR / *Single) is played: GH1 has one
// instrument. Clone Hero features GH1 does not have are mapped: tap notes play
// as HOPOs, open notes are dropped (logged with their count). The vocals'
// lyrics are read for lyrics_view.h. Not read: the other instruments' parts. Videos and background images are
// song_video.h's.
//
// Everything a reader needs is in the SongInfo (audioPath = the song's
// folder, ending in '/', or its .sng; midiPath = its chart, for logs), so the
// main thread and the preview worker share no state.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "data/midi.h"
#include "data/vgs.h"  // PcmSource
#include "game/chart.h"
#include "game/song_db.h"

namespace ch {

// song.ini's [song] section, the keys the port reads.
struct IniInfo {
    std::string name, artist, charter;
    double previewStartMs = -1;  // preview_start_time; -1: not given
    double songLengthMs = 0;     // song_length
    double delayMs = 0;          // delay: the chart comes this much later than the audio
    double videoStartMs = 0;     // video_start_time: the video's time at song time 0 (negative: it comes later)
    int hopoFrequency = 0;       // hopo_frequency, in ticks; 0: not given
    bool eighthNoteHopo = false;  // eighthnote_hopo
    int sustainCutoff = 0;       // sustain_cutoff_threshold, in ticks; 0: not given
    int diffGuitar = -2;         // diff_guitar; -1: the song has no guitar part; -2: not given
};
// A line of lyrics: shown from a little before startMs to endMs; marks: from
// each time on, the first `second` characters of `text` have been sung.
struct LyricLine {
    float startMs = 0, endMs = 0;
    std::string text;
    std::vector<std::pair<float, size_t>> marks;
};
using Lyrics = std::vector<LyricLine>;

// What Custom Songs sorts by, beyond SongInfo.
struct SongMeta {
    int difficulty = -1;    // diff_guitar; -1: not given
    double lengthMs = 0;    // song_length; 0: not given
    int64_t addedTime = 0;  // when the folder or package came to the memory card (s); 0: not known
};
// Of a scanned song; null for any other.
const SongMeta* songMeta(const SongInfo& info);
// The lyrics of the song loadSong() loaded last, when it is this one and has any.
const Lyrics* loadedLyrics(const SongInfo& info);

IniInfo parseIni(const std::string& text);

// The folder for files the reader keeps between sessions (MP3 seek tables),
// made by the caller; "" (the default) keeps them in memory only. Set it
// before scanning, from one thread.
void setCacheDir(const std::string& dir);

// Whether the audio decode cost is logged every 10 s of audio (off by
// default: a log write to the memory card mid-song stalls the game).
void setPeriodicLogs(bool on);

// The stems a song folder may hold, as file base names (Clone Hero's names).
// The guitar stem is first: its two channels are the ones muted on a miss.
const std::vector<std::string>& stemNames();

// Every song under `root` (recursively, packs of folders allowed). Songs
// directly in `root` are labelled "Custom Songs", the others by their
// top-level folder (the pack). Logs what it skips and why.
std::vector<SongInfo> scan(const std::string& root);

// The playable song (charts, tempo, beats) of a scanned song. Throws
// std::runtime_error when the chart cannot be used.
Song loadSong(const SongInfo& info);

// The same from a chart's text / a parsed MIDI file (also for the desktop
// check, vita/tests/ch_songs_check.cpp).
// Their lyrics go to `lyrics` when given.
Song songFromChart(const std::string& chartText, const IniInfo& ini, Lyrics* lyrics = nullptr);
Song songFromMidi(const MidiFile& midi, const IniInfo& ini, Lyrics* lyrics = nullptr);

// The song's stems as one PcmSource: with a guitar stem and others, the
// guitar in channels 0-1 (muted on a miss) and the others mixed in 2-3; else
// all mixed in 0-1 (mono doubled, beyond two channels dropped), as
// SongInfo::pans / cores say. Decoded ahead on a thread of its own. Null when
// no stem opens.
std::unique_ptr<PcmSource> openAudio(const SongInfo& info);

}  // namespace ch
