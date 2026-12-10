// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Opus packets into an Ogg Opus file (RFC 3533 pages, RFC 7845 headers).

export const PACKET = 960;  // samples a packet: 20 ms at 48 kHz

const CRC = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let r = i << 24;
  for (let k = 0; k < 8; k++) r = r & 0x80000000 ? (r << 1) ^ 0x04c11db7 : r << 1;
  CRC[i] = r >>> 0;
}

function page(packets, granule, flags, serial, seq) {
  const lacing = [];
  for (const p of packets) {
    let n = p.length;
    for (; n >= 255; n -= 255) lacing.push(255);
    lacing.push(n);
  }
  if (lacing.length > 255) throw new Error('Ogg page too large');
  const head = 27 + lacing.length;
  const out = new Uint8Array(head + packets.reduce((n, p) => n + p.length, 0));
  const dv = new DataView(out.buffer);
  out.set([0x4f, 0x67, 0x67, 0x53]);  // OggS
  out[5] = flags;                     // 2: first page, 4: last
  dv.setBigInt64(6, BigInt(granule), true);
  dv.setUint32(14, serial, true);
  dv.setUint32(18, seq, true);
  out[26] = lacing.length;
  out.set(lacing, 27);
  let at = head;
  for (const p of packets) out.set(p, at), at += p.length;
  let crc = 0;
  for (let i = 0; i < out.length; i++) crc = ((crc << 8) ^ CRC[((crc >>> 24) ^ out[i]) & 255]) >>> 0;
  dv.setUint32(22, crc, true);
  return out;
}

/** packets: 20 ms Opus packets (Uint8Array); head: the OpusHead bytes; samples: the sound's length at 48 kHz. */
export function muxOggOpus(packets, head, samples) {
  const preSkip = head[10] | (head[11] << 8);
  const used = packets.slice(0, Math.ceil((preSkip + samples) / PACKET));
  const vendor = new TextEncoder().encode('gh-vita song formatter');
  const tags = new Uint8Array(8 + 4 + vendor.length + 4);
  tags.set(new TextEncoder().encode('OpusTags'));
  new DataView(tags.buffer).setUint32(8, vendor.length, true);
  tags.set(vendor, 12);
  const serial = 0x67687669;
  const pages = [page([head], 0, 2, serial, 0), page([tags], 0, 0, serial, 1)];
  const PER_PAGE = 50;  // a second
  for (let i = 0; i < used.length;) {
    // A packet of up to 1275 bytes takes up to 6 lacing values, 255 a page.
    let n = 0, lace = 0;
    while (i + n < used.length && n < PER_PAGE) {
      const l = Math.floor(used[i + n].length / 255) + 1;
      if (lace + l > 255) break;
      lace += l, n++;
    }
    const last = i + n === used.length;
    pages.push(page(used.slice(i, i + n), last ? preSkip + samples : (i + n) * PACKET, last ? 4 : 0, serial, pages.length));
    i += n;
  }
  return new Blob(pages, { type: 'audio/ogg' });
}
