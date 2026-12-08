// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// A Clone Hero background video to the PS Vita port's video_vita.mp4:
// H.264 Constrained Baseline (no B frames), fitted in 640 x 360, 30 fps,
// about 1 Mbit/s, no sound (the song's own audio plays). Decoded and encoded
// with WebCodecs (the browser's hardware where it has it). A .webm file is
// read directly (fast); any other video the browser plays goes through a
// hidden <video> element in real time.
import { readWebm } from './webm.js';
import { muxMp4 } from './mp4.js';

export const OUT = { maxW: 640, maxH: 360, fps: 30, bitrate: 1_000_000, keyEvery: 60 };
const ENCODER_CODECS = ['avc1.42e01f', 'avc1.42001f'];  // Constrained Baseline / Baseline, level 3.1

export class VideoError extends Error {}

export function webCodecsAvailable() {
  return typeof VideoEncoder !== 'undefined' && typeof VideoDecoder !== 'undefined' && typeof OffscreenCanvas !== 'undefined';
}

function fitSize(w, h) {
  const aspect = w && h ? w / h : 16 / 9;
  let W = OUT.maxW, H = Math.round(OUT.maxW / aspect);
  if (H > OUT.maxH) H = OUT.maxH, W = Math.round(OUT.maxH * aspect);
  return { W: Math.max(64, W & ~1), H: Math.max(64, H & ~1) };
}

// The encoder side: frames in, MP4 out.
async function makeEncoder(W, H) {
  let config = null;
  for (const codec of ENCODER_CODECS) {
    const c = { codec, width: W, height: H, bitrate: OUT.bitrate, framerate: OUT.fps, avc: { format: 'avc' }, latencyMode: 'quality' };
    try { if ((await VideoEncoder.isConfigSupported(c)).supported) { config = c; break; } } catch { /* next */ }
  }
  if (!config) throw new VideoError('this browser cannot encode H.264 video: use Chrome or Edge');
  const samples = [];
  let avcC = null, error = null;
  const encoder = new VideoEncoder({
    output: (chunk, meta) => {
      if (meta?.decoderConfig?.description && !avcC) avcC = new Uint8Array(meta.decoderConfig.description);
      const data = new Uint8Array(chunk.byteLength);
      chunk.copyTo(data);
      samples.push({ data, key: chunk.type === 'key' });
    },
    error: (e) => { error = e; },
  });
  encoder.configure(config);
  const canvas = new OffscreenCanvas(W, H);
  const ctx = canvas.getContext('2d', { alpha: false });
  let count = 0;
  return {
    get error() { return error; },
    get queue() { return encoder.encodeQueueSize; },
    count: () => count,
    // Draws `source` (a VideoFrame or <video>) as output frame number `count`.
    async add(source) {
      ctx.drawImage(source, 0, 0, W, H);
      const frame = new VideoFrame(canvas, { timestamp: Math.round((count * 1e6) / OUT.fps), duration: Math.round(1e6 / OUT.fps) });
      encoder.encode(frame, { keyFrame: count % OUT.keyEvery === 0 });
      frame.close();
      count++;
      while (encoder.encodeQueueSize > 6 && !error) await new Promise((r) => setTimeout(r, 1));
      if (error) throw new VideoError('encoder: ' + error.message);
    },
    async finish() {
      await encoder.flush();
      encoder.close();
      if (error) throw new VideoError('encoder: ' + error.message);
      if (!avcC) throw new VideoError('the encoder gave no H.264 configuration');
      if (!samples.length) throw new VideoError('no frames were encoded');
      if (!samples[0].key) throw new VideoError('the first encoded frame is not a key frame');
      return muxMp4({ width: W, height: H, fps: OUT.fps, samples, avcC });
    },
  };
}

/**
 * file: the song's video (a File); onProgress(fraction); signal: an AbortSignal.
 * Returns { blob, width, height, seconds, path: 'webm' | 'element' }.
 */
export async function convertVideo(file, { onProgress = () => {}, signal } = {}) {
  if (!webCodecsAvailable()) throw new VideoError('this browser has no WebCodecs: use Chrome or Edge');
  if (/\.(webm|mkv)$/i.test(file.name)) {
    let info = null;
    try { info = readWebm(new Uint8Array(await file.arrayBuffer())); } catch (e) {
      if (!/\.mkv$/i.test(file.name)) console.warn('webm reader:', e.message, '- trying the <video> element');
    }
    if (info && (await VideoDecoder.isConfigSupported({ codec: info.codec, description: info.description })).supported)
      return convertDemuxed(info, onProgress, signal);
  }
  return convertWithElement(file, onProgress, signal);
}

