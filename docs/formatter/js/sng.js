// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Reads .sng song packages (https://github.com/mdsitton/SngFileFormat,
// version 1, little-endian): "SNGPKG", uint32 version, 16-byte XOR mask;
// metadata (uint64 length, uint64 count, int32-length key / value strings:
// song.ini's [song] keys); file index (uint64 length, uint64 count, per file
// a byte-length name, uint64 size, uint64 offset from the package start);
// then the files, byte i of each stored XOR mask[i % 16] XOR (i & 0xFF).
// As the port's reader, vita/src/song_files.cpp.

const text = new TextDecoder();

/** The package's metadata and file index: { meta: [[k, v]], files: [{ name, size, offset }], mask }. */
export async function readSng(file) {
  const head = new DataView(await file.slice(0, 34).arrayBuffer());
  const magic = String.fromCharCode(...new Uint8Array(head.buffer, 0, 6));
  if (head.byteLength < 34 || magic !== 'SNGPKG') throw new Error('not a .sng package');
  const mask = new Uint8Array(head.buffer.slice(10, 26));
  const metaLen = Number(head.getBigUint64(26, true));
  if (metaLen > 4 << 20) throw new Error('.sng metadata too large');
  const rest = new DataView(await file.slice(34, 34 + metaLen + 8).arrayBuffer());
  let at = 0;
  const str = (dv, n) => { const s = text.decode(new Uint8Array(dv.buffer, dv.byteOffset + at, n)); at += n; return s; };
  const metaCount = Number(rest.getBigUint64(0, true));
  at = 8;
  const meta = [];
  for (let k = 0; k < metaCount; k++) {
    const key = str(rest, rest.getInt32((at += 4) - 4, true));
    const value = str(rest, rest.getInt32((at += 4) - 4, true));
    meta.push([key, value]);
  }
  const indexLen = Number(rest.getBigUint64(metaLen, true));
  if (indexLen > 4 << 20) throw new Error('.sng file index too large');
  const idx = new DataView(await file.slice(34 + metaLen + 8, 34 + metaLen + 8 + indexLen).arrayBuffer());
  const count = Number(idx.getBigUint64(0, true));
  at = 8;
  const files = [];
  for (let k = 0; k < count; k++) {
    const name = str(idx, idx.getUint8(at++));
    const size = Number(idx.getBigUint64(at, true));
    const offset = Number(idx.getBigUint64(at + 8, true));
    at += 16;
    if (offset + size <= file.size) files.push({ name, size, offset });
  }
  return { meta, files, mask };
}

/** One file of the package, unmasked, as a File. */
export async function sngFile(file, sng, entry) {
  const bytes = new Uint8Array(await file.slice(entry.offset, entry.offset + entry.size).arrayBuffer());
  const m = sng.mask;
  for (let i = 0; i < bytes.length; i++) bytes[i] ^= m[i & 15] ^ (i & 0xff);
  return new File([bytes], entry.name);
}

/** The package's metadata as a song.ini. */
export function sngIni(sng) {
  return new File(['[song]\n' + sng.meta.map(([k, v]) => `${k} = ${v}`).join('\n') + '\n'], 'song.ini');
}
