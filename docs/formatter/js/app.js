// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The song formatter page: pick or drop Clone Hero song folders, convert
// their background videos for the PS Vita port (and, when asked to, mix their
// audio tracks), save a zip or a folder.
import { findSongs, inspectPackages, keptFiles, droppedFiles, pickedFiles, OUT_VIDEO } from './songs.js';
import { sngFile, sngIni } from './sng.js';
import { mixStems, playedStems, isStem, audioEncodeAvailable, MIX_FROM } from './audio.js';
import { convertVideo, webCodecsAvailable, OUT } from './video.js';
import { ZipWriter } from './zip.js';

const $ = (s) => document.querySelector(s);
const canPickFolder = 'showDirectoryPicker' in window;
const state = { songs: [], background: null, busy: false, done: false, abort: null };
const mb = (n) => (n < 10485760 ? (n / 1048576).toFixed(1) : Math.round(n / 1048576)) + ' MB';
const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
const sum = (list, f) => list.reduce((n, x) => n + f(x), 0);
const willMix = (s) => $('#mix').checked && s.tracks >= MIX_FROM;
const mmss = (s) => Math.floor(s / 60) + ':' + String(Math.floor(s % 60)).padStart(2, '0');

function init() {
  $('#pick-row').addEventListener('click', () => $('#dir').click());
  $('#dir').addEventListener('change', async (e) => { const files = pickedFiles(e.target.files); e.target.value = ''; await setFiles(files); });
  $('#bg-row').addEventListener('click', () => $('#bg').click());
  $('#bg').addEventListener('change', (e) => {
    state.background = e.target.files[0] || null;
    state.done = false;
    e.target.value = '';
    render();
  });
  const drop = $('#drop');
  drop.addEventListener('dragover', (e) => { e.preventDefault(); drop.classList.add('over'); });
  drop.addEventListener('dragleave', (e) => { if (!drop.contains(e.relatedTarget)) drop.classList.remove('over'); });
  drop.addEventListener('drop', async (e) => {
    e.preventDefault();
    drop.classList.remove('over');
    if (!state.busy) setFiles(await droppedFiles(e.dataTransfer));
  });
  $('#go').addEventListener('click', () => (state.busy ? state.abort?.abort() : run()));
  $('#zip').addEventListener('change', render);
  $('#mix').addEventListener('change', render);
  if (!audioEncodeAvailable()) { $('#mix').checked = false; $('#mix').disabled = true; }
  if (!canPickFolder) { $('#zip').checked = true; $('#zip').disabled = true; }
  if (!webCodecsAvailable()) showError('This browser cannot convert video (no WebCodecs). Use Chrome or Edge on a PC.');
  render();
}

async function setFiles(files) {
  hideError();
  state.done = false;
  state.songs = findSongs(files);
  await inspectPackages(state.songs);
  for (const s of state.songs) {
    s.status = s.skip ? 'skip' : s.video ? 'todo' : 'copy';
    s.tracks = playedStems((s.pkg ? s.pkg.files : s.files).map((f) => f.name)).length;
    s.audioBytes = s.pkg ? sum(s.pkg.files.filter((f) => isStem(f.name)), (f) => f.size) : sum(s.files.filter((f) => isStem(f.name)), (f) => f.file.size);
  }
  if (!state.songs.length) showError('No songs found: a song folder holds a song.ini, a notes.chart or notes.mid and its audio; or drop .sng packages.');
  render();
}