async function convertDemuxed(info, onProgress, signal) {
  const { W, H } = fitSize(info.width, info.height);
  const enc = await makeEncoder(W, H);
  const step = 1e6 / OUT.fps;
  let held = null;   // the newest decoded frame, shown until the next one's time
  let decodeError = null;
  const pending = [];  // decoded frames waiting for the encoder (presentation order)
  const decoder = new VideoDecoder({
    output: (f) => pending.push(f),
    error: (e) => { decodeError = e; },
  });
  decoder.configure({ codec: info.codec, description: info.description, codedWidth: info.width, codedHeight: info.height });
  const first = info.frames.reduce((m, f) => Math.min(m, f.timestampUs), Infinity);
  const endUs = Math.max(info.durationUs, 0) - first;
  // Output frame k shows the newest frame whose time is at or before k / fps.
  const drain = async (final) => {
    while (pending.length) {
      const f = pending.shift();
      const t = f.timestamp - first;
      if (held) {
        while (enc.count() * step < t) await enc.add(held);
        held.close();
      }
      held = f;
    }
    if (final && held) {
      const last = Math.max(endUs, held.timestamp - first + (held.duration || step));
      while (enc.count() * step < last) await enc.add(held);
      held.close();
      held = null;
    }
  };
  try {
    let i = 0;
    for (const fr of info.frames) {
      if (signal?.aborted) throw new DOMException('stopped', 'AbortError');
      if (decodeError) throw new VideoError('decoder: ' + decodeError.message);
      decoder.decode(new EncodedVideoChunk({ type: fr.key ? 'key' : 'delta', timestamp: fr.timestampUs, data: fr.data }));
      while (decoder.decodeQueueSize > 8) await new Promise((r) => setTimeout(r, 1));
      await drain(false);
      if (++i % 30 === 0) onProgress(i / info.frames.length);
    }
    await decoder.flush();
    if (decodeError) throw new VideoError('decoder: ' + decodeError.message);
    await drain(true);
    decoder.close();
    const blob = await enc.finish();
    onProgress(1);
    return { blob, width: W, height: H, seconds: enc.count() / OUT.fps, path: 'webm' };
  } catch (e) {
    for (const f of pending) f.close();
    held?.close();
    if (decoder.state !== 'closed') decoder.close();
    throw e;
  }
}

// Any video the browser plays: played muted in real time, one frame taken per output frame.
async function convertWithElement(file, onProgress, signal) {
  const url = URL.createObjectURL(file);
  const video = document.createElement('video');
  video.muted = true;
  video.playsInline = true;
  video.preload = 'auto';
  video.src = url;
  try {
    await new Promise((ok, no) => {
      video.onloadeddata = ok;
      video.onerror = () => no(new VideoError('this browser cannot play ' + file.name));
    });
    const { W, H } = fitSize(video.videoWidth, video.videoHeight);
    const enc = await makeEncoder(W, H);
    const duration = video.duration;
    await new Promise((ok, no) => {
      let busy = false, done = false;
      const tick = async () => {
        if (busy || done) return;  // one at a time: rVFC and 'ended' can both call
        busy = true;
        try {
          if (signal?.aborted) throw new DOMException('stopped', 'AbortError');
          // Every output frame due by the element's current time shows its picture.
          while (enc.count() / OUT.fps <= video.currentTime) await enc.add(video);
          onProgress(Math.min(0.999, video.currentTime / duration));
          if (video.ended) { done = true; ok(); } else video.requestVideoFrameCallback(tick);
        } catch (e) { done = true; no(e); } finally {
          busy = false;
          if (!done && video.ended) setTimeout(tick);  // 'ended' came while busy: no frame callback follows
        }
      };
      video.onended = () => tick();
      video.requestVideoFrameCallback(tick);
      video.play().catch(no);
    });
    while (enc.count() / OUT.fps < duration) await enc.add(video);
    const blob = await enc.finish();
    onProgress(1);
    return { blob, width: W, height: H, seconds: enc.count() / OUT.fps, path: 'element' };
  } finally {
    video.pause();
    video.removeAttribute('src');
    video.load();
    URL.revokeObjectURL(url);
  }
}
