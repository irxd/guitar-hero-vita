// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: dr_mp3's and dr_wav's implementations (vita/third_party/dr_libs,
// public domain or MIT-0), in a library of their own so their warnings stay
// off (ch_songs.cpp decodes MP3 / WAV stems with them, through callbacks).
#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

// The length and a seek table of an MP3 in one pass over the file (the
// headers only, nothing decoded). drmp3_calculate_seek_points reads the
// file twice (a count, then the points), and the memory card makes each
// pass slow (~0.5 s for a 5.7 MB song): this is its loop with a point every
// `spacing` PCM frames instead of a count known in advance. Up to `capacity`
// points; past the last one a seek decodes forward from it. Leaves the
// stream at its start. Returns the number of points, *total the PCM frames.
drmp3_uint32 ghvita_drmp3_scan(drmp3* pMP3, drmp3_uint64 spacing, drmp3_seek_point* points, drmp3_uint32 capacity,
                               drmp3_uint64* total) {
    struct {
        drmp3_uint64 bytePos, pcmFrameIndex, mp3FrameIndex;
    } info[DRMP3_SEEK_LEADING_MP3_FRAMES + 1];
    drmp3_uint32 infoCount = 0, count = 0;
    drmp3_uint64 running = 0, runningMP3 = 0, next = spacing;
    float fraction = 0;
    *total = 0;
    if (spacing == 0 || !drmp3_seek_to_start_of_stream(pMP3)) return 0;
    for (;;) {
        if (infoCount == DRMP3_COUNTOF(info)) {  // keep the frame and the ones before it a seek point needs
            for (size_t i = 0; i + 1 < DRMP3_COUNTOF(info); ++i) info[i] = info[i + 1];
            infoCount -= 1;
        }
        info[infoCount].bytePos = pMP3->streamCursor - pMP3->dataSize;
        info[infoCount].pcmFrameIndex = running;
        info[infoCount].mp3FrameIndex = runningMP3;
        const drmp3_uint32 frames = drmp3_decode_next_frame_ex(pMP3, NULL, NULL, NULL);
        if (frames == 0) break;
        infoCount += 1;
        runningMP3 += 1 + pMP3->mp3FramesSkipped;
        drmp3__accumulate_running_pcm_frame_count(pMP3, frames, &running, &fraction);
        for (; next < running && count < capacity; next += spacing, ++count) {  // this frame holds `next`
            points[count].seekPosInBytes = info[0].bytePos;
            points[count].pcmFrameIndex = next;
            points[count].mp3FramesToDiscard = (drmp3_uint16)(info[infoCount - 1].mp3FrameIndex - info[0].mp3FrameIndex);
            points[count].pcmFramesToDiscard = (drmp3_uint16)(next - info[infoCount - 1].pcmFrameIndex);
        }
    }
    *total = running;
    drmp3_seek_to_start_of_stream(pMP3);
    return count;
}
