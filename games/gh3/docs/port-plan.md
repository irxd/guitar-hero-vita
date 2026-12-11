# GH3 → PS Vita: plan

Last updated: 2026-12-09

## Direction (user's decision, 2026-12-09)

A **reimplementation of GH3's PS2 version** for the Vita, reading the player's own PS2 disc
(`SLUS_216.72`). Reason: the 360 data needs ~1 GB on desktop with a venue (below); the PS2 data was
made for 32 MB. Reverse engineering of the PS2 disc and executable is allowed for this project
(CLAUDE.md rule 2). The 360 sections further down stay as background: gd04's rules, formats and code
are the main reference.

Disc survey: `docs/ps2-survey.md`. In short: scripts, charts, song list and career are the 360 game
with small PS2 changes; audio is PS-ADPCM and movies are MPEG-2 (both cheap, both already handled by
GH Vita); textures, models and animation are new PS2 formats.

### Phases (PS2)

Each ends at a go / no-go gate. Desktop (WSL / Windows) first, Vita after Phase 2.

**Phase P0: disc survey: done 2026-12-09.** Every archive member extracted; all QB decoded; charts
equal to the 360's; audio decoded to WAV; tools in `tools/ps2/`.

**Phase P1: data layer and a playable highway (desktop).**
- C++ readers: HED/WAD/HDP, little-endian pak, PS2 QB (patch over gd-engine-core/gh3's reader),
  `.mqb` charts, MSVp audio (PS-ADPCM, 6 channels, resample 33,075 → 48,000 Hz), VAGp sound effects.
- Gameplay from gd04 (judge, HOPO, sustain, Star Power, scoring: `upstream/gd-game-04/docs/FINDINGS.md`),
  with PS2 tuning values read from the PS2 `guitar_tweaks`.
- A plain highway and HUD (our own drawing, no PS2 textures yet), song select from `gh3_songlist`.
- **Gate P1:** every song plays to the end with autoplay, notes in time with the audio, on desktop.
- **Status 2026-12-09: passed on the automated checks; a human play-test (timing by ear) is still open.**
  - `engine/` (see its README): our PS2 data layer + audio + app; gd04's gameplay compiled unchanged.
  - `formattest`: all paks and 1,439 QB files decode (0 bad, 0 unused bytes); 90 charts, 423,237 notes;
    89 songs; tuning loads. Disc open 20 ms, scripts and song list ~70 ms.
  - `gh3ps2 --selftest` (autoplay, simulated 60 fps), all 89 songs hit every note: Easy 28,945,
    Medium 43,443, Hard 60,645, Expert 71,415.
  - Real time with audio (dummy device, audio clock): *Slow Ride* Expert 551/551, *Through the Fire and
    Flames* Expert 3,722/3,722, 0 misses; peak RSS 204-215 MB, mostly WSL's software GL (the game's
    own data: 59 MB in the selftest).
  - Audio (`audiotest`): decode matches `tools/ps2/msv.py` sample for sample (Slow Ride, 6 channels);
    clock rate 1.0008-1.0025x real time, max 1 ms deviation, monotonic; decode ~0.9 ms CPU per second
    of audio on the PC (6 channels, disc reads included); ~1 MB memory per song.
  - Pitfall found: WSL's offscreen GL reports vsync but doesn't apply it (~3,700 fps, memory past
    2 GB, 3 autoplay misses from stalls). The app now always caps at 240 fps.
