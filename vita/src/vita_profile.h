// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: frame phase timing for ghvita.log.
//
// profilePhase("name") ends the current phase and starts the named one (the
// name must be a string literal: it is kept by pointer). The swap hook in
// vita_platform.cpp closes the last phase of each frame and starts "loop"
// (the main loop's event handling until the next mark). Every 5 s the log
// gets each phase's milliseconds per frame, its draw calls, and the time
// spent inside vitaGL's draw calls during it ("submit"). Main thread only.
//
// Off unless asked for: GHVITA_PHASES=1 (args.txt) times profilePhase
// marks, =2 also profilePush/Pop and every draw call. Each clock read costs
// 1.3 us on the Vita, so level 2 slows mesh-heavy frames by 3-4 ms.
#pragma once

namespace vita {

void profilePhase(const char* name);

// True in measured runs (GHVITA_PHASES >= 1). Periodic log lines during a
// song are written only then: a log write to the memory card stalls reads
// and frames (see the memory report in vita_platform.cpp).
bool periodicReports();

// A nested phase: push switches to `name`, pop returns to the phase that was
// current at the push (for a function called from several phases).
void profilePush(const char* name);
void profilePop();

// A mesh the scene renderer skipped as outside the view (perf line: culled
// per frame).
void countCulledDraw();

// A memory line in ghvita.log at a song load ("song <stage>: <song>"), with
// vitaGL's free VRAM and RAM. Those two queries wait for the GL thread and
// walk vitaGL's heaps (up to ~30 ms), so only for loading screens, never per
// frame. Lines from load to load show a leak across songs (issue #1).
void reportSongLoadMemory(const char* stage, const char* song);

// Frees now what vitaGL would free a few frame swaps after a release: waits
// for the GL thread and the GPU, then runs vitaGL's garbage collector over all
// its frame slots. For a song loaded right after a venue was dropped (a retry:
// no frames in between), so the old venue's GPU memory is not still held while
// the new one loads (issue #6). Logs the free VRAM before and after.
void flushGpuFrees();

}  // namespace vita