function render() {
  const songs = state.songs.filter((s) => !s.skip);
  const videos = songs.filter((s) => s.video);
  const mixes = songs.filter(willMix);
  $('#pick-note').textContent = songs.length
    ? `${songs.length} song${songs.length > 1 ? 's' : ''}, ${videos.length} with a background video`
    : 'A song folder, or a folder of song folders and .sng files';
  $('#pick-row').classList.toggle('ok', songs.length > 0);
  const list = $('#list');
  list.hidden = !state.songs.length;
  list.innerHTML = state.songs.slice(0, 200).map((s) => {
    const what = s.skip ? 'skipped' : s.video || willMix(s) || s.mixed ? statusText(s) : s.sng ? 'package, copied' : 'no video, copied';
    const issues = s.issues.length ? `<small class="warn">${esc(s.issues.join('; '))}</small>` : '';
    return `<div class="item ${s.status}"><span class="label">${esc(s.dir || s.name)}${issues}</span><span class="meta">${esc(what)}</span></div>`;
  }).join('') + (state.songs.length > 200 ? `<div class="item"><span class="label">… and ${state.songs.length - 200} more</span></div>` : '');
  $('#zip-note').textContent = $('#zip').checked ? 'songs.zip, to unzip on the PC' : 'Off: saved straight into a folder you pick';
  $('#bg-note').textContent = state.background ? state.background.name : 'Optional. Plays in songs that have no video of their own';
  $('#bg-row').classList.toggle('ok', !!state.background);
  $('#bg-row').disabled = state.busy;
  const many = songs.filter((s) => s.tracks >= MIX_FROM).length;
  $('#mix-note').textContent = !audioEncodeAvailable() ? 'This browser cannot: use Chrome or Edge'
    : !$('#mix').checked ? 'Optional. Off: every audio track kept as it is'
    : `Songs with ${MIX_FROM} or more tracks become two, guitar and the rest` + (songs.length ? ` (${many} song${many === 1 ? '' : 's'})` : '');
  $('#mix').disabled = state.busy || !audioEncodeAvailable();
  const go = $('#go');
  go.disabled = !state.busy && ((!songs.length && !state.background) || !webCodecsAvailable());
  go.querySelector('span').textContent = state.busy ? 'Stop' : 'Format';
  if (!state.busy) {
    $('#status').textContent = state.done ? 'Done' : songs.length || state.background ? 'Ready' : 'Choose your songs';
    $('#status-sub').textContent = state.done ? 'See below for where they go'
      : songs.length ? `${videos.length} video${videos.length === 1 ? '' : 's'} to convert, about as many minutes as the songs at most`
        + (mixes.length ? `; ${mixes.length} song${mixes.length === 1 ? '' : 's'} to mix` : '')
      : state.background ? '1 background video to convert' : 'Drop folders here, or choose a folder';
  }
  $('#done').hidden = !state.done;
}

function statusText(s) {
  if (s.status === 'todo' || s.status === 'copy') return [s.video && mb(s.video.file.size) + ' video', willMix(s) && `${s.tracks} audio tracks to mix`].filter(Boolean).join(', ');
  if (s.status === 'busy') return Math.round((s.progress || 0) * 100) + '%';
  if (s.status === 'ok') return [s.out && `${s.out.width}x${s.out.height}, ${mb(s.out.blob.size)}`, s.mixed && 'audio mixed'].filter(Boolean).join(', ');
  if (s.status === 'error') return 'failed';
  return '';
}

