// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// A small MP4 writer for one H.264 video track at a constant frame rate:
// ftyp, moov (sample tables) before mdat, so a reader finds the index first.
// What the Vita's song video player (vita/src/song_video.cpp, minimp4) reads.

const enc = new TextEncoder();

function u32(n) { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, n); return b; }
function u16(n) { const b = new Uint8Array(2); new DataView(b.buffer).setUint16(0, n); return b; }
const zeros = (n) => new Uint8Array(n);

function concat(parts) {
  const len = parts.reduce((n, p) => n + p.length, 0);
  const out = new Uint8Array(len);
  let o = 0;
  for (const p of parts) out.set(p, o), (o += p.length);
  return out;
}
function box(type, ...parts) {
  const body = concat(parts.flat());
  return concat([u32(body.length + 8), enc.encode(type), body]);
}
const full = (type, version, flags, ...parts) => box(type, u32((version << 24) | flags), ...parts);
const MATRIX = concat([u32(0x00010000), u32(0), u32(0), u32(0), u32(0x00010000), u32(0), u32(0), u32(0), u32(0x40000000)]);

/**
 * samples: [{ data: Uint8Array (length-prefixed NAL units), key: bool }] in decode order, one every
 * 1/fps second, no B frames; avcC: the encoder's decoderConfig.description.
 * Returns a Blob (video/mp4).
 */
export function muxMp4({ width, height, fps, samples, avcC }) {
  const timescale = fps * 1000, delta = 1000;
  const durationMs = Math.round((samples.length * 1000) / fps);
  const ftyp = box('ftyp', enc.encode('isom'), u32(0x200), enc.encode('isomiso2avc1mp41'));
  const moovFor = (base) => {
    const offsets = [];
    let o = base;
    for (const s of samples) offsets.push(o), (o += s.data.length);
    const keys = [];
    samples.forEach((s, i) => { if (s.key) keys.push(i + 1); });
    const avc1 = box('avc1',
      zeros(6), u16(1),                       // reserved, data reference index
      zeros(16), u16(width), u16(height),     // pre-defined / reserved, size
      u32(0x00480000), u32(0x00480000), u32(0), u16(1),  // 72 dpi, reserved, frame count
      zeros(32), u16(0x0018), u16(0xffff),    // compressor name, depth, pre-defined
      box('avcC', new Uint8Array(avcC)));
    const stbl = box('stbl',
      full('stsd', 0, 0, u32(1), avc1),
      full('stts', 0, 0, u32(1), u32(samples.length), u32(delta)),
      full('stss', 0, 0, u32(keys.length), keys.map(u32)),
      full('stsc', 0, 0, u32(1), u32(1), u32(1), u32(1)),
      full('stsz', 0, 0, u32(0), u32(samples.length), samples.map((s) => u32(s.data.length))),
      full('stco', 0, 0, u32(offsets.length), offsets.map(u32)));
    const minf = box('minf',
      full('vmhd', 0, 1, zeros(8)),
      box('dinf', full('dref', 0, 0, u32(1), full('url ', 0, 1))),
      stbl);
    const mdia = box('mdia',
      full('mdhd', 0, 0, u32(0), u32(0), u32(timescale), u32(samples.length * delta), u16(0x55c4), u16(0)),
      full('hdlr', 0, 0, u32(0), enc.encode('vide'), zeros(12), enc.encode('VideoHandler\0')),
      minf);
    const trak = box('trak',
      full('tkhd', 0, 3, u32(0), u32(0), u32(1), u32(0), u32(durationMs), zeros(8), u16(0), u16(0), u16(0), u16(0),
        MATRIX, u32(width << 16), u32(height << 16)),
      mdia);
    return box('moov',
      full('mvhd', 0, 0, u32(0), u32(0), u32(1000), u32(durationMs), u32(0x00010000), u16(0x0100), zeros(10), MATRIX,
        zeros(24), u32(2)),
      trak);
  };
  const dataSize = samples.reduce((n, s) => n + s.data.length, 0);
  if (dataSize + 8 > 0xffffffff) throw new Error('the converted video is over 4 GB');
  const moovSize = moovFor(0).length;
  const moov = moovFor(ftyp.length + moovSize + 8);
  return new Blob([ftyp, moov, u32(dataSize + 8), enc.encode('mdat'), ...samples.map((s) => s.data)], { type: 'video/mp4' });
}