- **Open from P1:** VAGp sound effects (not started); the three stems summed at 0 dB clip (5,923
  samples in Slow Ride's first 30 s): find GH3's mix levels; the audio clock holds then jumps one
  device buffer (~23 ms) at song start; lag calibration setting; fret buttons don't light under autoplay;
  a play-test by the user with a keyboard or gamepad.
  **Deferred by the user (2026-12-09):** these are tested and fixed together with the first Vita
  play-test (Phase P3), not now.

**Phase P2: textures, 2D and menus.**
- `.img.ps2` / `.tex.ps2` decoder (palettised GS formats, swizzle), the game's highway gems, HUD and fonts.
- The QB script runtime from gd04 on the PS2 scripts, for menus and flow (boot → main menu → quick
  play → song → results). PS2-only natives to identify as they are called.
- **Gate P2:** GH3's own menus and highway from the disc, on desktop.

P2 status (2026-12-09):
- **gh3shell** (`-DGH3_SHELL=ON`, `engine/README.md`) is gd04's whole engine, 99 of its files compiled
  unchanged, on our PS2 data layer. It runs GH3's PS2 scripts through gd04's own walk tests:
  - `--walktest boot` passes: bootup_sequence → PS2 autosave notice → no save → save created → using
    guitar controller → press any button → main_menu_fs (16 s headless).
  - **`--walktest quickplay` passes:** main menu → difficulty → setlist → Slow Ride with the PS2 audio
    (audio clock +1.7 ms at the first gem) → song over → win → Top Rockers (name focus) → PS2 autosave →
    setlist. 0 black frames.
  - Still without the game's textures; see "Open" below.
- How gd04 is reused without editing it:
  - Our files replace gd04's by path: data/disc, pak, qb, font, texture, scene; game/chart; script/globals and
    bytecode; audio/song_stream (`.h` and `.cpp`: the IMF through our MSVp reader, stems reordered to
    gd04's guitar, rhythm, song).
  - Shell-only modified copies go in `engine/shell/gd04/<path>` (tests/walk.cpp: the PS2 boot and menus;
    render/hud2d.cpp and render/hud2p.cpp: the PS2's half-size HUD art).
  - gd04's `natives_flow.cpp` is compiled with `addFlowNatives` renamed; `engine/shell/ps2_natives.cpp`
    wraps it.
  - gd04 sources that would include upstream's `data/disc.h` or `audio/song_stream.h` through the
    same-folder lookup (app.cpp, main.cpp) are compiled from a verbatim copy in the build tree, so one
    layout of each is used throughout.
- PS2 findings:
  - **QScript opcode 0x4C is `!=`** (the 360's wide string; the 360 writes 0x4D). All 6,341 PS2 scripts
    tokenize so; before, 30 failed, `start_flow_manager` among them.
  - **Platform answers are the PS2's**: GetPlatform `ps2`, IsXenon false, IsPS2 true. gd04 answers
    Xenon. The PS2 scripts keep the 360's branches, and with them on, the 360's CHECKING popup stayed up
    and the 360 button font was chosen.
  - The PS2 memory card flow (`memcard_using_new_save_system = 0`) runs on gd04's save file. After a
    save, `HACK_ps2_saveload_successor` is a placeholder flow state that `ui_flow_manager_respond_to_action`
    swaps for the state kept by `HACK_ps2_set_saveload_successor_checksum`.
  - gd04's 360 paths map to the PS2 layout in `Disc` (`DATA/COMPRESSED/` dropped, `.xen`→`.ps2`,
    `<dir>/<x>.pak`→`<dir>/<x>/<x>.pak`, then a unique file name); misses are logged once.
  - Fonts: 5 `.fnc` members in `zones/global` (`docs/ps2-fonts.md`, helper agent P2b). Pak presents
    them as gd04's `.fnt`; `text_a1` (gd04's fallback, not on the PS2) is a second name for `text_a4`,
    the PS2's `missing_font`.
  - Textures (`docs/ps2-textures.md`, helper agent P2a): 3,833 containers, 5,822 textures decode with
    0 failures (re-run by the main session).
    - `.img` is linear (never swizzled).
    - `.tex` / `.stex` dictionaries (v6) are often pre-swizzled; they are decoded through a model of GS
      VRAM.
    - PS2 `.img` pak entries have no name, so they are keyed by the header's `qbkey("<name>.img.ps2")`.
  - Menu art is per flow state: `pak/flow_state/<state>/<state>.pak.ps2` (1,526 `.img`), loaded by
    `SetPakManCurrentBlock`.
- Open:
  - Textures in gd04's texture cache:
    - Done: `.img` pak members keyed by their header (the script key recovered by running the CRC
      backwards over `.img.ps2`); per-flow-state paks found by `SetPakManCurrent` through the path
      translator; the PS2's loose 2D highway art (`images/highway`, 76 images) added to the global zone
      pak under the 360 keys gd04's highway uses (`kHighwayArt` in `data/pak.cpp`).
    - Done: **the highway surface.**
      - Each PS2 guitarist pak (82 of them) holds its guitarist's highway image (`highway_<x>_fm_01`;
        Morello's is `tomm`, Satan's `devil`).
      - gd04 finds the highway through the 360 skin material `sys_<profile>_1_highway_sys_<profile>_1_highway`.
        The profile name is the pak's name.
      - Pak adds that link as a small member of our own format (`data/ps2_materials.h`), and our copy
        of `data/scene.cpp` reads it.
      - The PS2's own models (`.skin` / `.mdl` / `.geom`) now parse as empty scenes until Phase P4.
        Before, the parser's throw dropped all of the pak's textures.
      - `formattest` checks all 76 guitarist bodies that have a pak on the disc. BoneMan_Axel, a cut
        character, has none.
    - Done: **menu backdrops.** The PS2 has no menu movie: `create_main_menu_backdrop` draws sprites
      (`GH3_Main_Menu_BG`, `main_menu_bg2`, `main_menu_illustrations`, five glowing eyes).
      - Each pak's loader script (a `.sqb` member) names its images:
        `LoadAsset {'images\...\menu_main_bg.img' desc = GH3_Main_Menu_BG}`. 573 paks have one; 879
        of the 2,130 images named so differ from their file name. `data/pak.cpp` reads these and keeps
        both names (`docs/ps2-textures.md`, "Keys for lookups"). This applies to every flow state's art.
      - **PS2 `.img` rows are stored bottom row first.** The GH3 logo decoded upside down; symmetric
        art had hidden it. `decodeImg` flips them. Dictionaries (`.tex` / `.stex`) left as they are
        until the models' UVs say (P4).
      - `formattest` checks the main menu's names and the count of second names (1,045: 879 from loader
        scripts, 166 zone-pak entries with two keys of their own).
    - Seen in the quick-play walk (screenshots in the scratchpad only):
      - the main menu on its PS2 backdrop (illustrations, logo, eyes) in the PS2 title font;
      - the setlist on its PS2 paper art;
      - the song with the PS2's gems, star gems, now-bar buttons, strings, fretbars and score, on Axel's
        highway.
    - Checked: **`.stex` is model-only** (908 textures in model, zone and oogame paks; none of
      their keys is a name the scripts use). Nothing in P2 asks for them; they come with the models
      in P4 (`docs/ps2-textures.md`).
    - Done: **the button bar.** Its wording and text font were already the PS2 scripts' own; its
      fret and strum glyphs were missing. gd04 draws `\b<n>` from `buttonsxenon`, which the PS2
      scripts also name, but the disc only has `buttonsps2`: the pak reader adds that second name
      (`docs/ps2-fonts.md`). The help bar and the setlist tabs now show the PS2's buttons.
      gd04's own GAMEPADS pill on the main menu stays (its controller screen); whether the Vita
      keeps it is for P3.
  - PS2 loader natives answered as stubs, listed in `ps2_natives.cpp` and logged (now also
    ClearSceneGraph, HackSetReverbPlease, memdeleteheap; GetLanguage answers English, GetHeapSize 0).
    The quick-play walk logs no unhandled call.
  - Done: **sound** (`docs/ps2-sound.md`).
    - Sound effects from `SOUNDS/SFX.WAD`: the PS2's table is a script (`init_sfx_wad_header`, 558
      `AddSfxHeader` calls); a stereo sound's right channel is the next VAGp.
    - Menu music (`STREAMS/OTHER/MENMUSIC/*.ISF`, `PreloadSoundStream`) and setlist previews
      (`PreLoadChecksumStream`, the song's `.ISF`) stream as they play, on `Music_FrontEnd` /
      `Music_Setlist`.
    - Our `audio/sfx.{h,cpp}` replace gd04's; `shell/ps2_sound.cpp` wraps gd04's sound and
      song-preview natives (entry points renamed in CMake) and adds the PS2 stream natives.
    - Not yet: practice-speed streams, encore / venue-intro streams, `global_sfx_addresses_ps2`
      (a second table whose data file is not found).
  - **Menu pass** (gd04's walk tests run on the PS2 scripts, with screenshots of each screen; shots in
    the scratchpad only). Where the PS2 flow differs from the 360's, the walk in
    `engine/shell/gd04/tests/walk.cpp` follows the PS2 (each change cites the PS2 script):
    - Results art: the PS2 newspaper's photo is a texture of its own,
      `Mag_Photo_Guitarist_<name>_Outfit<o>_Style<s>`, which each guitarist's body pak names in its
      loader script (`images\MagPhotos\photo_<x>_<n>.img`). The pak reader already gives it that name;
      `check:mag_photo` now accepts it. Career, battle and face-off show the player's photo.
    - Options: the PS2 menu is AUDIO, VIDEO, CONTROLLER, MANAGE BAND, SAVE / LOAD, VIDEOS, THE STORE,
      TOP ROCKERS, CHEATS; CALIBRATE LAG is inside VIDEO.
    - **Guitar select:** the PS2 builds its model and finish lists in C (`select_guitar_build_brand_array`,
      `select_guitar_build_finish_array`; scripts of those names on the 360, none on the PS2 disc).
      Without them the finish list read "Brand Not Found!!!". `shell/ps2_natives.cpp` implements both
      from the 360 scripts' behaviour. The three free guitars have one finish each, so choosing one
      returns to the hub.
    - Setlist tabs: the PS2 has no DOWNLOADS tab (two `change_tab` handlers).
    - Practice section preview: the PS2's `preload_song` asks `SongLoadFSB` first (now answered from
      the song's IMF); its `begin_song` has no unpause (`StartPreLoadedStream` now starts gd04's
      preview stream); and at a slower speed its `end_song` stops only player 1's stream with
      `StopSoundStream` (now stops gd04's preview) (`docs/ps2-sound.md`).
    - **Song paks' QBs:** the PS2 types a song pak's QB files `.mqb` (the 360: `.qb`), and the 360's
      `songs/<id>_song.pak` is the PS2's `songs/<id>.pak`. Neither matched, so `load_songqpak` and
      the song's start loaded none of the song's globals: the practice sections had no markers (the
      preview always began at 0). `Pak` now presents them as `.qb` and `Disc` maps the name.
    - **Logging:** gd04's VM prints its once-only messages (`UNHANDLED call` among them) only with
      `GD04_UILOG=1`. The walks are now run with it; without it, the two guitar-list calls above went
      unseen.
    - **Song audio with uneven stems:** 8 of the 87 song IMFs have a stem up to ~4 s shorter than the
      others (Barracuda by 6 frames). The reader refused them ("channel differs in size"), so those
      songs could not start (co-op career's first song, Barracuda). The stream now runs to the longest
      channel and a shorter one plays silence after its end; the interleave keeps every channel's
      blocks. `formattest` opens every song's audio.
    - More PS2 C functions where the 360 has scripts, found with the logging on, now in
      `shell/ps2_natives.cpp`: `proj_gh3c_build_gs_available_guitar_array_last_loop`,
      `store_prune_guitar_finishes`, `get_song_rhythm_track_cfunc` (co-op and practice part
      menus); `update_guitar_volume_cfunc` and `SetNoteMappings` answered as gd04 answers the
      360's equivalents; shadows, depth of field and `BCSND_UpdateSound` logged stubs (P4).
    - **Result:** 12 of the 14 walks pass with no unhandled call: quickplay, career, co-op, battle,
      face-off, hub, store, vault, options, setlist tabs, pause, back. Boot fails only on its known black
      frame. **Practice** plays every section and speed (audio within 3.2 ms of the first
      gem at 0.5, 0.67 and 0.8), but the wall clock × speed check fails by up to 49 ms (limit 40)
      at song start. gd04 on the 360 disc fails the same check on this PC (speed 0.67: 48 ms
      late), so it is the headless WSL timing, not the PS2 path; to measure on hardware (P3) with
      the open P1 audio-clock start.
    - Still open: battle's `GH3_Battlemode_Heartbeat`, `GH3_Battlemode_Death_Drain` and
      `Fly_In_Whoosh` have no sample (probably the `global_sfx_addresses_ps2` table); the
      pre-slowed practice stems (the port slows the full-speed IMF instead); the
      `ps2_memcard_*` and `bootup_sequence_fs` flow states have no pak on the disc (logged, harmless).
    - Seen in screenshots: career difficulty, character select, venue poster, setlist, newspaper with
      the photo, gig money (the paper is tilted 6° by the script: the right-hand column sits lower).
      The character hub's background is empty: the character is a 3D model (P4).
  - Known: the boot walk often reports 1 black frame between the autosave warning and the
    no-save screen (4 of 4 runs at 6f7db38, before the sound work; the quick-play walk, same
    steps, reports 0). A fade's timing in the headless run; to look at with the Vita build.
  - Not PS2-specific: gd04 logs the same `UNHANDLED arithmetic` lines in setup_songtags and other setup
    scripts on the 360 disc; left as upstream.
  - **In-song HUD** (found in the gate review):
    - The HUD art was missing (quick play: 44,060 sprite draws without a texture). The PS2's
      `start_gem_scroller` script loads `pak/oogame/oogame.pak` and picks the HUD's pak with
      `SetPakManCurrentBlock map=guitar_hud`: `coop_career` for co-op, `faceoff`, `battle` (also
      boss battles) or `career`. gd04 replaced that script with a native, so neither ran.
      `shell/ps2_natives.cpp` now does both, then calls gd04's native. Pro face-off takes the face-off
      HUD; the PS2 script's own test for it lacks a `$` and is never true. 0 missing textures since.
    - The PS2's HUD art is half the 360's size (`hud_rock_body` 128x128; gd04's 360 layout puts the
      bulbs' centre at 128,128 of the body). gd04 drew it at the texture's size: a small meter, the score
      outside its frame.
      - 1P (`render/hud2d.cpp` copy): a sprite with no size in the layout is drawn at twice its texture's
        size.
      - 2P (`render/hud2p.cpp` copy, which reads the PS2's own `*_hud_2d_elements` tables):
        - The PS2 tables give most parts their 360 size as `dims`.
        - The face-off and co-op meter bodies get dims 256x256 on a 128x128 texture. Their children
          stay in the texture's half-size space: crystals at 32,32 vs the 360's 64,64; the face-off
          needle 8x37 at 64,64; the co-op lights at 64,16 vs 128,32.
        - So a sprite with no dims is drawn at twice its texture's size. A child of a sprite whose
          dims are twice its texture has its offset and dims doubled.
        - Battle's meter parts hang from a container with no texture, at the 360's offsets: unchanged.
        - This rule is read from the tables, not from the PS2 executable [verify against the game].
      - Seen in screenshots: quick play, co-op, face-off and battle HUDs whole, at the 360 size.
      - Still open: co-op's needle isn't visible; its z (3) is under the body's (5) in the table, and it
        was already missing before this change. The battle extras (steal hands, death meter, alerts:
        `images/battle`) keep their texture size, which has not been checked against the 360. The 1P
        multiplier's nixie digit is faint.

**P2 gate review (2026-12-09).** Gate: "GH3's own menus and highway from the disc, on desktop."
- Menus: every flow the walks cover runs on the PS2's own scripts, art, fonts and sounds. That covers
  boot, main menu, quick play, career with hub, store and vault, co-op, face-off, battle and boss
  battles, options, setlist tabs, pause, practice and results. 12 of the 14 walks pass with no
  unhandled call.
  - Boot fails only on its known single black frame in the headless run.
  - Practice fails only the wall-clock × speed check, by WSL timing (gd04 on the 360 disc fails it
    the same way here).
- Highway: the PS2's gems, star gems, now-bar, strings, fretbars and each guitarist's highway surface;
  all 89 songs play to the end (P1). The HUD is now the PS2's own art in 1P and the three 2P modes.
- Not in P2 by plan: 3D (band, venue, crowd, the hub's character: P4); movies.
- Carried to P3 / later: the P1 items deferred by the user; the three battle samples without a sample
  (`global_sfx_addresses_ps2`); pre-slowed practice stems; the HUD items above; the boot black frame
  and the practice timing, to measure on hardware.
- **Recommendation: go to P3 (Vita bring-up).** None of the open items blocks bringing up the Vita
  build. The decision is the user's.

**Phase P3: Vita bring-up.** Reuse GH Vita's `vita/` layer (vitaGL, SDL3, shader rewrite, MPEG-2 movie
worker, input layouts, release tooling). **Gate P3:** Phase P2's result on hardware at 60 FPS.

P3 status (2026-12-09): **runs on hardware: boot screens, menus, menu music and sound effects, quick play
(highway, notes, song audio in sync). Frame rate and memory not measured yet.**
- Build: `tools/build-vita.sh` → `/root/build/gh3vita/gh3vita.vpk` (about 4 MB). `vita/CMakeLists.txt`
  compiles the same sources as the desktop shell through `engine/cmake/gh3_shell_sources.cmake`, which
  picks each file by precedence: dropped, `vita/gd04/<path>` (Vita override), `engine/src/<path>`,
  `engine/shell/gd04/<path>`, upstream. Our Vita files build clean at `-Wall -Wextra`.
- Platform (`vita/src/vita_platform.cpp`): data folder `ux0:data/gh3vita/` (the PS2 `.iso` goes here),
  log `ux0:data/gh3vita/gh3vita.log`, one-shot arguments from `args.txt`, 224 MB heap, 2 MB main
  stack, extended memory (ATTRIBUTE2=12); vitaGL keeps 16 MB of main RAM free (`ram_threshold`).
- Disc reads use sceIo on the Vita (`engine/src/data/disc.cpp`): newlib's `off_t` there is 32-bit and
  the `.iso` is 4.3 GB.
- Render device (`vita/gd04/render/gl_device.cpp`): gd04's GL 3.3 device rewritten for vitaGL.
  Shaders go through `vita/src/shader_convert.cpp` (std140 blocks flattened to plain uniforms, then
  the sister's GLSL ES 1.00 rewrite). Desktop check: `tools/check-vita-shaders.sh` converts the 15
  stages of gd04's render sources and validates them with glslangValidator: 15 of 15 valid.
  gd04's Xenos shader translation (`xenos_glsl.cpp`, the 360 materials) is not covered: P4.
- Stubs, logged when reached: foreign songs, MIDI input, CHD images, the core (Vulkan) device.
- LiveArea: **placeholder** art (`tools/make-livearea-art.py`, procedural, our own); title ID
  `GHPV00001` and the name "GH3 PS2 Vita" are placeholders too. Final name and art: the user's call.
- Hardware loop: `tools/vita-loop.sh` (vitacompanion; set `VITA_IP`). Needs the Vita on the network and
  the PS2 `.iso` copied to `ux0:data/gh3vita/` first (4.3 GB: over USB is quickest).
- Hardware findings (first boot, 2026-12-09), each fixed:
  - vitaGL's `glPixelStorei` takes only `GL_UNPACK_ROW_LENGTH`; the alignments (pack and unpack) are
    GL_INVALID_ENUM, and the sticky error failed the first texture. Both calls are gone.
  - gd04 finds the `.iso` next to the program with `std::filesystem` (`stat`, 32-bit `off_t`), which
    skips a 4.3 GB file: the platform layer passes the `.iso` in `ux0:data/gh3vita/` as the disc argument.
  - libstdc++ saw threads as off (its weak `pthread_cancel` reference pulls nothing from `libpthread.a`):
    `std::async` threw and gd04 fell back to its disc picker without a log line. libpthread is linked
    whole (`--undefined=pthread_cancel` alone left pthread-embedded's mutexes unusable: crash in
    `__cxa_guard_acquire`).
  - VitaSDK's newlib has no C99 printf formats (`%zu`): `vsnprintf` / `snprintf` are wrapped to rewrite them.
  - gd04's PC enhancements were on by default; Sharper Text & Sprites made the first texture load
    15.4 s (0.8 s without).
  - Frets: gd04's joypad table (L2 L1 R1 R2 Cross) leaves green and blue unplayable on the Vita.
- Bring-up aids (`vita_platform.cpp`, `gl_device.cpp`): `stderr.log` (gd04's fatal messages), start-up
  steps and every C++ exception in the log (`GH3VITA_TRACE=0` turns them off), and
  `GH3VITA_WATCHDOG=<s>` (args.txt): when the log stops growing for that long a thread faults, so the
  crash dump shows the stuck thread.
- Not done yet, on hardware: frame rate (`GD04_PERF=1`) and memory, the button layout check, the P1
  items deferred to the play-test, the practice sync, the boot black frame.

Vita-only deviations (labelled; all in `vita/gd04/render/gl_device.cpp` unless said):
- Shaders are GLSL ES 1.00 with plain uniforms, not GLSL 3.30 with uniform blocks.
- No internal frame and no 360 gamma pass: the game draws straight to the 960x544 screen.
- No GPU queries, depth textures or `copyDepth`; render targets are RGBA8 with a depth-stencil
  renderbuffer.
- BC-compressed textures are decoded to RGBA8 on the CPU; R8 is uploaded as luminance.
- Sampler state is set per texture (no sampler objects); a texture with one level uses the
  non-mipmapped filter.
- Dynamic vertex/index buffers are client arrays in CPU memory; static ones are VBOs.
- Frame pacing is 60 Hz vsync only.
- The core (Vulkan) device, foreign songs, MIDI input and CHD images are not in the Vita build.
- gd04's Enhanced defaults on the Vita (`vita/gd04/ui/port_settings.cpp`): local backends, 60 FPS, every
  PC enhancement off; GH3's own bloom, particles and self-shadow kept.
- Joypad frets (`vita/gd04/input/input.cpp`, from GH Vita's patches 0004, 0024, 0047, 0048, 0050): Enhanced >
  Controls > Button Layout. 1 (default): D-pad Left, L, R, Circle, Cross. 2: D-pad Left, D-pad Up,
  Triangle, Circle, Cross, strum on L / R. 3 (PS2): Rear Left or L2, L, R, Rear Right or R2, Cross.
  Strum on D-pad Up / Down in 1 and 3; Star Power on Select; whammy on either stick. The rear
  touchpad's halves are buttons in a song and while capturing a binding (outer 15% dead). A D-pad fret
  is only its direction in the menus; in a song Cross, Circle and D-pad Left are only frets.

**Phase P4: 3D: band, venues, crowd.** `.skin` / `.geom` / `.mdl` (VU1 packets), `.ske` / `.ska`
animation, venue layout (no `.scn` on PS2: to study), lights and cameras from the scripts. The
models' textures: `.stex` / `.tex` dictionaries (decoded; keyed by record key; whether their rows
are bottom-up like `.img`: no, see `docs/ps2-textures.md`).
**Gate P4:** one venue with the band at 30+ FPS on hardware.

**Phase P5: the rest.** Career (tiers, encores, boss battles), co-op, face-off, battle, practice (the
pre-slowed stems), store and Vault, saves, movies, release.

### Code layout (decided by the user, 2026-12-09)

Changes are too large for patches against gd04 alone. Decision: our own `engine/` in this repo, compiling
unchanged upstream files from `upstream/` where possible (gd-engine-core/gh3 readers, gd04 gameplay and
script code), and keeping our own modified copies where needed, each marked
`// Modified by <name> on <date>: <what>` (PolyForm NC allows this; attribution and non-commercial
terms apply as in CLAUDE.md).

### Later: GH3 PS2 songs in GH Vita (deferred by the user, 2026-12-09)

The user chose to focus on this reimplementation first; this stays on the list for later.

GH3's PS2 songs need no FFmpeg (PS-ADPCM). GH Vita (`D:\Personal\guitar-hero-vita`) could gain
**GH3 songs from the PS2 disc** in its Custom Songs with a small reader, as its Clone Hero songs have:
- Song list: `gh3_songlist` + `permanent_songlist_props` from the PS2 `qb.pak.ps2` (title, artist, ids).
- Charts: `songs\<id>.pak.ps2` → `<id>.mid.qb` (pak type `.mqb`), converted to GH1 gems as gd01's
  `foreign_songs.cpp` does for the 360's GH3 charts (`chartFromDisc` with `gd::core::gh3`).
- Audio: `MUSIC/<h>/<KEY>.IMF` (6 mono PS-ADPCM channels, 33,075 Hz, 0x20000 interleave), previews in
  the matching `.ISF`.
- Reuse: this repo's Phase P1 C++ readers (HED/WAD, PS2 pak, PS2 QB, MSVp) once they exist, so the
  same code serves both projects.
- When picked up: record it in GH Vita's `docs/port-plan.md` (where "other games' discs" is already planned).

## 360 research (background)

## Upstream pin

| | |
|---|---|
| Repo | https://github.com/mbracali/prj-gd-engine |
| Commit | `f0ff8d17912b7b5208ecf47e4a569b35aa6abcf2` (2026-11-30, "Merge pull request #159 from mbracali/feature/20261127-additive-music-menu-wave2"), the same pin as guitar-hero-vita |
| gd-game-04 version | 1.1.10, `ready_to_play: true`, `completeness: 0.87` (its README's "0.0.1, not ready" is stale) |
| Upstream Vita backlog | GDALL-024 is gd01 only; nothing for gd04 |

Re-clone: `git clone https://github.com/mbracali/prj-gd-engine.git upstream && git -C upstream checkout <commit>`

## The disc

- Xbox 360 GH3, `dump/Guitar Hero III - Legends of Rock (USA, Europe).iso` (7.8 GB, git-ignored).
- XGD2 game partition at `0xFD90000`, 679 entries, about 3.6 GB of files.
- `default.xex`: title ID `415607F7`, media ID **`2C5FAD73`, version 2** (the original release).
  Upstream tested USA Rev 1 (media `43048167`, version 4). gd04 reads only the data, not the XEX code,
  and this disc passes every desktop test below.
- **DLC:** not needed and not supported. gd04's DLC scan natives (`EnumContentFiles` and others)
  return false (`upstream/gd-game-04/docs/flow.md` §7). Extra songs come from Custom Songs (other discs)
  and, later, our Clone Hero import.

## Desktop baseline (WSL, 2026-12-09)

Build: `tools/build-desktop.sh` (FFmpeg 62.11 from Ubuntu; 0 errors, 4 warnings).

| Test | Result on the user's disc |
|---|---|
| `--formattest` | all files parse: 2,731 QB files (16,552 scripts), 396 `.tex`, 227 `.wav`, Havok 903 bodies |
| `--shadertest <disc>` with `GD04_GLES=1` | **427 shader programs** compile (gd01 had 19); 3 material templates "not translated (control flow not supported)" |
| Headless boot smoke run | 1,500 frames, no errors |
| Song (`--song slowride --autoplay`), Art Deco | full venue, band, crowd, highway and HUD (screenshot checked, not kept) |

### Memory (`tools/mem-venues.sh`, Vita-like settings, peak RSS, 100 s of *Slow Ride*)

| Run | Peak RSS |
|---|---|
| No venue (`GD04_NO_VENUE=1`) | 523 MB |
| z_dive | 997 MB |
| z_party | 966 MB |
| z_prison | 997 MB |
| z_artdeco | 1,008 MB |
| z_hell | 960 MB |

- These are **upper bounds**: llvmpipe keeps every texture and compiled shader in process memory,
  plus Mesa itself. On the Vita, textures go to CDRAM/GXM memory and shaders are smaller GXM programs.
- Even so, a venue adds about 450–480 MB over highway-only, and the highway-only run is 523 MB.
  The Vita has about 365 MB + 128 MB. **We need a real breakdown before any Vita work.**
- With the desktop defaults (Vulkan tried first, then GL; PC enhancements on), the same runs peak at
  ~4.2 GB: never measure with defaults.
- Pitfall: a build without FFmpeg quits every song after ~1.5 s ("no XMA decoder"); the first
  memory runs measured nothing because of it. `mem-venues.sh` prints the wall time to catch this.

### Code facts that change the plan

- **Textures:** BC1/BC3 are uploaded compressed when `GL_EXT_texture_compression_s3tc` is present
  (`render/gl_device.cpp:312,436`); vitaGL exposes it **[verify]**. BC5 (RGTC) is CPU-decoded to RGBA8
  when the GPU lacks RGTC, which the Vita does: 4x memory for those textures. RGBA8 decoding of
  *all* 2D textures up to 512 px happens only with Enhanced "Sharper Text & Sprites" (off on Vita).
  (The first feasibility draft said all textures were decoded: wrong.)
- **GL 3 features:** UBOs (`glUniformBlockBinding`, `gl_device.cpp:625`), `glMapBufferRange` (519),
  `glFenceSync` (1018), `glBlitFramebuffer`. vitaGL is ES 2-level **[verify UBO support]**.
- **Audio:** XMA (FSB3) through libavcodec (`audio/xma_decoder.cpp`, guarded by `GD04_VIDEO`).
- **Movies:** Bink 1 (`DATA/MOVIES/BIK/*.bik.xen`) through FFmpeg.
- **Size:** about 61k lines (gd04 + `gd-engine-core/gh3`), gd01 about 44k.

## Phases and gates

Each gate is a go / no-go. Measured numbers go in the log below.

### Phase 0: desktop audit (in progress)

- [x] Workspace, upstream clone at the pin, desktop build with FFmpeg
- [x] Format, shader and smoke tests on the user's disc
- [x] Peak RSS per venue (upper bound)
- [ ] **Memory breakdown**: log texture bytes by format (BC1/BC3/BC5/RGBA8) and by pak, mesh/vertex
      bytes, audio stream buffers, QB/script heap, per venue. Add a counter in `GlDevice::createTexture`
      and buffer creation (a desktop-only patch or `LD_PRELOAD` shim, as gd01's shader dump did)
- [ ] Heap-only figure without Mesa (heaptrack or malloc hooks) to separate game memory from the driver
- [ ] Dump all 427 shader programs as `GD04_GLES=1` sources; run gd01's ES 1.00 rewrite on them
      (`guitar-hero-vita/vita/src/glsl_es100.cpp`) and count failures by feature (UBO, texelFetch, MRT,
      loops, `flat`, shadow samplers)
- [ ] Measure XMA decode cost per song stream and Bink decode cost per frame on desktop (to scale for the A9)
- **Gate 0:** a credible path to under ~300 MB RAM + ~110 MB CDRAM for one venue (with texture
  downscaling / mip dropping / no shadows), and a shader rewrite path for the UBO shaders.

### Phase 1: Vita boot to the main menu

- `vita/` CMake project from gd01's; vitaGL shim; SDL3-Vita; FFmpeg for VitaSDK with only the xma1/xma2
  and bink decoders **[verify vdpm package or build our own]**
- UBO → uniforms shim; map/fence fallbacks; BC5 → a smaller format (two-channel or reconstructed)
- Disc reading from `ux0:` / `uma0:` (7.8 GB image: exFAT on SD2Vita **[verify Ensō + FAT32 4 GB limit
  on ux0 with the official memory card]**). Option: a PC tool that extracts only the files gd04 reads.
- **Gate 1:** boots to the main menu on hardware with music.

### Phase 2: one song, one venue

- Memory fixes from Phase 0, Light profile (crowd off, no shadows, no post-FX, no accessory physics)
- **Gate 2:** a full song in one venue on hardware, no crash, 30 FPS average. If venues cannot fit,
  fall back to a **Notes Only** release (highway, HUD, audio) and keep venues as a later goal.

### Phase 3: modes, movies, polish, release

- Career, co-op, face-off, battles and bosses; save data; Vita controls (gd01's layouts, rear touch,
  ds34vita); movies converted on PC to H.264 for the hardware decoder, or skipped
- LiveArea art (our own), release script, README with the 360-disc requirement up front

## Open questions

- The user's players: tell them early that a **360 disc dump** is required (no PS3/PS2/Wii/PC)?
- Ask the maintainer whether gd04 will support other disc versions or a GLES 2 path?
- Data folder name on the Vita (`gh3vita`?) and title ID for the VPK.

## Log

- 2026-12-09: Feasibility study (`docs/feasibility.md`). Workspace created, upstream cloned at the
  gd01 pin, desktop gd04 built (FFmpeg 62), all desktop tests pass on the user's original-release disc,
  peak-RSS upper bounds measured per venue (table above). Next: Phase 0 memory breakdown and shader dump.
- 2026-12-09: **Direction changed to a PS2-version reimplementation** (user). RE allowed for this
  project (CLAUDE.md rule 2). PS2 disc survey by two helper agents plus main session, key results
  re-run by the main session (charts 423,237 notes both discs; QB 1,439 files, 0 bad):
  `docs/ps2-survey.md`, tools in `tools/ps2/`. The 360 Phase 0 items above are no longer planned.
  Next: decide the code layout, then Phase P1.
- 2026-12-09: User decisions: code layout = our own `engine/` reusing upstream files (approved);
  GH3 PS2 songs in GH Vita deferred, kept under "Later" above. Next: Phase P1.
- 2026-12-09: **Phase P1 built and checked** (main session: build setup, app; helper agents: data layer,
  audio). Results under Phase P1 above. Next: the user's play-test, then Phase P2 (textures, menus).
- 2026-12-09: **Phase P2 started.** P1's open items deferred to the Vita play-test (user). Fonts done
  (helper agent P2b). gh3shell boots GH3's PS2 scripts to the main menu (gd04 boot walk passes); the
  PS2 opcode 0x4C is `!=`. Texture decoder in progress (helper agent P2a). Status under Phase P2.
- 2026-12-09: Textures done (helper agent P2a: 5,822 textures, 0 failures, re-run here). gd04's
  **quick-play walk passes on the PS2 disc** (boot → menus → song with PS2 audio → results → autosave →
  setlist). PS2 platform answers, memory card and save-successor natives added. Next: the textures in
  gd04's texture cache (per-flow-state paks), then SFX and menu music.
- 2026-12-09: The PS2 textures reach the screen through gd04's unchanged texture cache and highway
  (`.img` keys from the header, the PS2 highway art under gd04's keys). Next: the highway surface (a
  PS2 `data/scene.cpp`), menu backdrops, SFX and menu music.
- 2026-12-09: Highway surface done: the guitarist's PS2 highway image through gd04's material lookup
  (`data/pak.cpp` + our `data/scene.cpp`); PS2 models parse empty until P4. formattest checks all 76
  guitarist bodies. Next: menu backdrops, SFX and menu music.
- 2026-12-09: Menu backdrops done. The PS2 menus draw sprites, not a movie; each pak's loader script
  (`.sqb`, `LoadAsset ... desc =`) names its images, now read by `data/pak.cpp`. PS2 `.img` rows are
  bottom-up and are flipped on decode. Main menu and setlist show their PS2 art. Next: SFX and menu
  music, then the button bar.
- 2026-12-09: Sound done: SFX.WAD effects (the PS2's AddSfxHeader table), menu music and setlist
  previews streamed from their `.ISF` files; our `audio/sfx` replaces gd04's (`docs/ps2-sound.md`).
  The last unhandled natives answered. Next: the button bar, `.stex`, a pass over the other menus.
- 2026-12-09: Button bar done: the PS2's button font under the name gd04 draws glyphs from; help
  bar and setlist tabs show the PS2's fret and strum buttons. Next: `.stex`, a pass over the other menus.
- 2026-12-09: `.stex` checked: model skins only, nothing 2D asks for them; moved to P4. Next: a
  pass over the other menus (career, options, multiplayer, training) to close P2.
- 2026-12-09: Menu pass: gd04's walks on the PS2 scripts, 12 of 14 pass (boot: its known black frame). Fixed on the way: the
  results photo's PS2 name, the options / guitar select / setlist tab differences, the guitar
  select's and store's lists (PS2 C functions), the practice preview (SongLoadFSB, start, stop),
  the song paks' QBs (`.mqb`, `songs/<id>.pak`) and 8 song IMFs with uneven stems (Barracuda could
  not start). gd04's VM logs its UNHANDLED calls only with `GD04_UILOG=1`; walks now run with it.
  Practice fails only its wall-clock sync check, and gd04 on the 360 disc fails the same check on
  this PC (speed 0.67: 48 ms late), so it is the headless WSL timing; to measure on hardware (P3).
  Next: P2's gate review, then P3 (Vita bring-up).
- 2026-12-09: P2 gate review. The in-song HUD had no art (gd04's native skipped the PS2's HUD pak
  loads in `start_gem_scroller`) and, once loaded, drew the PS2's half-size art at the 360 layout's
  scale. Both fixed: the HUD pak by mode, and the art drawn at the 360 size (1P and the PS2's 2P tables).
  The co-op, face-off and battle walks now take a screenshot in the song. Recommendation: go to P3;
  the user decides.
- 2026-12-09: P3 started (user). Vita build: CMake project in `vita/` sharing the shell's source
  selection (`engine/cmake/gh3_shell_sources.cmake`), sceIo disc reads, a vitaGL render device, shader
  conversion checked on desktop (15/15 valid GLSL ES 1.00), placeholder LiveArea art. The VPK builds.
  The Vita was not reachable (192.168.18.75, the sister's last address), so no hardware run yet.
  Next: the user copies the PS2 `.iso` to `ux0:data/gh3vita/` and starts vitacompanion, then
  `VITA_IP=<ip> tools/vita-loop.sh --install`.
- 2026-12-09: First hardware runs (user's Vita, vitacompanion). Fixed on the way to the menus: vitaGL's
  GL_PACK_ALIGNMENT error, the `.iso` lookup (32-bit `off_t`), libstdc++ threads (libpthread whole),
  newlib's missing `%zu`, the PC enhancements on by default (15 s texture load). User: autosave notice,
  start screen, menu music and sound effects work; quick play shows the highway and notes on black (no
  venue until P4) with the song audio. Only 3 frets worked (gd04's L2 L1 R1 R2 Cross table): the
  user's GH Vita layout is now the default. Next: the user's check of the frets, then fps and memory.
- 2026-12-10: User's check: all five frets work, Circle does not pause; chords often missed. Cause: gd04
  applies `disallow_tolerance_strums` (a second strum while one is forming is a miss) to pads, where
  every fret press strums; its own FINDINGS.md says guitars only. Fixed in `engine/src/game/player.cpp`
  (all our builds). PC test of the judge: buttons 1-2 frames apart hit 0 of 3 chords before, 3 of 3 now
  when pressed inside the window. Button Layouts 1 / 2 / 3 added. Both not yet checked on hardware (Vita
  unreachable). Next: the user's check, then fps (`GD04_PERF=1`) and memory.
- 2026-12-10 (later): User's check: chords work. Song frame rate (one song, *Knights of Cydonia* Medium,
  no venue, `GD04_PERF=1`): 59-60 fps while playing, about 15 of 16.4 ms waiting for the screen; single
  frames of 40-120 ms around the intro and the pauses, one of 553 ms at the start. Memory at the boot
  notice: heap 30 of 224 MB (now logged every 10 s as `vita: memory`); in a song not measured yet.
  Built, not yet checked by the user: the pause menu takes Cross / Circle (the Vita guards took a paused
  song for a song being played); the menus use the same buttons in every Button Layout (Square = blue =
  ENHANCED, Triangle = yellow, R = orange); the touch screen works the menus and the pause menu (tap =
  choose, the help bar's buttons too, drag = scroll), never the song. Vita deviations: touch and mouse
  settings always on and, with Shake for Whammy, left out of Enhanced; no on-screen touch buttons; the
  "press any button" screen still needs a button. The 0x0500 GL error is gone (see the hardware findings).
  Next: the user's check of these, layouts 2 / 3, the rear touchpad.
- 2026-12-10 (later): User's check on hardware: the pause menu by button and touch, ENHANCED on Square and
  Button Layouts 2 / 3 work. The menu drag felt inverted: it now moves the highlight the way the finger goes.
- 2026-12-10 (later): The button bar and the setlist tabs show the Vita's buttons (the PS2 font's own pad
  glyphs) instead of guitar frets: Cross select, Circle back, Triangle yellow, Square blue, R orange, D-pad
  up / down (`engine/src/data/font.cpp`; on a PC `GH3_PAD_GLYPHS=1`). Vita deviation. Checked on the PC
  (quick-play walk and screenshots). User's decision: Cross selects and Circle goes back in the menus,
  whatever the Button Layout. Cosmetic: the setlist tabs' wider glyphs touch their text.
- 2026-12-10 (later): Two fixes from the user's Vita screenshot, both fixed positions in the disc's scripts,
  changed as they load (`engine/src/script/globals.cpp`, `fixMenuLayout`): the button bar's right pill ends
  (`user_control_build_pills` puts them inside the body, whose square corners showed; all builds), and the
  setlist tabs' icons 14 units to the left (pad icons only). Checked on the PC (quick-play walk, screenshots).
- 2026-12-10 (later): Gamepads / Enhanced, from the user's Vita screenshots: their button bar now uses the
  PS2's menu font and spacing (`engine/shell/gd04/ui/port_screens.cpp`; it had the 360's), and characters the
  PS2's fonts lack (`"`, `;`, brackets, curly quotes: drawn as an A) take the nearest they have
  (`engine/src/data/font.cpp`). Checked on the PC (gamepads walk, screenshot). The walk `mouse` fails on
  a 360-only check (the main menu's leaderboards entry): to adapt or drop.
- 2026-12-10 (later): "Save not found" from the user's Vita screenshot: the YES / NO box and its highlights were
  off the left edge. gd04's `GetScreenElementPosition` ignored `absolute` (the element's place on the screen);
  ours computes it (`engine/shell/ps2_natives.cpp`, `addPs2UiNatives`). The PS2's memory card warnings, audio
  settings (unchanged on screen) and the multiplayer mode menu use it (the last not looked at yet). Checked on
  the PC (options walk, screenshots). Known: the warning's text shows the PS2's `^` marks.
- 2026-12-10 (later): **The save was refused at every start** (found after the user's "Save not found"
  screenshot; on the PC too). `ps2_memcard_load` compares `globaltag_checksum` before and after the load; the
  scripts add it up from names (`setup_globaltags`), which gd04 could not do, so it never matched. Fixed:
  name + name in `engine/shell/gd04/script/vm.cpp`; `ClearGlobalTags` added, and saves without the stamp kept
  (`engine/shell/ps2_natives.cpp`). PC: boot walk with a kept save loads it, also the user's Vita save.
  Known: `save.json.bak` is 0 bytes on the Vita (the backup copy fails); `SetStereoSound` missing.
- 2026-12-10 (later): The quit-song warning's box sat 60 units below its words: `create_popup_warning_menu`'s
  two-choice box offset is moved to its one-choice value (`fixMenuLayout`). Checked on the PC (screenshot).
- 2026-12-10 (later): **In-song stutter at 60 FPS** (user report; "crowd sounds, as in GH Vita?"). Two causes:
  - Log lines, fflushed to the memory card on the game thread: a lost frame at most of the 2 s perf lines (59.4 FPS
    with no frame over 16.8 ms). Only runs with GD04_PERF=1 log that often, but ours all did. Now written by
    a writer thread, as in GH Vita (`vita_platform.cpp`, `SDL_SetLogOutputFunction` wrapped).
  - Partly the crowd sounds: every SFX.WAD sound was read and decoded on the game thread at its first play
    (57 ms, 5 late pictures, at the intro's crowd swell and applause; miss and crowd sounds the same). Now a
    worker thread (`engine/src/audio/sfx.cpp`); it keeps 8 MB of ADPCM instead of every sound as float.
  - New GD04_PERF line "vita: smoothness" every 5 s: late pictures and song clock steps. Hardware, *Slow Ride* on
    autoplay with the log fix only: 0 late in steady play, the song clock within 0.4 ms. With the sound
    worker too (hardware, same song): the intro's 57 ms hitch is 24 ms, no more than 2 late pictures in 5 s; a
    play with missed notes is still to be measured. Memory log: GH3VITA_MEMLOG=1.
  - Left: 20-100 ms at the pause menu and the song's start and end (scripts).
- 2026-12-10 (later): The user's own play (*Paint It Black*, Medium): no picture dropped in the song (300 in every
  5 s), 0-4 of them 22-27 ms late in the second half (scripts; not traced yet). Quitting still hitches (163 ms).
- 2026-12-10 (later): The quit menu's SONG ENDED was drawn off the top left corner: `create_song_ended_menu` gives
  its position twice and the second wins; set to their sum (`fixMenuLayout`), in the red badge. PC screenshot.
- 2026-12-10 (later): Hardware: a song peaks at 59 MB of the 224 MB heap, with 48 MB of VRAM and 67 MB of vitaGL RAM
  free; the practice walk passes (gems within 7 ms, wall clock x speed within 40 ms); the boot walk passes (no
  black frame). The freeze at song start is on the loading screen and before the 8 s intro: left (user: pause
  and quit hitches not noticed either). `save.json.bak`: made by a rename (`vita/gd04/game/save.cpp`), and taken back
  if save.json is missing (the rename works on hardware). `^` in the PS2's texts marks words to keep on one line: not
  drawn (`engine/src/data/font.cpp`).
- 2026-12-10 (later): **Hardware walks for gate P3** (59.9 FPS in the songs of every mode): boot, options, vault, lose,
  back, quick play, practice, co-op, face-off, boss battle, hub and store pass. Battle ran into its sudden death, past
  the test's time. The career walk stops at the band name only because it types with a keyboard's Enter; the
  boss walk goes through the same career screens. **Gate P3 is met on the numbers; moving to P4 is the user's call.**
- 2026-12-10 (later): **P4 started: the venues' geometry** (`docs/ps2-models.md`; `engine/src/data/ps2_geom.cpp`,
  `venue.cpp`, `engine/shell/gd04/render/venue_view.cpp`, which replace gd04's 360 ones). All eight song venues load
  and draw on the PC, no texture or node missing (`--venuetest`). Meshes of one state share a draw: 42-116 draws a frame.
  Hardware, *Slow Ride* on autoplay in z_video (the most triangles, 20,023), no band or crowd: 59.9 FPS, 1 ms of
  CPU for the venue. The 8-bit texture layout bug found on the way also affected the characters' skins.
  - **Not drawn yet:** sprites, props (`.mdl`), light show (no snapshot applies yet, so venues look darker than
    they should [verify]), moving objects, light beams and projectors, shadows.
  - Build gotcha: adding a header that replaces one of gd04's needs `ninja clean` in the build folders; ninja does
    not see that the include now finds another file, and the old objects crash.
- 2026-12-10 (later): **The venues' light show** (`docs/ps2-models.md` "Lighting"): light group colours, light housings
  with their glows and beams, the spots on the floor, sprites, moving objects, particle textures (the zone paks'
  `.pimg`). Fixed on the way: level objects were drawn at the origin instead of at their node; the z_hell puppet
  scripts hung the load. PC: all eight venues run, 56-155 draws a frame without the band. Hardware: measured with the band, below.
- 2026-12-10 (later): **The band** (`docs/ps2-models.md` "Skins", "Skeletons and animation";
  `engine/src/data/ps2_skin.cpp`, `anim.cpp`, `engine/shell/gd04/data/band.cpp`, `render/band_view.cpp`). PC: gd04's
  `--chartest` loads, animates and draws all 80 bodies and 117 instruments on the disc; the band plays in all eight
  venues, and a quick-play song runs to the end with it. Skinned and lit on the CPU (about 13,000 vertices a song).
  Deviations: no shadows; hair and chains do not swing (no `.rag` on the PS2 disc). `--chartest` still reports 4
  failures: 2 guitars' textures that are not found (Firebird sunburst, Star sky blue), and the "framed" singer cameras
  in z_budokan and z_wikker (songs without a singer there). The fret hand does not slide along the neck (no clips).
  Hardware (2026-12-10, *Slow Ride* by the walk, crowd and stage peds off, song lines after the first): z_video
  31.6-37.5 fps, z_budokan 35.2-41.4, z_hell 41.4-48.9; no crash. The 30 fps of gate P4 is met without the crowd.
  The CPU is the limit (GPU wait 0): the band takes 18 ms of z_video's 29 (14 in z_budokan, 12-13 in z_hell) and a
  shadow pass 0.4-2.6 ms though nothing casts one. To speed up before the crowd: that pass, then skinning on the other cores.
- 2026-12-10 (later): **The crowd and the stage characters** (`docs/ps2-models.md` "Crowd"; `ps2_geom.cpp`,
  `venue_view.cpp`, shell copies of `crowd.cpp`, `stage_peds.cpp`). PC (`--venuetest`): the crowd shows in all eight
  venues; the guards, caged dancer, dragon, knights, hammer, puppet and devil girls play their animations. The dancers are
  drawn side by side into one 512 x 256 texture, the cards in one draw. Hardware: the crowd stands the
  right way up (screenshot of z_budokan); the dancers' target and the draw take about 2.6 ms a frame together.
- 2026-12-10 (later): **Faster characters: gate P4's frame rate met with everything on.** No shadow maps (`GD04_NO_SHADOWS` set by
  `shell_stubs.cpp`: two unused depth targets and their pass); the skinning and lighting in NEON intrinsics
  (`band_view.cpp`; the plain C++ version of the same code gives pictures identical to before on the PC); a character
  out of view is not skinned. The first NEON version, on small
  wrapper types, gained nothing (16 ms for 15,108 vertices: values moved between NEON and ARM registers); one kernel
  that stays in NEON registers takes 6.8 ms. Hardware (*Slow Ride* by the walk, crowd and stage peds on, song lines
  after the first): z_video 38.6-48.0 fps (27.8-31.9 before), z_budokan 43.1-47.9, z_hell 35.8-57.5; no crash. PC: a quick-play song in z_artdeco with everything on runs to its end.
- 2026-12-10 (later): **Skinning on three cores** (`engine/src/render/worker_pool.h`, `band_view.cpp`): the vertices of one
  view's characters in chunks of 512, shared between the render thread (now pinned to core 0) and two workers (cores 1
  and 2); views under 2,048 vertices (the crowd's dancers) stay on the render thread. `GD04_SKIN_THREADS=0` turns it
  off. PC: `--chartest`'s 65 pictures identical to before; the pool passes ThreadSanitizer. Hardware (*Slow Ride* by the
  walk, crowd and stage peds on, average of 17 song lines, off -> on in the same build): z_video 43.6 -> 51.9 fps,
  z_budokan 46.2 -> 51.6, z_hell 46.3 -> 51.5; no crash. z_video's skinning 6.4 -> 2.5 ms. Not checked by ear: the
  sound while the workers run **[verify]**.
- 2026-12-10 (later): **The characters' vertices in GL buffers** (`vita/gd04/render/gl_device.cpp`): a dynamic vertex buffer
  whose whole contents are replaced goes to `glBufferData`, not a client array. For client arrays vitaGL finds each
  draw's highest index by reading all its indices back (from the GPU's memory) and copies the vertices. A character's
  meshes now share one buffer offset (`band_view.cpp`: their indices count from the buffer's start): vitaGL keeps an
  interleaved attribute's offset in 16 bits, so one past 64 KB draws wrong (now logged), and each new offset makes a
  vertex program. PC: `--chartest`'s 65 pictures identical. Hardware (as above): z_video 51.9 -> 57.7 fps, z_budokan
  51.6 -> 58.1, z_hell 51.5 -> 57.4; z_video's band draws 2.4 -> 0.3 ms; no crash, the band right in screenshots.
  - Left: the lowest 5 s are 46-53 fps. The largest parts now: the venue's meshes (2.7-7.8 ms), then the crowd (2.2-2.4),
    the upload (0.6-1.0), the highway and HUD (1.7-2.1).
- 2026-12-10 (later): **GL thread** (`vita/src/threaded_device.cpp`): gd04's `RenderDevice` calls of a frame recorded and
  replayed on core 2, handed over once a frame (GH Vita's proxies every GL function instead; here all GL is behind the
  one interface). What makes, destroys or reads something waits for the thread and runs on the game's.
  `GH3VITA_GL_THREAD=0` (args.txt) turns it off. The game runs up to a frame ahead of the screen, so a picture can be a
  frame later than before: **[verify]** the timing's feel by the user. Hardware, one run each, in the song (off -> on):
  z_video 58.6 -> 58.6 fps, z_budokan 58.4 -> 59.7, z_hell 55.3 -> 57.0, z_wikker 58.9 -> 59.7. A small gain: in
  z_video's slow moments the time moves from "crowd" (where the target changes) to the GL thread, so the GPU is
  probably the limit there **[verify]**.
  - All eight venues run with it, no crash. Screenshots of artdeco, dive, party, prison, wikker and memory (vitaGL's RAM
    66-69 MB free, steady; VRAM 11-18 MB free in a song) are fine. Not run: a long session; the sound by ear.
  - Fixed: the rule for streamed vertex buffers (237b92a) could take the venue's moving meshes' buffer once it grew to
    exactly a frame's size, and those draw from offsets past 64 KB (z_wikker, drawn wrong). Now only a buffer replaced
    whole at the size it was made with, and never drawn from an offset.
- 2026-12-10 (later): User's check of the GL thread (*Before I Forget*, Medium): timing feels fine, no crackle. Two
  reports, both worked on:
  - **Main menu at 2-4 fps after the start**: gd04 makes the band scene behind its Enhanced / Gamepads pages while the
    first menus run (6-7 s). Left out on the Vita (`vita/gd04/app.cpp`, a copy with one default changed): those pages
    are black behind. Hardware: main menu 2.1 -> 53.9 fps.
  - **A green hold often missed**: the song has ~25 yellow holds that run straight into a green one. The judge goes by the
    highest fret held, so green pressed on time was lost when yellow was let go more than ~35-50 ms later
    (`strum_before_forming`). On a pad, that press now counts when the higher button is let go within the note's window
    (100 ms late); guitars unchanged (`engine/src/game/player.*`; `engine/src/tests/judgetest.cpp`, 0 failures). A
    deviation from gd04: what the original does when a pad's button is let go is not known **[verify]**. Every missed
    note is logged ("judge:"). **[verify]** by the user that this was the cause.
- 2026-12-10 (later): User's second check: occasional stutters, colour bars behind the stage, very small hit flames, the
  whammy maybe not working.
  - **Colour bars (z_video)**: a PS2 level object can have two flags, `createdonprogress` and `createdfromvariable`; the
    port read only the first, so things meant for one mood of the show were drawn all at once. Both must be on now
    (`data/venue.*`, `Node::created`). It also cleared white patches in z_wikker and concerns z_prison's guards. Also:
    z_video's floor mesh (blend 0xA9) scales what is behind it (`Mode::Scale`); it was drawn as a brightening.
  - **Hit flames**: sized from the PS2's pictures, smaller than the 360's that gd04's numbers are for. The flames, the
    hold effect and the sparks keep the 360's sizes (`render/highway2d.cpp`).
  - **Whammy**: only the sticks' left / right counted on the Vita's pad; now up / down too. The log says how far it went
    ("vita: whammy:", at a song's end). Not tried by hand **[verify]**.
  - **Stutters, sounds**: SDL's audio thread holds its device's lock while the Vita plays a buffer, so binding or freeing
    a sound's stream took up to 23 ms on the game thread, for each sound started or ended. `Sfx` now keeps 16 streams
    bound and uses them again. Hardware: no slow sound left in a song (all eight venues).
  - **Stutters, GPU**: z_video's wide shots are GPU-bound (smoke, fire and the crowd's overdraw). Particles without a
    burn or a visible alpha cut, and blended venue meshes, use programs without `discard`. Half floats in the pixel
    programs gave no measurable gain (not kept); raising the skinning workers' priority neither.
  - `GD04_FRAMELOG=1` now logs what made a frame, a script, a sound or a GL frame slow. vitaGL compiles GLSL at
    `glLinkProgram` (its default mode), not at `glCompileShader`.
  - Hardware (*Slow Ride* by the walk, until it is won, about 65 s a venue): 59.3-59.9 fps in all eight venues, 1-2 %
    of the pictures late (z_hell 5 %, z_artdeco 3 %), no crash.
  - Left: a few seconds after a song is won at 50-55 fps (CPU), the autosave's 2 s freeze, some 20-60 ms frames at a song's
    start and end. GH Vita (gd01) probably has the same sound lock **[verify]**.
- 2026-12-11: Moved into the guitar-hero-vita repository as `games/gh3/` (user), with its history. Built and run with that repository's `tools/build-vita.sh gh3` and `tools/vita-loop.sh --game gh3`; its copies of `glsl_es100` and `dlfcn.h` are now `shared/vita/`. Build folder: `/root/build/vita/gh3`.
