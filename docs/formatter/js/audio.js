// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// A song's many audio tracks (drums, bass, vocals, ...) mixed into one, so the
// PS Vita decodes two tracks at most: guitar.opus (apart, since a missed note
// mutes it) and song.opus (everything else, added up as the port's player
// does: vita/src/ch_songs.cpp). Decoded by the browser, encoded with
// WebCodecs, nothing uploaded.
import { muxOggOpus, PACKET } from './ogg.js';

// As stemNames() and stemFiles() in vita/src/ch_songs.cpp.
const STEMS = ['guitar', 'song', 'rhythm', 'bass', 'keys', 'vocals', 'vocals_1', 'vocals_2',
  'drums', 'drums_1', 'drums_2', 'drums_3', 'drums_4', 'backing'];
const EXTS = ['.ogg', '.opus', '.mp3', '.wav'];
const RATE = 48000;
const BITRATE = { guitar: 128000, song: 160000 };
export const MIX_FROM = 3;  // songs with fewer tracks gain nothing

const stemOf = (name) => {
  const m = /^(.+)(\.(?:ogg|opus|mp3|wav))$/i.exec(name);
  const stem = m && m[1].toLowerCase();
  return m && STEMS.includes(stem) ? { stem, ext: m[2].toLowerCase() } : null;
};

/** The names of the tracks the port would play, guitar first. */
export function playedStems(names) {
  const out = [];
  for (const stem of STEMS)
    for (const ext of EXTS) {
      const name = names.find((n) => n.toLowerCase() === stem + ext);
      if (name) { out.push(name); break; }
    }
  return out;
}

/** True for a file that is one of a song's tracks (not its preview or crowd). */
export const isStem = (name) => !!stemOf(name);

export function audioEncodeAvailable() {
  return typeof AudioEncoder !== 'undefined' && typeof AudioData !== 'undefined' && typeof OfflineAudioContext !== 'undefined';
}

const stopped = (signal) => { if (signal?.aborted) throw new DOMException('stopped', 'AbortError'); };

/** The file's sound at 48 kHz, as an AudioBuffer. */
async function decode(blob, name) {
  const bytes = await blob.arrayBuffer();
  try {
    return await new OfflineAudioContext(2, 1, RATE).decodeAudioData(bytes);
  } catch {
    throw new Error('the browser cannot read ' + name);
  }
}

const stereo = (buf) => [buf.getChannelData(0), buf.getChannelData(buf.numberOfChannels > 1 ? 1 : 0)];

/** left, right: 48 kHz samples. Returns an Ogg Opus Blob. */
export async function encodeOpus(left, right, bitrate, { signal, onProgress = () => {} } = {}) {
  const config = { codec: 'opus', sampleRate: RATE, numberOfChannels: 2, bitrate, opus: { frameDuration: 20000 } };
  if (!(await AudioEncoder.isConfigSupported(config)).supported) throw new Error('this browser cannot encode Opus');
  const packets = [];
  let head = null, error = null;
  const encoder = new AudioEncoder({
    output: (chunk, meta) => {
      const d = meta?.decoderConfig?.description;
      if (d && !head) head = ArrayBuffer.isView(d) ? new Uint8Array(d.buffer, d.byteOffset, d.byteLength).slice() : new Uint8Array(d).slice();
      const data = new Uint8Array(chunk.byteLength);
      chunk.copyTo(data);
      packets.push(data);
    },
    error: (e) => { error = e; },
  });
  encoder.configure(config);
  try {
    const total = left.length;
    const padded = Math.ceil((total + 8 * PACKET) / PACKET) * PACKET;  // silence to push out what the encoder holds back
    const block = PACKET * 50;
    for (let at = 0; at < padded; at += block) {
      stopped(signal);
      const n = Math.min(block, padded - at);
      const data = new Float32Array(n * 2);
      if (at < total) {
        data.set(left.subarray(at, Math.min(total, at + n)), 0);
        data.set(right.subarray(at, Math.min(total, at + n)), n);
      }
      const audio = new AudioData({ format: 'f32-planar', sampleRate: RATE, numberOfFrames: n, numberOfChannels: 2, timestamp: Math.round(at * 1e6 / RATE), data });
      encoder.encode(audio);
      audio.close();
      while (encoder.encodeQueueSize > 8 && !error) await new Promise((r) => setTimeout(r, 1));
      if (error) throw error;
      onProgress(at / padded);
    }
    await encoder.flush();
    if (error) throw error;
    if (!head || head.length < 19) throw new Error('the encoder gave no Opus header');
    return muxOggOpus(packets, head, total);
  } finally {
    if (encoder.state !== 'closed') encoder.close();
  }
}

/**
 * files: the song's [{ name, blob }]; returns the list with its tracks
 * replaced by guitar.opus / song.opus, or null when there are too few to mix.
 * Throws when a track cannot be read (the caller keeps the originals).
 */
export async function mixStems(files, { signal, onProgress = () => {} } = {}) {
  const names = playedStems(files.map((f) => f.name));
  if (names.length < MIX_FROM) return null;
  const blobOf = (name) => files.find((f) => f.name === name).blob;
  const guitar = names.find((n) => stemOf(n).stem === 'guitar');
  const others = names.filter((n) => n !== guitar);
  const steps = others.length + 2;
  // One track in memory at a time, added to the mix.
  let left = new Float32Array(0), right = left;
  const longer = (a, n) => { const b = new Float32Array(n); b.set(a); return b; };
  for (const [i, name] of others.entries()) {
    stopped(signal);
    onProgress(i / steps);
    const buf = await decode(blobOf(name), name);
    if (buf.length > left.length) left = longer(left, buf.length), right = longer(right, buf.length);
    const [l, r] = stereo(buf);
    for (let k = 0; k < l.length; k++) left[k] += l[k], right[k] += r[k];
  }
  const out = files.filter((f) => !isStem(f.name));
  const at = (step) => (f) => onProgress((step + f) / steps);
  out.push({ name: 'song.opus', blob: await encodeOpus(left, right, BITRATE.song, { signal, onProgress: at(others.length) }) });
  if (guitar) {
    let blob = blobOf(guitar);
    if (stemOf(guitar).ext !== '.opus') {  // the port plays tracks of one sample rate only
      const buf = await decode(blob, guitar);
      blob = await encodeOpus(...stereo(buf), BITRATE.guitar, { signal, onProgress: at(others.length + 1) });
    }
    out.push({ name: 'guitar.opus', blob });
  }
  onProgress(1);
  return out;
}
