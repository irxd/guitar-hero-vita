# GH3 PS2 sound effects and streams

What the PS2 disc's sound effects and non-song streams are, and how the scripts reach them. Song
audio (`MUSIC/*.IMF`) and the MSVp container are in `docs/ps2-survey.md`. Marks as in the other docs:
C = checked on the data, I = inferred, G = guess.

## Sound effects: `SOUNDS/SFX.WAD`

- 642 VAGp files back to back (Sony PS-ADPCM, mono each; 0x30-byte big-endian header: `VAGp`,
  version, 0, data bytes at 0x0C, rate at 0x10, name[16] at 0x20) (C).
- **The table is a script**, `init_sfx_wad_header` (`scripts\sfxheader.qb`), run by `guitar_startup`:
  558 calls of `AddSfxHeader {Name samplerate stereo start length}` (C).
  - `start` is the byte offset of the sound's VAGp header in SFX.WAD.
  - `length` is about the left channel's size (header + data + padding; not needed to decode).
  - `stereo = true` (84 sounds): the right channel is the **next** VAGp. It starts a frame or so
    after the left one's data (16 bytes after it for `UI_Sound_01`), so it is looked for, not
    computed. 558 + 84 = 642 (C).
- `Name` is the sample key the sound-event containers use (`<event>_container`), the same names as
  the 360's `.wav` members (`UI_Sound_01`, `Highway_Rise`, `Guitar_Lick_22`, ...) (C: the quick-play
  walk's events all resolve).
- Rates: mostly 11,025 Hz; 8,000 (UI), 16,000 and 22,050 occur (C).

### `global_sfx_addresses_ps2`

A second table (`global_sfx_dat_ps2.qb`, 58 entries: `offset size checksum SecondChecksum vol Freq`,
`SECONDCHANNEL` on the right halves) lists 29 stereo crowd, bad-note, star-power and volume-test
sounds, 1,093,248 bytes in all (C). Its offsets don't point into SFX.WAD, and no file of that size
was found. Several of its names (`Crowd_Bad_To_Med`, `Crowd_Med_To_Good`) are also in SFX.WAD's
table. It may be a copy the game keeps in sound memory (G). Not used by the port.

## Streams

Played by the scripts through their own natives (C: PS2 scripts `Menu_Music_On`,
`Menu_music_Checking`, `PreloadRandomMenuSong`, `setlist_songpreview_monitor`):

| Call | Use |
|---|---|
| `PreloadSoundStream filename = 'OTHER\MENMUSIC\MENPAINT' samplerate = 22050 stereo = true menumusic` → `unique_id` | menu music: `STREAMS/<filename>.ISF` (6 songs, `Menu_Music_Array`) |
| `PreLoadChecksumStream <song> samplerate = 33075 stereo = true vol` → `unique_id` | setlist preview: `MUSIC/<X>/<key>.ISF` |
| `PreLoadChecksumStream ... practice = true extrapath songrate samplerate = 11025` | practice speeds (pre-slowed `MUSIC/<speed>/*.MSV`): **not played yet** |
| `PreLoadStreamDone`, `StartPreLoadedStream`, `IsSoundStreamPlaying`, `StopSoundStream` | by `unique_id` |
| `LoadMoreMenuMusic`, `MenuMusicPreloaded` | the next menu song loaded ahead while one plays |
| `EnableMenuMusic`, `SetMenuMusicVolume vol` (0..11), `GetRandomArrayElement` | |

The port plays these as Sfx voices decoded half a second ahead of the device (`Sfx::playStream`):
nothing is loaded ahead, so `LoadMoreMenuMusic` answers yes and `MenuMusicPreloaded` no, and the
scripts start the next random song a second after one ends. They play on the busses the 360's sound
events use for the same music (I: the 360's names): `Music_FrontEnd` (from `Menu_Music_SE_struct`)
and `Music_Setlist`. Both are under `User_Band`, which the band-volume setting turns down, so the
streams' own `vol` and `SetMenuMusicVolume` are not applied again.

The practice section preview (C: PS2 scripts `practice_songpreview_monitor`, `preload_song`,
`SetSeekPosition_Song`, `begin_song`, `startpreloadpaused_song`) plays the song's own streams as
the 360's does, with two differences:
- `preload_song` first asks `SongLoadFSB song_prefix = <prefix>` (at full speed); false runs
  `DownloadContentLost` and returns. The port answers whether `MUSIC/<X>/<key>.IMF` is on the disc.
- `preload_song` seeks the streams itself (`SetSeekPosition_Song`), and `begin_song` starts them with
  `StartPreLoadedStream ... startpaused = 1`; there is no `PauseSound pause = 0` after it as on the
  360. The port takes that start as the unpause for gd04's preview stream (I: nothing else in the
  PS2 scripts unpauses it).
- Once a slower practice speed is set, `end_song` stops only `guitar_player1_unique_id`, with
  `StopSoundStream` (at that speed the PS2 plays one pre-slowed stream). For an id of gd04's preview
  the port stops the preview.
- The section markers come from the song pak's `<id>_markers`, loaded by `load_songqpak`: the PS2
  pak types the song's QBs `.mqb`, which `Pak` presents as `.qb` (`docs/port-plan.md`).

**Song audio with uneven stems:** 8 of the 87 song IMFs have stems of different lengths (up to
226,416 bytes, ~4 s; Barracuda's rhythm 96 bytes short). The interleave keeps every channel's blocks
(zero blocks after a short channel's end). The reader runs to the longest channel and plays silence
past a shorter one's end.

Other `STREAMS/OTHER/` files (C format, G purpose): encore crowds (`ENCORE/*.ISF`), venue intros
(`INTRO/*.ISF`), boss and band clips (`ENCBLD/*.MSV`). Not played yet.

## In the port

- `engine/src/audio/sfx.{h,cpp}` replace gd04's: the same voices, busses and stats; `addWad` for
  SFX.WAD sounds (read and decoded on a worker thread; 8 MB of ADPCM kept), `playStream` for MSVp files. gd04's `.wav` paks and FSB
  banks don't exist on the PS2 (logged once).
- `engine/shell/ps2_sound.cpp`: `AddSfxHeader` and the stream natives, added after gd04's sound and
  song-preview natives (which are compiled with their entry points renamed).
