// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// A small WebM / Matroska reader: the first video track and its frames
// (what a Clone Hero video.webm holds), for WebCodecs' VideoDecoder.

const ID = {
  Segment: 0x18538067, Info: 0x1549a966, TimecodeScale: 0x2ad7b1, Duration: 0x4489,
  Tracks: 0x1654ae6b, TrackEntry: 0xae, TrackNumber: 0xd7, TrackType: 0x83, CodecID: 0x86,
  CodecPrivate: 0x63a2, Video: 0xe0, PixelWidth: 0xb0, PixelHeight: 0xba, ContentEncodings: 0x6d80,
  Cluster: 0x1f43b675, Timecode: 0xe7, SimpleBlock: 0xa3, BlockGroup: 0xa0, Block: 0xa1, ReferenceBlock: 0xfb,
};
// Level 1 elements: an unknown-size Cluster ends where one of these starts.
const LEVEL1 = new Set([ID.Cluster, 0x1c53bb6b, 0x1254c367, 0x1941a469, 0x1043a770, 0x114d9b74, ID.Info, ID.Tracks]);

export class WebmError extends Error {}

/** bytes: Uint8Array of the whole file -> { codec, description, width, height, durationUs, frames: [{ data, timestampUs, key }] } */
export function readWebm(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let pos = 0;
  const vint = (keepMarker) => {
    const first = bytes[pos];
    if (first === undefined) throw new WebmError('the file ends early');
    let len = 1, mask = 0x80;
    while (len <= 8 && !(first & mask)) len++, mask >>= 1;
    if (len > 8) throw new WebmError('not a WebM file');
    let value = keepMarker ? first : first & (mask - 1);
    let allOnes = (first & (mask - 1)) === mask - 1;
    for (let i = 1; i < len; i++) {
      const b = bytes[pos + i];
      value = value * 256 + b;
      if (b !== 0xff) allOnes = false;
    }
    pos += len;
    return { value, unknown: !keepMarker && allOnes };
  };
  const header = () => {
    const id = vint(true).value;
    const size = vint(false);
    return { id, size: size.unknown ? -1 : size.value, start: pos };
  };
  const uint = (start, size) => { let v = 0; for (let i = 0; i < size; i++) v = v * 256 + bytes[start + i]; return v; };
  const float = (start, size) => (size === 4 ? dv.getFloat32(start) : dv.getFloat64(start));
  const str = (start, size) => new TextDecoder().decode(bytes.subarray(start, start + size)).replace(/\0+$/, '');

  if (uint(0, 4) !== 0x1a45dfa3) throw new WebmError('not a WebM file');
  let scale = 1000000, durationTicks = 0;
  const tracks = [];
  const frames = [];
  let videoTrack = null;

  const parseTrack = (end) => {
    const t = { number: 0, type: 0, codecId: '', priv: null, width: 0, height: 0, encoded: false };
    while (pos < end) {
      const e = header();
      const stop = e.start + e.size;
      if (e.id === ID.TrackNumber) t.number = uint(e.start, e.size);
      else if (e.id === ID.TrackType) t.type = uint(e.start, e.size);
      else if (e.id === ID.CodecID) t.codecId = str(e.start, e.size);
      else if (e.id === ID.CodecPrivate) t.priv = bytes.slice(e.start, stop);
      else if (e.id === ID.ContentEncodings) t.encoded = true;
      else if (e.id === ID.Video) {
        while (pos < stop) {
          const v = header();
          if (v.id === ID.PixelWidth) t.width = uint(v.start, v.size);
          else if (v.id === ID.PixelHeight) t.height = uint(v.start, v.size);
          pos = v.start + v.size;
        }
      }
      pos = stop;
    }
    tracks.push(t);
  };

  const block = (start, size, key, clusterTime) => {
    pos = start;
    const track = vint(false).value;
    if (!videoTrack || track !== videoTrack.number) return;
    const rel = dv.getInt16(pos);
    const flags = bytes[pos + 2];
    const dataStart = pos + 3;
    if (flags & 0x06) throw new WebmError('laced video frames are not supported');
    const ticks = clusterTime + rel;
    frames.push({ data: bytes.subarray(dataStart, start + size), timestampUs: Math.round(ticks * scale / 1000), key });
  };

  const parseCluster = (end) => {
    let time = 0;
    while (pos < end) {
      const save = pos;
      const e = header();
      if (end === Infinity && LEVEL1.has(e.id)) { pos = save; return; }  // the next cluster (unknown size)
      if (e.size < 0) throw new WebmError('an unknown-size element inside a cluster');
      const stop = e.start + e.size;
      if (e.id === ID.Timecode) time = uint(e.start, e.size);
      else if (e.id === ID.SimpleBlock) block(e.start, e.size, (bytes[e.start + (bytes[e.start] & 0x80 ? 3 : 4)] & 0x80) !== 0, time);
      else if (e.id === ID.BlockGroup) {
        let b = null, ref = false;
        while (pos < stop) {
          const g = header();
          if (g.id === ID.Block) b = g;
          else if (g.id === ID.ReferenceBlock) ref = true;
          pos = g.start + g.size;
        }
        if (b) block(b.start, b.size, !ref, time);
      }
      pos = stop;
      if (pos >= bytes.length) return;
    }
  };

  // EBML header, then the Segment.
  const ebml = header();
  pos = ebml.start + ebml.size;
  while (pos < bytes.length) {
    const seg = header();
    if (seg.id !== ID.Segment) { if (seg.size < 0) break; pos = seg.start + seg.size; continue; }
    const segEnd = seg.size < 0 ? bytes.length : Math.min(bytes.length, seg.start + seg.size);
    while (pos < segEnd) {
      const e = header();
      const stop = e.size < 0 ? Infinity : e.start + e.size;
      if (e.id === ID.Info) {
        while (pos < stop) {
          const i = header();
          if (i.id === ID.TimecodeScale) scale = uint(i.start, i.size);
          else if (i.id === ID.Duration) durationTicks = float(i.start, i.size);
          pos = i.start + i.size;
        }
      } else if (e.id === ID.Tracks) {
        while (pos < stop) {
          const t = header();
          if (t.id === ID.TrackEntry) parseTrack(t.start + t.size);
          pos = t.start + t.size;
        }
        videoTrack = tracks.find((t) => t.type === 1) || null;
        if (!videoTrack) throw new WebmError('no video track');
        if (videoTrack.encoded) throw new WebmError('the video track is compressed or encrypted (ContentEncodings)');
      } else if (e.id === ID.Cluster) {
        parseCluster(Math.min(stop, segEnd));
        continue;
      } else if (e.size < 0) {
        throw new WebmError('an unknown-size element');
      }
      pos = stop;
    }
    break;
  }
  if (!videoTrack) throw new WebmError('no video track');
  if (!frames.length) throw new WebmError('no video frames');
  const codec = codecString(videoTrack);
  const last = frames.reduce((m, f) => Math.max(m, f.timestampUs), 0);
  return {
    codec: codec.codec, description: codec.description, codecId: videoTrack.codecId,
    width: videoTrack.width, height: videoTrack.height,
    durationUs: durationTicks ? Math.round(durationTicks * scale / 1000) : last,
    frames,
  };
}

const hex2 = (n) => n.toString(16).padStart(2, '0');

function codecString(t) {
  switch (t.codecId) {
    case 'V_VP8': return { codec: 'vp8' };
    case 'V_VP9': return { codec: 'vp09.00.10.08' };  // profile 0, 8 bit: VideoDecoder reads the real one from the frames
    case 'V_AV1': return { codec: 'av01.0.08M.08', description: t.priv || undefined };
    case 'V_MPEG4/ISO/AVC':
      if (!t.priv || t.priv.length < 4) throw new WebmError('H.264 track without its configuration');
      return { codec: 'avc1.' + hex2(t.priv[1]) + hex2(t.priv[2]) + hex2(t.priv[3]), description: t.priv };
    default: throw new WebmError('video codec ' + t.codecId + ' is not supported');
  }
}
