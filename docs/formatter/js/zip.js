// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// A "stored" (uncompressed: songs are already compressed) zip writer. Entries
// are kept as Blobs, so the browser can hold large files on disk. No zip64:
// each file and the whole zip stay under 4 GB.

const TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();

async function crcOf(blob) {
  let c = 0xffffffff;
  const step = 8 << 20;
  for (let o = 0; o < blob.size; o += step) {
    const b = new Uint8Array(await blob.slice(o, o + step).arrayBuffer());
    for (let i = 0; i < b.length; i++) c = TABLE[(c ^ b[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function dosTime(d = new Date()) {
  return [(d.getHours() << 11) | (d.getMinutes() << 5) | (d.getSeconds() >> 1),
    ((d.getFullYear() - 1980) << 9) | ((d.getMonth() + 1) << 5) | d.getDate()];
}

export class ZipWriter {
  constructor() { this.parts = []; this.central = []; this.offset = 0; this.count = 0; }

  /** path: 'songs/Band - Song/song.ini'; blob: the file. */
  async add(path, blob) {
    const name = new TextEncoder().encode(path);
    const crc = await crcOf(blob);
    const [time, date] = dosTime();
    if (blob.size >= 0xffffffff || this.offset + blob.size + 30 + name.length >= 0xffffffff)
      throw new Error('the zip would be over 4 GB: turn off "Download as zip" to save into a folder');
    const local = new DataView(new ArrayBuffer(30));
    local.setUint32(0, 0x04034b50, true);
    local.setUint16(4, 20, true);
    local.setUint16(6, 0x0800, true);  // UTF-8 names
    local.setUint16(8, 0, true);       // stored
    local.setUint16(10, time, true);
    local.setUint16(12, date, true);
    local.setUint32(14, crc, true);
    local.setUint32(18, blob.size, true);
    local.setUint32(22, blob.size, true);
    local.setUint16(26, name.length, true);
    const cen = new DataView(new ArrayBuffer(46));
    cen.setUint32(0, 0x02014b50, true);
    cen.setUint16(4, 20, true);
    cen.setUint16(6, 20, true);
    cen.setUint16(8, 0x0800, true);
    cen.setUint16(12, time, true);
    cen.setUint16(14, date, true);
    cen.setUint32(16, crc, true);
    cen.setUint32(20, blob.size, true);
    cen.setUint32(24, blob.size, true);
    cen.setUint16(28, name.length, true);
    cen.setUint32(42, this.offset, true);
    this.parts.push(local.buffer, name, blob);
    this.central.push(cen.buffer, name);
    this.offset += 30 + name.length + blob.size;
    this.count++;
  }

  blob() {
    const size = this.central.reduce((n, p) => n + p.byteLength, 0);
    const end = new DataView(new ArrayBuffer(22));
    end.setUint32(0, 0x06054b50, true);
    end.setUint16(8, this.count, true);
    end.setUint16(10, this.count, true);
    end.setUint32(12, size, true);
    end.setUint32(16, this.offset, true);
    return new Blob([...this.parts, ...this.central, end.buffer], { type: 'application/zip' });
  }
}
