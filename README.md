<p align="center">
  <img src="games/gh1/sce_sys/livearea/contents/startup.png" alt="GH Vita logo" width="280">
</p>

# Guitar Hero (PS2) for PS Vita: a Guitar Dream Engine port

A homebrew PS Vita port of Guitar Dream Engine's reimplementation of **Guitar Hero**
(PlayStation 2, 2005), the engine's `gd-game-01`.

> Based on Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine

- Guitar Hero is a trademark of its owners; the name is used only to say which game this
  reimplements. Not affiliated with or endorsed by them or by the Guitar Dream Engine maintainer.
- Contains no original game code or assets. To play, rip your own PS2 disc.
- Licensed under the upstream terms: PolyForm Noncommercial 1.0.0 plus `LICENSE-ADDITIONAL-TERMS.md`.
  The port is non-commercial, and its full source is published with every build.

## Install

You need:

- A hacked PS Vita or PS TV (HENkaku / h-encore / Ensō)
- `libshacccg.suprx` extracted on the console, for example with
  [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D). The game compiles its shaders
  at run time and cannot start without it.
- **Your own** Guitar Hero PS2 disc, ripped to an `.iso` (tested with *Guitar Hero (USA)*).
  No game data is included.

Steps:

1. Download `ghvita-v<version>.vpk` from the
   [Releases](https://github.com/irxd/guitar-hero-vita/releases) page.
2. Copy it to the Vita (USB or FTP in VitaShell) and install it with VitaShell.
3. Copy your `.iso` to `ux0:data/ghvita/` (create the folder if needed).
4. Start **GH Vita** from the LiveArea (tap the lettering).

Settings, saves and the log (`ghvita.log`, attach it to bug reports) are also stored in
`ux0:data/ghvita/`. To update, install the new VPK over the old one: your data is kept.

## Status

**v0.4.1** makes the band play in Clone Hero songs. v0.4.0 added lyrics, search and sorting, and shared background videos for Clone Hero songs. v0.3.3 removed the freezes when a menu screen opens and made songs run smoother. v0.3.2 made the whammy follow how hard you push or shake. v0.3.1 fixed stutters in Clone Hero songs with many audio tracks, frame rate dips when many notes are on screen, and the guitarist's stretched arm. v0.3.0 added Clone Hero songs (song folders and `.sng`, with background videos and images), Audio Delay and Video Delay settings, and the 60 FPS Light performance mode (the new default). It also removed the short freezes when the crowd reacts to your playing, and made songs started from the menus run faster. v0.2.4 fixed memory use in long career sessions, and v0.2.3 a crash after about an hour of play. v0.2.0 brought 60 FPS, a PS2-style button layout using the rear touchpad or a controller's L2 / R2, and a new LiveArea. Tested on a retail PS Vita. Install steps, requirements and known issues: [docs/releases/v0.4.1.md](docs/releases/v0.4.1.md).

Working on the Vita:

- Boot logos, main menu, Quick Play song list with previews, Enhanced Settings
- Songs load and play with the full stage: venue, band, crowd, highway, HUD, pause menu, retry
- 60 FPS by default (60 FPS Light, crowd off), and a steady 30 FPS with the full crowd (see [Performance](#performance))
- Clone Hero songs next to your disc's songs (see [Clone Hero songs](#clone-hero-songs))
- Audio Delay and Video Delay, set by hand or with Calibrate
- Play on the Vita's buttons, with three layouts in Enhanced Settings → Button Layout:

  | | Green | Red | Yellow | Blue | Orange | Strum |
  |---|---|---|---|---|---|---|
  | Layout 1 (default) | D-pad ← | L | R | ○ | ✕ | D-pad ↑/↓ (optional) |
  | Layout 2 | D-pad ← | D-pad ↑ | △ | ○ | ✕ | L / R (optional) |
  | Layout 3 (PS2) | L2 / rear left | L | R | R2 / rear right | ✕ | D-pad ↑/↓ (optional) |

  A fret press plays the note on its own, so strumming is optional; a strum while holding
  frets plays them again (for fast runs of one note), and never counts as a miss. Single buttons can
  be rebound in the Gamepads screen, which overrides the layout. The rear touchpad's left and
  right halves can be bound there too (Rear Left / Rear Right; they only work in a song).
- Whammy on either analog stick; Star Power on Select
- An external controller (a DualShock or DualSense through ds34vita) plays alongside the
  Vita's own buttons: both control player 1. Its L2 / R2 work (Layout 3 uses them)
- Tap the rear touchpad to strum and shake the Vita for whammy, both on by default (Enhanced
  Settings → Rear Touch Strum, Shake for Whammy)
- LiveArea art and bubble icon ("GH Vita")
- Memory stays stable however many songs you play
- Movies (intro and in-game videos) play in sync with their sound at their full 30
  pictures a second, stretched to the full screen

Testing so far:

- **Partly tested:** Career mode, tutorials, the Gamepads screen

Known limitations:

- **Two-player (face-off) is not supported yet:** with two DualSense controllers on
  ds34vita, the second one stops responding after a while and needs a Bluetooth restart.
  Not yet known whether ds34vita or the port causes it
- **Vita-only differences from the PC version:** no post-processing effects by default
  (bloom, depth of field), no fade at the far end of the highway, no AI upscaling, HDR or
  MIDI guitars

Release builds come from `tools/release-vita.sh` (VPK, full source, notes, checksums).
Full record of every hardware run: [games/gh1/docs/port-plan.md](games/gh1/docs/port-plan.md).

## Clone Hero songs

Since v0.3.0 the game plays Clone Hero song folders next to your disc's songs.

1. Put each song folder (with its `song.ini`, `notes.chart` or `notes.mid`, and `.ogg`, `.opus`,
   `.mp3` or `.wav` audio) or `.sng` file in `ux0:data/ghvita/songs/`. Folders of songs show up
   as folders in the game.
2. In Quick Play, press Triangle on the song list to open **Custom Songs**.

In Custom Songs, Left / Right sort the songs by folder, title, artist, difficulty, length or newest,
and Triangle opens a search by title, artist or folder. Your disc's songs are in the list too; they
have no difficulty or length, so they come last in those two.

Lyrics show at the top of the screen when the song has them. Enhanced Settings → Clone Hero Songs
turns them (**Song Lyrics**) or the videos and pictures (**Song Backgrounds**) off.

Background videos: the Vita cannot play a song's `video.webm` as it is. Convert your song folders
with the **[song formatter](https://irxd.github.io/guitar-hero-vita/formatter/)** first (Chrome or
Edge on a PC; it runs in your browser and uploads nothing). It adds a small `video_vita.mp4`. A
`.sng` with a video comes out as a song folder.

Songs with many audio tracks (optional): the formatter's **Mix audio tracks** switch, off by default,
turns a song's 3 or more tracks into two, the guitar and everything else, so the Vita has less to
decode. Such songs play without it too. If the song is already on your Vita, delete it there before
copying the mixed one.

A background for songs that have none: put videos or pictures in `ux0:data/ghvita/backgrounds/`.
The formatter's **Background for other songs** converts a video for it. Each song picks one at
random, and a video starts over when it ends.

What plays behind the notes, the first that applies:

1. Performance Mode set to Notes Only: nothing (black).
2. Song Backgrounds is off: the stage, band and crowd.
3. The song folder has a `video_vita.mp4`: the video.
4. The song has a `background.png` / `.jpg` (also inside a `.sng`): the picture.
5. There is something in `ux0:data/ghvita/backgrounds/`: one of those.
6. Otherwise: the stage, band and crowd, as with your disc's songs.

A video or picture that cannot be played or shown is skipped.

Not supported: drums, bass and vocals parts (they stay in the mix), open notes (left out; tap notes
play as hammer-ons). A player reports that a library of more than 200 songs works well.

## Performance

Measured on a retail PS Vita (30 FPS: 2026-11-11; 60 FPS and 60 FPS Light: 2026-12-08), with the song
started from Quick Play as in normal play, played by autoplay, and the camera shots seeded so every run
sees the same shots.

Options → Enhanced Settings → Performance & Graphics:

| Performance Mode | Crowd | Result |
|---|---|---|
| 60 FPS Light (default on a fresh install) | Off (default) | 59.8–59.9 FPS on average on all six stages (table below); no stage light effects |
| 60 FPS | Off | 59.4–59.9 FPS on four stages; the small club about 50, the arena about 54 (table below) |
| 60 FPS | On | 56 FPS on average; the widest crowd shots drop to about 47 (2026-11-17, *I Love Rock 'n' Roll*) |
| 30 FPS | On | Steady 30 FPS. After loading, at most 1 late frame in any 5 seconds |
| 30 FPS | Off | Steady 30 FPS, more headroom (17–19 ms of the 33 ms a frame) |
| Notes Only | (not shown) | Locked 60 FPS; just the highway on black, ~3 ms a frame |

One song per stage, crowd off, about 2 minutes each. "Worst" is the slowest 5 seconds of the song:

| Stage (song) | 60 FPS Light: average / worst | 60 FPS: average / worst |
|---|---|---|
| Small club (*Sharp Dressed Man*) | 59.9 / 59.7 | 49.7 / 42.6 |
| Basement (*I Love Rock 'n' Roll*) | 59.9 / 59.9 | 59.4 / 57.7 |
| Theatre (*Ziggy Stardust*) | 59.9 / 59.5 | 59.5 / 57.4 |
| Big club (*Killer Queen*) | 59.9 / 59.7 | 59.9 / 59.5 |
| Arena (*Godzilla*) | 59.9 / 59.7 | 54.3 / 49.8 |
| Festival (*Ace of Spades*) | 59.8 / 58.7 | 59.5 / 55.5 |

- **60 FPS Light** (since v0.3.0) draws the stage and band but not the stage's light effects
  (neon signs, light beams, haze, glows): on busy stages those were 100–190 draws a frame, the
  difference between about 50 and 60 FPS on the small club. The arena is the heaviest stage
  in both modes (its numbers above are with the stage-animation speed-up of 2026-12-08). Existing settings are kept on update.
- **30 FPS** shows every frame for exactly two screen refreshes, so motion stays even.
  60 FPS is smoother; with the crowd on, the busiest shots still run below it.
- **Crowd On** draws up to 8 people nearest the camera in 3D (4 at 60 FPS) and the rest
  as flat cut-outs; in the widest shots this halves the crowd's cost (8.4 → 4.5 ms a frame)
  against drawing them all in 3D, and the crowd looks just as full. At 60 FPS the cut-outs
  also update a little less often (20 times a second instead of 30), which saves another
  2 ms a frame together with the 4 people (43.7 → 46.0 FPS on average).
- **Notes Only** loads no stage, band or crowd: songs also start faster and use less memory.

Particles FX (sparks, smoke, the highway's hit effects), same song at 60 FPS with the crowd
on, to show the cost (2026-11-12):

| Particles FX | Average FPS | Time a frame |
|---|---|---|
| None | 48 FPS | 19.0 ms |
| Original (default) | 44 FPS | 22.2 ms |
| 2x | 44 FPS | 22.2 ms |

- Original costs about 3 ms a frame. At 30 FPS that still fits (a frame has 33 ms), so the
  30 FPS results above already include it; at 60 FPS, None gives ~4 FPS more.
- 2x looks and costs the same as Original in this song: each effect has its own maximum
  number of particles, and this stage's effects already reach it.

Loading and memory:

| | Result |
|---|---|
| Song audio (a 19 MB track) | Loads in 1.6 s |
| Song list preview | Plays ~0.3 s after you stop on a song; the list never freezes |
| Memory in the menus | Stays at ~40 MB of the 256 MB available, however many songs you play (tested six in a row) |
| Memory during a song | ~80–110 MB |

Details of every hardware run: [games/gh1/docs/port-plan.md](games/gh1/docs/port-plan.md).

## More

- Changes from upstream: [CHANGES.md](CHANGES.md)
- Licence: [LICENSE](LICENSE) and [LICENSE-ADDITIONAL-TERMS.md](LICENSE-ADDITIONAL-TERMS.md) (unchanged from upstream)
- Agent and contributor rules: [CLAUDE.md](CLAUDE.md)
