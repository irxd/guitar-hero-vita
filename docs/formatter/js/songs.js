// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Dropped or picked files grouped into Clone Hero song folders (a folder
// with a song.ini), with what the PS Vita port can and cannot use in each.
// Rules as the port's song reader (vita/src/ch_songs.cpp).

export const VIDEO_RE = /^(video|bg|background)\.(webm|mp4|mkv|m4v|mov|avi|ogv)$/i;
export const OUT_VIDEO = 'video_vita.mp4';

/** files: [{ file: File, path: 'Pack/Song/notes.chart' }] -> [{ dir, name, files, video, notes, audio, issues }] */
export function findSongs(files) {
  const byDir = new Map();
  for (const f of files) {
    const i = f.path.lastIndexOf('/');
    const dir = i < 0 ? '' : f.path.slice(0, i);
    if (!byDir.has(dir)) byDir.set(dir, []);
    byDir.get(dir).push({ ...f, name: f.path.slice(i + 1) });
  }
  const songs = [];
  for (const [dir, list] of byDir) {
    if (!list.some((f) => f.name.toLowerCase() === 'song.ini')) continue;
    const lower = (f) => f.name.toLowerCase();
    const notes = list.find((f) => lower(f) === 'notes.chart' || lower(f) === 'notes.mid');
    const audio = list.filter((f) => /\.(ogg|opus)$/i.test(f.name) && !/^preview\./i.test(f.name));
    const other = list.filter((f) => /\.(mp3|wav)$/i.test(f.name) && !/^preview\./i.test(f.name));
    const video = list.find((f) => VIDEO_RE.test(f.name)) || null;
    const issues = [];
    if (!notes) issues.push('no notes.chart / notes.mid: the port skips it');
    if (!audio.length) issues.push(other.length ? 'only .mp3 / .wav audio: not read by the port yet' : 'no audio');
    songs.push({ dir, name: dir.split('/').pop() || 'song', files: list, video, notes, audio, issues });
  }
  for (const f of files) if (/\.sng$/i.test(f.path)) songs.push({ dir: f.path, name: f.path.split('/').pop(), files: [], issues: ['a .sng package: not read by the port yet'], skip: true });
  return songs.sort((a, b) => a.dir.localeCompare(b.dir));
}

/** The song's files that go to the Vita: all but its original video and an older converted one. */
export function keptFiles(song) {
  return song.files.filter((f) => f !== song.video && f.name.toLowerCase() !== OUT_VIDEO);
}

/** Files of dropped items (folders included), with their paths. */
export async function droppedFiles(dt) {
  const entries = [...dt.items].map((i) => i.webkitGetAsEntry?.()).filter(Boolean);
  if (!entries.length) return [...dt.files].map((file) => ({ file, path: file.name }));
  const out = [];
  const walk = async (en, prefix) => {
    if (en.isFile) out.push({ file: await new Promise((ok, no) => en.file(ok, no)), path: prefix + en.name });
    else if (en.isDirectory) {
      const reader = en.createReader();
      for (;;) {
        const batch = await new Promise((ok, no) => reader.readEntries(ok, no));
        if (!batch.length) break;
        for (const c of batch) await walk(c, prefix + en.name + '/');
      }
    }
  };
  for (const en of entries) await walk(en, '');
  return out;
}

/** Files from <input webkitdirectory>. */
export function pickedFiles(list) {
  return [...list].map((file) => ({ file, path: file.webkitRelativePath || file.name }));
}
