// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: a Clone Hero song's background video (issue #5 follow-up).
//
// A song folder may hold `video_vita.mp4`: H.264 (Baseline / Main, no B
// frames needed but tolerated), at most 960 x 544, made from the song's own
// video.* by the port's web formatter (docs/formatter/) or by hand with
// ffmpeg. It is decoded by the Vita's hardware H.264 decoder (sceAvcdec)
// straight into video memory as YUV 4:2:0, and drawn as a vitaGL texture
// whose GXM format converts YUV to RGB on the GPU: no CPU copy or conversion.
//
// The picture follows the song clock, not a clock of its own: each frame the
// game asks for the picture at the song's time, and the frames due since the
// last one are decoded (the ones that are not shown into a scratch buffer).
// Far behind, or going back (a restart), it starts again from the nearest
// key frame. song.ini's video_start_time is applied as Clone Hero / YARG do:
// video time = song time + video_start_time (negative: the video comes later).
//
// The game thread decodes; the GL thread draws a picture up to two frames
// later, so a shown picture's buffer is not written again for 4 frames.
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace vita {

class SongVideo {
public:
    // The video of the Clone Hero song in `folder` (ends with '/'; its
    // song.ini gives video_start_time), or null when it has none or it
    // cannot be played (logged).
    static std::unique_ptr<SongVideo> open(const std::string& folder);
    ~SongVideo();
    SongVideo(const SongVideo&) = delete;
    SongVideo& operator=(const SongVideo&) = delete;

    // The GL texture names of the shown pictures (the renderer adopts them).
    const std::vector<unsigned>& glTextures() const { return textures_; }

    // The picture for song time `songMs`: an index into glTextures(), or -1
    // before the video starts. u1 / v1: the picture's part of its texture
    // (the decoder pads width to 32 and height to 16).
    int frame(double songMs, float& u1, float& v1);

    int width() const { return width_; }
    int height() const { return height_; }

    struct Impl;

private:
    SongVideo() = default;
    std::unique_ptr<Impl> impl_;
    std::vector<unsigned> textures_;
    int width_ = 0, height_ = 0;
};

}  // namespace vita