async function run() {
  hideError();
  const toZip = $('#zip').checked;
  let root = null;
  if (!toZip) {
    try { root = await window.showDirectoryPicker({ id: 'ghvita-songs', mode: 'readwrite' }); } catch { return; }
  }
  state.busy = true;
  state.done = false;
  state.abort = new AbortController();
  const zip = toZip ? new ZipWriter() : null;
  const songs = state.songs.filter((s) => !s.skip);
  const weightOf = (s) => (s.video ? s.video.file.size : 0) + (willMix(s) ? s.audioBytes : 0) + 1;
  const bg = state.background;
  const total = sum(songs, weightOf) + (bg ? bg.size : 0);
  let doneBytes = 0;
  const bar = $('#bar');
  bar.hidden = false;
  const setBar = (f) => { bar.firstElementChild.style.width = Math.round(Math.min(1, f) * 100) + '%'; };
  try {
    for (const [n, song] of songs.entries()) {
      $('#status').textContent = `Song ${n + 1} of ${songs.length}`;
      $('#status-sub').textContent = song.name;
      const weight = weightOf(song);
      const mixing = willMix(song);
      song.mixed = false;
      // A package with a video or tracks to mix is unpacked into a folder (the
      // Vita plays video_vita.mp4 from folders only); any other is copied as it is.
      let files;
      let dir = 'songs/' + (song.dir || song.name);
      if (song.sng && !song.video && !mixing) {
        files = null;
        const path = 'songs/' + song.dir;
        if (zip) await zip.add(path, song.sng);
        else await writeFile(root, path, song.sng);
      } else if (song.sng) {
        dir = 'songs/' + song.dir.replace(/\.sng$/i, '');
        files = [{ name: 'song.ini', blob: sngIni(song.pkg) }];
        for (const e of song.pkg.files) {
          if (e === song.video || e.name.toLowerCase() === OUT_VIDEO || e.name.includes('/')) continue;
          files.push({ name: e.name, blob: await sngFile(song.sng, song.pkg, e) });
        }
      } else {
        files = keptFiles(song).map((f) => ({ name: f.name, blob: f.file }));
      }
      if (mixing) {
        song.status = 'busy';
        try {
          const mixed = await mixStems(files, {
            signal: state.abort.signal,
            onProgress: (f) => {
              song.progress = f;
              setBar((doneBytes + song.audioBytes * f) / total);
              $('#status-sub').textContent = `${song.name}: audio ${Math.round(f * 100)}%`;
              renderItem(song);
            },
          });
          if (mixed) files = mixed, song.mixed = true;
          song.status = 'ok';
        } catch (e) {
          if (e.name === 'AbortError') throw e;
          song.status = 'error';
          song.issues.push('audio: ' + e.message + ' (its tracks are kept as they are)');
        }
      }
      if (song.video) {
        song.status = 'busy';
        const t0 = performance.now();
        try {
          const source = song.sng ? await sngFile(song.sng, song.pkg, song.video) : song.video.file;
          song.out = await convertVideo(source, {
            signal: state.abort.signal,
            onProgress: (f) => {
              song.progress = f;
              setBar((doneBytes + weight - song.video.file.size * (1 - f)) / total);
              const el = performance.now() - t0;
              $('#status-sub').textContent = `${song.name}: video ${Math.round(f * 100)}%` + (f > 0.05 ? `, ${mmss((el / f - el) / 1000)} left` : '');
              renderItem(song);
            },
          });
          song.status = 'ok';
        } catch (e) {
          if (e.name === 'AbortError') throw e;
          song.status = 'error';
          song.issues.push('video: ' + e.message + ' (the song is copied without it)');
        }
      }
      if (files && song.out) files.push({ name: OUT_VIDEO, blob: song.out.blob });
      if (files && root) await checkTarget(root, dir, files);
      for (const f of files || []) {
        if (zip) await zip.add(dir + '/' + f.name, f.blob);
        else await writeFile(root, dir + '/' + f.name, f.blob);
      }
      song.out = song.out ? { width: song.out.width, height: song.out.height, blob: { size: song.out.blob.size } } : null;
      doneBytes += weight;
      setBar(doneBytes / total);
      renderItem(song);
    }
    if (bg) {
      $('#status').textContent = 'Background video';
      const { blob } = await convertVideo(bg, {
        signal: state.abort.signal,
        onProgress: (f) => {
          setBar((doneBytes + bg.size * f) / total);
          $('#status-sub').textContent = `${bg.name}: ${Math.round(f * 100)}%`;
        },
      });
      const path = 'backgrounds/' + bg.name.replace(/\.[^.]*$/, '') + '.mp4';
      if (zip) await zip.add(path, blob);
      else await writeFile(root, path, blob);
    }
    if (zip) save(zip.blob(), 'songs.zip');
    state.done = true;
  } catch (e) {
    if (e.name !== 'AbortError') showError(e.message || String(e));
    for (const s of songs) if (s.status === 'busy') s.status = 'todo';
  } finally {
    state.busy = false;
    bar.hidden = true;
    render();
  }
}

function renderItem() { render(); }

// A folder written into may hold the song's other audio tracks already (kept
// apart before and mixed now, or the other way round): the Vita would play both.
async function checkTarget(root, path, files) {
  let dir = root;
  try { for (const p of path.split('/')) dir = await dir.getDirectoryHandle(p); } catch { return; }  // not there yet
  const ours = new Set(files.map((f) => f.name.toLowerCase()));
  for await (const [name, h] of dir.entries())
    if (h.kind === 'file' && isStem(name) && !ours.has(name.toLowerCase()))
      throw new Error(`"${path}" in that folder already has other audio (${name}). Choose an empty folder.`);
}

async function writeFile(root, path, blob) {
  const parts = path.split('/');
  let dir = root;
  for (const p of parts.slice(0, -1)) dir = await dir.getDirectoryHandle(p, { create: true });
  const fh = await dir.getFileHandle(parts.at(-1), { create: true });
  const w = await fh.createWritable();
  await w.write(blob);
  await w.close();
}

function save(blob, name) {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = name;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 60000);
}

function showError(msg) { $('#error').textContent = msg; $('#error-card').hidden = false; }
function hideError() { $('#error-card').hidden = true; }

$('#out-spec').textContent = `H.264, up to ${OUT.maxW}x${OUT.maxH}, ${OUT.fps} fps, no sound`;
init();
