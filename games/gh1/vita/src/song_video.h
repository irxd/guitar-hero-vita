// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: a Clone Hero song's background video or image (issue #5 follow-up).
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
//
// A song without a video it can play shows its background.png / .jpg /
// .jpeg instead (as Clone Hero does): a still picture, cropped to 16:9 and
// scaled to at most 960 x 540, through the same calls (one texture, frame()
// always 0). Songs in a .sng get their image; their video only once the
// formatter has unpacked them into a folder.
//
// A song with neither shows one of the player's shared backgrounds, the .mp4
// videos (as video_vita.mp4; they start over at their end) and .png / .jpg
// images in ux0:data/ghvita/backgrounds/, if there are any.
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace ch {
class SongFiles;
}

namespace vita {

class SongVideo {
public:
    // The video, else the background image, of the Clone Hero song at
    // `songPath` (a folder ending with '/', or a .sng; its song.ini gives
    // video_start_time), else a shared background; null when there is none
    // that can be shown (logged).
    static std::unique_ptr<SongVideo> open(const std::string& songPath);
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
    static std::unique_ptr<SongVideo> openOwn(const std::string& songPath);
    static std::unique_ptr<SongVideo> openShared();
    static std::unique_ptr<SongVideo> openMp4(const std::string& path, double startMs, bool loop);
    static std::unique_ptr<SongVideo> openImage(const ch::SongFiles& files, const std::string& name);
    std::unique_ptr<Impl> impl_;
    std::vector<unsigned> textures_;
    int width_ = 0, height_ = 0;
};

}  // namespace vita
