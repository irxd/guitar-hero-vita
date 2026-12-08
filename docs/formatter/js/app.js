// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The song formatter page: pick or drop Clone Hero song folders, convert
// their background videos for the PS Vita port, save a zip or a folder.
import { findSongs, inspectPackages, keptFiles, droppedFiles, pickedFiles, OUT_VIDEO } from './songs.js';
import { sngFile, sngIni } from './sng.js';
import { convertVideo, webCodecsAvailable, OUT } from './video.js';
import { ZipWriter } from './zip.js';

const $ = (s) => document.querySelector(s);
const canPickFolder = 'showDirectoryPicker' in window;
const state = { songs: [], busy: false, done: false, abort: null };
const mb = (n) => (n < 10485760 ? (n / 1048576).toFixed(1) : Math.round(n / 1048576)) + ' MB';
const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
const mmss = (s) => Math.floor(s / 60) + ':' + String(Math.floor(s % 60)).padStart(2, '0');

function init() {
  $('#pick-row').addEventListener('click', () => $('#dir').click());
  $('#dir').addEventListener('change', async (e) => { const files = pickedFiles(e.target.files); e.target.value = ''; await setFiles(files); });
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
  if (!canPickFolder) { $('#zip').checked = true; $('#zip').disabled = true; }
  if (!webCodecsAvailable()) showError('This browser cannot convert video (no WebCodecs). Use Chrome or Edge on a PC.');
  render();
}

async function setFiles(files) {
  hideError();
  state.done = false;
  state.songs = findSongs(files);
  await inspectPackages(state.songs);
  for (const s of state.songs) s.status = s.skip ? 'skip' : s.video ? 'todo' : 'copy';
  if (!state.songs.length) showError('No songs found: a song folder holds a song.ini, a notes.chart or notes.mid and its audio; or drop .sng packages.');
  render();
}

function render() {
  const songs = state.songs.filter((s) => !s.skip);
  const videos = songs.filter((s) => s.video);
  $('#pick-note').textContent = songs.length
    ? `${songs.length} song${songs.length > 1 ? 's' : ''}, ${videos.length} with a background video`
    : 'A song folder, or a folder of song folders and .sng files';
  $('#pick-row').classList.toggle('ok', songs.length > 0);
  const list = $('#list');
  list.hidden = !state.songs.length;
  list.innerHTML = state.songs.slice(0, 200).map((s) => {
    const what = s.skip ? 'skipped' : s.video ? statusText(s) : s.sng ? 'package, copied' : 'no video, copied';
    const issues = s.issues.length ? `<small class="warn">${esc(s.issues.join('; '))}</small>` : '';
    return `<div class="item ${s.status}"><span class="label">${esc(s.dir || s.name)}${issues}</span><span class="meta">${esc(what)}</span></div>`;
  }).join('') + (state.songs.length > 200 ? `<div class="item"><span class="label">… and ${state.songs.length - 200} more</span></div>` : '');
  $('#zip-note').textContent = $('#zip').checked ? 'songs.zip, to unzip on the PC' : 'Off: saved straight into a folder you pick';
  const go = $('#go');
  go.disabled = !state.busy && (!songs.length || !webCodecsAvailable());
  go.querySelector('span').textContent = state.busy ? 'Stop' : 'Format';
  if (!state.busy) {
    $('#status').textContent = state.done ? 'Done' : songs.length ? 'Ready' : 'Choose your songs';
    $('#status-sub').textContent = state.done ? 'See below for where they go'
      : songs.length ? `${videos.length} video${videos.length === 1 ? '' : 's'} to convert, about as many minutes as the songs at most`
      : 'Drop folders here, or choose a folder';
  }
  $('#done').hidden = !state.done;
}

function statusText(s) {
  if (s.status === 'todo') return mb(s.video.file.size) + ' video';
  if (s.status === 'busy') return Math.round((s.progress || 0) * 100) + '%';
  if (s.status === 'ok') return `${s.out.width}x${s.out.height}, ${mb(s.out.blob.size)}`;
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
  const total = songs.reduce((n, s) => n + (s.video ? s.video.file.size : 0) + 1, 0);
  let doneBytes = 0;
  const bar = $('#bar');
  bar.hidden = false;
  const setBar = (f) => { bar.firstElementChild.style.width = Math.round(Math.min(1, f) * 100) + '%'; };
  try {
    for (const [n, song] of songs.entries()) {
      $('#status').textContent = `Song ${n + 1} of ${songs.length}`;
      $('#status-sub').textContent = song.name;
      const weight = (song.video ? song.video.file.size : 0) + 1;
      // A package with a video is unpacked into a folder (the Vita plays
      // video_vita.mp4 from folders only); one without is copied as it is.
      let files;
      let dir = 'songs/' + (song.dir || song.name);
      if (song.sng && !song.video) {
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
      if (song.video) {
        song.status = 'busy';
        const t0 = performance.now();
        try {
          const source = song.sng ? await sngFile(song.sng, song.pkg, song.video) : song.video.file;
          song.out = await convertVideo(source, {
            signal: state.abort.signal,
            onProgress: (f) => {
              song.progress = f;
              setBar((doneBytes + weight * f) / total);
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
      for (const f of files || []) {
        if (zip) await zip.add(dir + '/' + f.name, f.blob);
        else await writeFile(root, dir + '/' + f.name, f.blob);
      }
      song.out = song.out ? { width: song.out.width, height: song.out.height, blob: { size: song.out.blob.size } } : null;
      doneBytes += weight;
      setBar(doneBytes / total);
      renderItem(song);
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
