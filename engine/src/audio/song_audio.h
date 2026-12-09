// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// A song's audio from the GH3 PS2 disc, played through SDL3 (the interface the game calls).
// The stems are MUSIC/<first hex digit>/<QB key of the song id>.IMF: an MSVp file, 6 mono
// PS-ADPCM channels at 33,075 Hz (guitar L/R, song L/R, rhythm L/R), 0x20000-byte interleave
// (docs/ps2-survey.md). The preview is the .ISF of the same name (stereo).
#pragma once

#include <memory>
#include <string>

class Disc;

class SongAudio {
public:
    enum class Kind { Song, Preview };

    // songId: the song's id as in gh3_songlist (e.g. "slowride"); case does not matter.
    // nullptr and `error` set when the file is missing or unreadable.
    static std::unique_ptr<SongAudio> open(const Disc& disc, const std::string& songId, Kind kind, std::string& error);
    virtual ~SongAudio() = default;

    // Starts (or restarts) playback from `atMs` into the song. Streaming: memory use stays small
    // (no whole-song decode), reads happen off the audio callback's hot path where possible.
    virtual bool play(double atMs) = 0;
    virtual void pause(bool paused) = 0;
    virtual void stop() = 0;

    // The song position the listener hears now, in ms (the game clock during a song). Smooth and
    // monotonic while playing (interpolated between device callbacks), corrected for buffered audio.
    virtual double positionMs() const = 0;
    virtual double lengthMs() const = 0;
    virtual bool finished() const = 0;

    // GH3: the player's guitar stem drops out on a miss and returns on the next hit.
    virtual void setGuitarMuted(bool muted) = 0;
    // Stem gains in dB (the song's guitar_playback_volume / band_playback_volume; 0 = as recorded).
    virtual void setVolumes(float guitarDb, float bandDb) = 0;
    // 0..1 master volume.
    virtual void setMasterVolume(float v) = 0;
};
