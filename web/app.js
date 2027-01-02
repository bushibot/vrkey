'use strict';

/* ---------- tiny helpers ---------- */
const $ = id => document.getElementById(id);
const VID = /\.(mp4|mkv|webm|m4v|mov)$/i;
const showErr = m => { const e = $('err'); e.textContent = m; e.classList.add('on'); };
const clearErr = () => $('err').classList.remove('on');

/* ---------- capability probe ---------- */
const REPORT = {};
async function probe() {
  const rows = [];
  const add = (k, v, cls) => {
    rows.push(`<tr><td>${k}</td><td class="${cls || ''}">${v}</td></tr>`);
    REPORT[k.replace(/[^a-z0-9]+/gi, '_').toLowerCase()] = String(v);
  };

  const secure = window.isSecureContext;
  $('ctx').textContent = secure ? 'secure context' : 'INSECURE — WebXR blocked';
  $('ctx').className = 'pill ' + (secure ? 'ok' : 'bad');
  add('Secure context', secure ? 'yes' : 'NO — plain HTTP',
      secure ? 'ok' : 'bad');

  // WebXR
  let xrAR = false;
  if (!navigator.xr) {
    add('navigator.xr', secure ? 'absent' : 'absent (needs HTTPS)', 'bad');
  } else {
    try {
      xrAR = await navigator.xr.isSessionSupported('immersive-ar');
      const vr = await navigator.xr.isSessionSupported('immersive-vr');
      add('immersive-ar', xrAR ? 'supported' : 'NOT supported', xrAR ? 'ok' : 'bad');
      add('immersive-vr', vr ? 'supported' : 'not supported', vr ? 'ok' : 'warn');
    } catch (e) { add('navigator.xr', 'query failed: ' + e.message, 'bad'); }
  }
  window.__xrAR = xrAR;

  // codecs
  const v = document.createElement('video');
  const can = t => { const r = v.canPlayType(t); return r === '' ? 'no' : r; };
  const hevc = can('video/mp4; codecs="hvc1.1.6.L153.B0"');
  const hev1 = can('video/mp4; codecs="hev1.1.6.L153.B0"');
  const h264 = can('video/mp4; codecs="avc1.640033"');
  const av1  = can('video/mp4; codecs="av01.0.09M.08"');
  const hevcOK = hevc !== 'no' || hev1 !== 'no';
  add('HEVC / H.265', hevcOK ? `${hevc} / ${hev1}` : 'NO — cannot decode H.265',
      hevcOK ? 'ok' : 'bad');
  add('H.264', h264, h264 === 'no' ? 'bad' : 'ok');
  add('AV1', av1, av1 === 'no' ? 'warn' : 'ok');

  // GL limits
  const c = document.createElement('canvas');
  const gl = c.getContext('webgl2') || c.getContext('webgl');
  if (gl) {
    const maxTex = gl.getParameter(gl.MAX_TEXTURE_SIZE);
    add('WebGL', gl instanceof WebGL2RenderingContext ? 'WebGL 2' : 'WebGL 1', 'ok');
    add('Max texture size', maxTex + ' px',
        maxTex >= 8192 ? 'ok' : (maxTex >= 4096 ? 'warn' : 'bad'));
    const dbg = gl.getExtension('WEBGL_debug_renderer_info');
    if (dbg) add('GPU', gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL));
    window.__maxTex = maxTex;
  } else add('WebGL', 'unavailable', 'bad');

  add('Screen', `${screen.width}x${screen.height} @ dpr ${devicePixelRatio}`);
  add('User agent', navigator.userAgent.slice(0, 90));

  $('probe').innerHTML = rows.join('');

  const notes = [];
  if (!secure) notes.push(
    'This page is on plain HTTP, so the browser disables WebXR entirely. ' +
    'Keying still previews in 2D below, but AR needs HTTPS.');
  if (!hevcOK) notes.push(
    'No H.265 decode: your library is almost entirely HEVC, so files must be ' +
    'transcoded to H.264 before this browser can play them.');
  if (window.__maxTex && window.__maxTex < 8192) notes.push(
    `Max texture ${window.__maxTex}px is below your 8192px sources — they will be downscaled.`);
  $('probeNote').innerHTML = notes.join('<br><br>');

  // one-line summary; the table stays folded away unless asked for
  const tick = (ok, label) =>
    `<span class="${ok ? 'ok' : 'bad'}">${ok ? '\u2713' : '\u2717'} ${label}</span>`;
  if ($('capSum')) $('capSum').innerHTML = [
    tick(xrAR, 'AR'),
    tick(hevcOK, 'HEVC'),
    tick(!!gl, gl instanceof WebGL2RenderingContext ? 'WebGL 2' : 'WebGL'),
    `<span class="${(window.__maxTex || 0) >= 8192 ? 'ok' : 'warn'}">${window.__maxTex || '?'} px</span>`
  ].join(' &nbsp;\u00b7&nbsp; ');

  report('probe', REPORT);
}

/* Send findings back to the server so they land in nginx's access log.
   Saves screenshotting a headset. 204, nothing stored. */
function report(tag, obj) {
  try {
    const q = Object.entries(obj)
      .map(([k, v]) => k + '=' + String(v).replace(/[^\x20-\x7e]/g, '').slice(0, 70))
      .join('|');
    fetch('/report/' + tag + '?' + encodeURIComponent(q).slice(0, 3000),
          { cache: 'no-store' })
      .then(() => { const e = $('ctx'); if (e) e.title = 'results sent to server'; })
      .catch(() => {});
  } catch {}
}

/* ---------- library browsing (nginx autoindex JSON) ---------- */
let cwd = '';
let root = '/media/';


/* ---------- PIN curtain -------------------------------------------------
   This hides the interface; it is NOT access control. nginx basic auth is
   still the only thing actually guarding the media, so anyone with the URL
   and the password gets the files regardless of this PIN. It exists so the
   library is not on screen for whoever picks up the headset next. */
async function pinHash(s) {
  try {
    if (window.crypto && crypto.subtle && window.isSecureContext) {
      const b = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(s));
      return [...new Uint8Array(b)].map(x => x.toString(16).padStart(2, '0')).join('');
    }
  } catch (e) {}
  // plain-http fallback; a curtain does not need more than this
  let h = 0x811c9dc5;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 0x01000193) >>> 0; }
  return 'fnv' + h.toString(16);
}

let pinBuf = '', pinSetting = false;

function pinPaint() {
  $('gdots').textContent = '\u25cf'.repeat(pinBuf.length);
}

function pinShow(setting) {
  pinSetting = !!setting;
  pinBuf = '';
  pinPaint();
  $('gate').classList.add('on');
  document.body.classList.add('locked');
  $('ghint').textContent = setting
    ? 'Choose 4\u20138 digits. Leave empty and press \u2713 to remove the PIN.'
    : '';
  document.querySelector('.gtitle').textContent = setting ? 'Set a new PIN' : 'Enter PIN';
}

function pinHide() {
  $('gate').classList.remove('on');
  document.body.classList.remove('locked');
  pinBuf = ''; pinPaint();
}

async function pinSubmit() {
  if (pinSetting) {
    if (!pinBuf) {
      localStorage.removeItem('vrkey:pin');
      $('btnPin').textContent = 'Set PIN';
      pinHide(); return;
    }
    if (pinBuf.length < 4) { $('ghint').textContent = 'At least 4 digits.'; return; }
    localStorage.setItem('vrkey:pin', await pinHash(pinBuf));
    $('btnPin').textContent = 'Change PIN';
    pinHide(); return;
  }
  const want = localStorage.getItem('vrkey:pin');
  if (!want || (await pinHash(pinBuf)) === want) { pinHide(); return; }
  pinBuf = ''; pinPaint();
  $('ghint').textContent = 'Wrong PIN.';
}

$('gpad').querySelectorAll('button').forEach(b => b.onclick = () => {
  const k = b.dataset.k;
  if (k === 'del') pinBuf = pinBuf.slice(0, -1);
  else if (k === 'ok') { pinSubmit(); return; }
  else if (pinBuf.length < 8) pinBuf += k;
  pinPaint();
  $('ghint').textContent = '';
});

$('btnPin').onclick = () => pinShow(true);

/* ---------- folder bookmarks ---------- */
const bmLoad = () => {
  try { return JSON.parse(localStorage.getItem('vrkey:bm') || '[]'); }
  catch { return []; }
};
const bmSave = a => { try { localStorage.setItem('vrkey:bm', JSON.stringify(a)); }
                      catch {} };

function bmLabel(root_, path) {
  const parts = path.split('/').filter(Boolean);
  const tail = parts.length ? parts[parts.length - 1] : 'top';
  return (root_ === '/media/' ? '' : 'clips: ') + tail;
}

function bmRender() {
  const el = $('bms');
  if (!el) return;
  const list = bmLoad();
  el.innerHTML = list.map((b, i) =>
    `<span class="bm"><a data-i="${i}">${b.label}</a><b data-x="${i}">✕</b></span>`
  ).join('');
  el.querySelectorAll('a[data-i]').forEach(a => a.onclick = () => {
    const b = bmLoad()[+a.dataset.i];
    if (!b) return;
    if (b.kind === 'site') { playUrl(b.url); return; }
    if (b.root !== root) {
      root = b.root;
      $('btnClips').textContent = root === '/media/' ? 'Test clips' : 'Back to library';
    }
    ls(b.path);
  });
  el.querySelectorAll('b[data-x]').forEach(b => b.onclick = () => {
    const a = bmLoad(); a.splice(+b.dataset.x, 1); bmSave(a); bmRender(); bmSync();
  });
}

/* reflect whether the folder on screen is already bookmarked */
function bmSync() {
  const btn = $('btnBm');
  if (!btn) return;
  const on = bmLoad().some(b => b.kind !== 'site' && b.root === root && b.path === cwd);
  btn.textContent = on ? '★ Bookmarked' : '☆ Bookmark folder';
}

let recursive = false;
const sortMode = () => localStorage.getItem('vrkey:sort') || 'name';

function sortItems(a) {
  const m = sortMode();
  if (m === 'new') return a.sort((x, y) =>
    (Date.parse(y.mtime) || 0) - (Date.parse(x.mtime) || 0));
  if (m === 'big') return a.sort((x, y) => (y.size || 0) - (x.size || 0));
  return a.sort((x, y) => x.name.localeCompare(y.name));
}

/* Walk every subfolder and return just the videos, each tagged with the folder
   it came from. nginx autoindex is per-directory, so this is one request per
   folder, run a few at a time. */
async function walkVideos(path, depth, out, seen) {
  if (depth > 4 || out.length > 4000) return;
  let items;
  try {
    const r = await fetch(root + path, { headers: { Accept: 'application/json' } });
    if (!r.ok) return;
    items = await r.json();
  } catch (e) { return; }
  const dirs = [];
  for (const i of items) {
    if (i.type === 'directory') dirs.push(i.name);
    else if (i.type === 'file' && VID.test(i.name))
      out.push({ name: i.name, size: i.size, mtime: i.mtime, dir: path });
  }
  for (let k = 0; k < dirs.length; k += 4) {
    await Promise.all(dirs.slice(k, k + 4).map(d =>
      walkVideos(path + d + '/', depth + 1, out, seen)));
  }
}

const fmtSize = b =>
  b >= 1073741824 ? (b / 1073741824).toFixed(1) + ' GB'
  : b >= 1048576  ? (b / 1048576).toFixed(0) + ' MB'
  : (b / 1024).toFixed(0) + ' KB';

async function ls(path) {
  clearErr();
  cwd = path;
  let items;
  try {
    const r = await fetch(root + path, { headers: { Accept: 'application/json' } });
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    items = await r.json();
  } catch (e) {
    showErr('Could not list ' + root + path + ' — ' + e.message);
    return;
  }

  const parts = path.split('/').filter(Boolean);
  const crumbs = ['<a data-p="">' + (root === '/media/' ? 'library' : 'test clips') + '</a>'];
  parts.forEach((p, i) =>
    crumbs.push('<span>/</span><a data-p="' + parts.slice(0, i + 1).join('/') +
                '/">' + p + '</a>'));
  $('crumbs').innerHTML = crumbs.join('');
  $('crumbs').querySelectorAll('a').forEach(a =>
    a.onclick = () => ls(a.dataset.p));
  bmRender(); bmSync();

  const dirs = recursive ? []
    : items.filter(i => i.type === 'directory').sort((a, b) => a.name.localeCompare(b.name));
  let vids;
  if (recursive) {
    const out = [];
    $('ls').innerHTML = '<li><a><span class="nm">scanning folders…</span></a></li>';
    await walkVideos(path, 0, out, null);
    vids = sortItems(out);
  } else {
    vids = sortItems(items.filter(i => i.type === 'file' && VID.test(i.name)));
  }

  const li = [];
  if (parts.length) li.push(
    `<li><a data-dir="${parts.slice(0, -1).join('/')}${parts.length > 1 ? '/' : ''}">` +
    `<span class="ico">↰</span><span class="nm">..</span></a></li>`);
  dirs.forEach(d => li.push(
    `<li><a data-dir="${path}${d.name}/"><span class="ico">▸</span>` +
    `<span class="nm">${d.name}</span></a></li>`));
  vids.forEach(f => li.push(
    `<li><a data-file="${(f.dir !== undefined ? f.dir : path)}${f.name}">` +
    `<img class="thumb" loading="lazy" alt="" ` +
         `src="${root === '/media/' ? '/thumbs/' + encodeURI((f.dir !== undefined ? f.dir : path) + f.name) + '.jpg' : ''}" ` +
         `onerror="this.classList.add('hide')">` +
    `<span class="nm">${f.name}` +
      (f.dir ? `<br><span class="meta" style="font-size:19px">${f.dir}</span>` : '') +
    `</span>` +
    `<span class="meta">${fmtSize(f.size)}</span></a></li>`));
  if (!li.length) li.push('<li><a><span class="nm">empty</span></a></li>');

  $('ls').innerHTML = li.join('');
  $('ls').querySelectorAll('a').forEach(a => {
    if (a.dataset.dir !== undefined) a.onclick = () => ls(a.dataset.dir);
    else if (a.dataset.file) a.onclick = () => {
      try { openPlayer(a.dataset.file); }
      catch (e) {
        report('openfail', { file: a.dataset.file.split('/').pop().slice(0, 30),
          msg: (e && e.message || String(e)).slice(0, 70),
          at: (e && e.stack || '').split('\n')[1] ? e.stack.split('\n')[1].slice(0, 60) : '?' });
        showErr('Player failed to open: ' + (e && e.message || e));
      }
    };
  });
}

/* ---------- per-file settings ---------- */
const MODEI = { dist: 0, blue: 1, green: 2, black: 3 };
// sane starting tolerance/feather per mode, measured off real frames
const MODEDEF = { dist:  { tol: 26, fea: 14, fill: 0 },
                  blue:  { tol: 12, fea: 26, fill: 0 },
                  green: { tol: 12, fea: 26, fill: 0 },
                  // a dark backdrop always swallows eyes and mouths: fill by default
                  black: { tol: 30, fea: 22, fill: 14 } };
const DEF = { mode: 'dist', key: [110, 143, 175], fill: 0, tol: 26, fea: 14, ero: 1, des: 60, aa: 1.5, display: 'single',
              proj: 'fisheye180', stereo: 'sbs', out: 'alpha' };
const skey = f => 'vrkey:' + f;
function loadCfg(f) {
  try { return Object.assign({}, DEF, JSON.parse(localStorage.getItem(skey(f)) || '{}')); }
  catch { return Object.assign({}, DEF); }
}
function saveCfg(f, c) { try { localStorage.setItem(skey(f), JSON.stringify(c)); } catch {} }


/* ---------- automatic key detection ----------------------------------
   Samples one decoded frame and picks the key mode the way the offline
   analysis did: a mostly-black frame is already composited, a backdrop that
   leads strongly in one channel across a wide brightness range needs a
   difference key, and a single tight colour cluster takes a distance key. */
const dcv = document.createElement('canvas');
let dctx = null;

function sampleFrame(px) {
  if (!video || !video.videoWidth) return null;
  let sw = video.videoWidth, sh = video.videoHeight;
  if (cfg.stereo === 'sbs') sw = sw / 2;        // left eye only
  else if (cfg.stereo === 'tb') sh = sh / 2;
  // central 70%: outside a fisheye circle the frame is black, which would
  // otherwise read as "already keyed" on every fisheye file
  const cx = sw * 0.15, cy = sh * 0.15, cw = sw * 0.7, ch = sh * 0.7;
  const W = px, H = Math.max(8, Math.round(px * ch / cw));
  dcv.width = W; dcv.height = H;
  if (!dctx) dctx = dcv.getContext('2d', { willReadFrequently: true });
  if (!dctx) return null;
  try {
    dctx.drawImage(video, cx, cy, cw, ch, 0, 0, W, H);
    return dctx.getImageData(0, 0, W, H).data;
  } catch (e) { return null; }
}

function detectKey() {
  const d = sampleFrame(160);
  if (!d) return null;
  const n = d.length / 4;
  let black = 0, blue = 0, green = 0;
  let bSum = 0, gSum = 0;
  let bDark = null, bBright = null, bDarkL = 1e9, bBrightL = -1;
  const hist = new Map();

  for (let i = 0; i < d.length; i += 4) {
    const r = d[i], g = d[i + 1], b = d[i + 2];
    const mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    if (mx < 34) black++;
    const bd = b - (r > g ? r : g);
    const gd = g - (r > b ? r : b);
    if (bd > 18) {
      blue++; bSum += bd;
      const l = r + g + b;
      if (l < bDarkL)   { bDarkL = l;   bDark   = [r, g, b]; }
      if (l > bBrightL) { bBrightL = l; bBright = [r, g, b]; }
    }
    if (gd > 18) { green++; gSum += gd; }
    const q = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    hist.set(q, (hist.get(q) || 0) + 1);
  }

  let domQ = 0, domN = 0;
  hist.forEach((v, k) => { if (v > domN) { domN = v; domQ = k; } });
  // exact mean colour of the dominant bucket
  let sr = 0, sg = 0, sb = 0, sn = 0;
  for (let i = 0; i < d.length; i += 4) {
    const r = d[i], g = d[i + 1], b = d[i + 2];
    if ((((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)) === domQ) {
      sr += r; sg += g; sb += b; sn++;
    }
  }
  const dom = sn ? [sr / sn, sg / sn, sb / sn] : [0, 0, 0];
  const domShare = domN / n, blackFrac = black / n;
  const blueFrac = blue / n, greenFrac = green / n;
  const spread = (bDark && bBright) ? Math.hypot(
      bBright[0] - bDark[0], bBright[1] - bDark[1], bBright[2] - bDark[2]) : 0;

  // an opening title card or a fade is black everywhere; real pre-keyed
  // footage still has a lit subject in the middle of the frame
  if (blackFrac > 0.95) return { retry: true, blackFrac };

  const out = { blackFrac: +blackFrac.toFixed(2), blueFrac: +blueFrac.toFixed(2),
                greenFrac: +greenFrac.toFixed(2), domShare: +domShare.toFixed(2),
                spread: Math.round(spread),
                dom: dom.map(Math.round) };

  if (blackFrac >= 0.12 && Math.max(...dom) < 40) {
    out.mode = 'black';
  } else if (blueFrac >= 0.15 || greenFrac >= 0.15) {
    const isBlue = blueFrac >= greenFrac;
    // a tight cluster keys more precisely by distance; a wide brightness
    // ramp of one hue can only be done with the difference key
    out.mode = (domShare >= 0.30 && spread < 90) ? 'dist' : (isBlue ? 'blue' : 'green');
  } else if (domShare >= 0.22) {
    out.mode = 'dist';
  } else {
    out.mode = null;            // nothing backdrop-like: ordinary VR
    return out;
  }

  if (out.mode === 'dist') {
    out.key = dom.map(Math.round);
    /* Tolerance from the valley in the distance histogram. A percentile is
       wrong here: when the backdrop is most of the frame, the 90th percentile
       lands inside the subject and pins tolerance to the maximum. The
       background is a sharp spike at distance ~0, so walk out from the peak
       until density collapses, then add a margin for inter-frame noise and
       4:2:0 chroma. Measured: past that point, widening buys under 1%. */
    const bins = new Int32Array(76);
    for (let i = 0; i < d.length; i += 4) {
      const e = Math.hypot(d[i] - dom[0], d[i + 1] - dom[1], d[i + 2] - dom[2]);
      if (e < 150) bins[e / 2 | 0]++;
    }
    let peak = 0;
    for (let i = 1; i < bins.length; i++) if (bins[i] > bins[peak]) peak = i;
    let valley = peak;
    for (let i = peak + 1; i < bins.length; i++) {
      if (bins[i] < bins[peak] * 0.08) { valley = i; break; }
    }
    out.valley = valley * 2;
    out.tol = Math.min(60, Math.max(12, out.valley + 14));
    out.fea = Math.max(10, Math.round(out.tol * 0.6));
  } else {
    const d2 = MODEDEF[out.mode];
    out.tol = d2.tol; out.fea = d2.fea; out.fill = d2.fill;
  }
  return out;
}

/* Apply a detection to the live config. */
function applyDetection(r, why) {
  if (!r || r.retry) return false;
  report('detect', Object.assign({ why: why,
    file: curFile.split('/').pop().slice(0, 30) }, r));
  if (!r.mode) { keyOff = true; cfg.keyOffSaved = true; }
  else {
    keyOff = false; cfg.keyOffSaved = false;
    cfg.mode = r.mode; cfg.tol = r.tol; cfg.fea = r.fea;
    if (r.fill !== undefined) cfg.fill = r.fill;
    if (r.key) cfg.key = r.key;
  }
  cfg.autoDetected = true;
  saveCfg(curFile, cfg);
  if ($('selKey')) $('selKey').value = cfg.mode || 'dist';
  $('rTol').value = cfg.tol; $('rFea').value = cfg.fea;
  if ($('rFill')) $('rFill').value = cfg.fill === undefined ? 0 : cfg.fill;
  $('btnRaw').textContent = keyOff ? 'Key: OFF' : 'Key: ON';
  paintSwatch(); syncLabels(); VRUI.markDirty();
  const nm = { dist: 'flat colour', blue: 'blue screen', green: 'green screen',
               black: 'black / pre-keyed' }[cfg.mode] || 'none (plain VR)';
  const st = $('stat');
  if (st) st.textContent = 'auto: ' + nm;
  return true;
}

/* ---------- GL player ---------- */
const VS = `attribute vec2 p; varying vec2 vP;
void main(){ vP = p; gl_Position = vec4(p,0.0,1.0); }`;

const FS = `precision highp float;
varying vec2 vP;
uniform sampler2D uTex;
uniform mat4  uInvVP;
uniform mat3  uRot;
uniform float uZoom;
uniform vec3  uKey;
uniform float uTol, uFea, uEro, uDes, uAA, uFill;
uniform vec2  uTexel;
uniform int   uProj, uStereo, uEye, uOut, uKeyChan, uKeyOn, uMode;
const float PI = 3.14159265;

// direction for this pixel, or (0,0,0) in flat mode
vec3 rayDir(){
  vec4 a = uInvVP * vec4(vP, -1.0, 1.0);
  vec4 b = uInvVP * vec4(vP,  1.0, 1.0);
  return normalize(b.xyz / b.w - a.xyz / a.w);
}

// map direction -> source uv; returns false when outside the video's coverage
bool mapUV(vec3 d, out vec2 uv){
  if (uProj == 3){ uv = vP * 0.5 + 0.5; }
  else if (uProj == 0){                         // fisheye 180, equidistant
    if (d.z > 0.0) return false;
    float th = acos(clamp(-d.z, -1.0, 1.0));     // 0 at centre, PI/2 at rim
    if (th > PI * 0.5) return false;
    vec2 dirxy = vec2(d.x, d.y);
    float l = length(dirxy);
    vec2 n = l > 1e-5 ? dirxy / l : vec2(0.0);
    uv = 0.5 + 0.5 * (th / (PI * 0.5)) * n;
  } else {                                      // equirect 180 / 360
    float span = (uProj == 1) ? PI : 2.0 * PI;
    float lon = atan(d.x, -d.z);
    if (uProj == 1 && abs(lon) > PI * 0.5) return false;
    uv.x = lon / span + 0.5;
    uv.y = acos(clamp(d.y, -1.0, 1.0)) / PI;
  }
  uv.y = 1.0 - uv.y;                            // video origin is top-left
  // stereo packing
  float e = float(uEye);
  if (uStereo == 0){ uv.x = uv.x * 0.5 + e * 0.5; }
  else if (uStereo == 1){ uv.y = uv.y * 0.5 + e * 0.5; }
  return true;
}

/* Opacity for one sample. Distance keying only works when the backdrop is one
   flat colour; a lit backdrop sweeps a huge rgb distance at constant hue, so
   those need a channel-difference key, and already-composited footage needs a
   luma key instead of any colour at all. */
float matte(vec2 uv){
  vec3 c = texture2D(uTex, uv).rgb * 255.0;
  if (uMode == 1)                      // blue screen: blue leads, any brightness
    return 1.0 - smoothstep(uTol, uTol + uFea + 0.001, c.b - max(c.r, c.g));
  if (uMode == 2)                      // green screen
    return 1.0 - smoothstep(uTol, uTol + uFea + 0.001, c.g - max(c.r, c.b));
  if (uMode == 3)                      // black / pre-keyed: key on brightness
    return smoothstep(uTol, uTol + uFea + 0.001, max(max(c.r, c.g), c.b));
  return smoothstep(uTol, uTol + uFea + 0.001, distance(c, uKey));
}

/* Supersampled matte. 4:2:0 puts chroma at quarter resolution, so the edge is
   inherently blocky; averaging a rotated-grid of taps resolves it smoothly
   instead of stair-stepping. */
float matteAA(vec2 uv){
  if (uAA <= 0.0) return matte(uv);
  vec2 o = uTexel * uAA;
  float a = matte(uv) * 2.0;
  a += matte(uv + vec2( o.x * 0.5,  o.y * 0.25));
  a += matte(uv + vec2(-o.x * 0.5, -o.y * 0.25));
  a += matte(uv + vec2( o.x * 0.25, -o.y * 0.5));
  a += matte(uv + vec2(-o.x * 0.25,  o.y * 0.5));
  a += matte(uv + vec2( o.x,  o.y)) * 0.5;
  a += matte(uv + vec2(-o.x, -o.y)) * 0.5;
  a += matte(uv + vec2( o.x, -o.y)) * 0.5;
  a += matte(uv + vec2(-o.x,  o.y)) * 0.5;
  return a / 8.0;
}

/* Dark eyes, open mouths and shadowed hair are the same colour as a dark
   backdrop, so no colour test can separate them. What separates them is
   shape: the backdrop reaches the edge of the frame, those features are
   enclosed by the subject. Sample a ring around the pixel; if most of the
   ring is subject, this is a hole inside the subject, so fill it. */
float holeFill(vec2 uv, float a){
  if (uFill <= 0.0 || a > 0.9) return a;
  float r = uFill;
  float d = r * 0.7071;
  float acc = matte(uv + vec2( r, 0.0)) + matte(uv + vec2(-r, 0.0))
            + matte(uv + vec2(0.0,  r)) + matte(uv + vec2(0.0, -r))
            + matte(uv + vec2( d,  d)) + matte(uv + vec2(-d,  d))
            + matte(uv + vec2( d, -d)) + matte(uv + vec2(-d, -d));
  acc /= 8.0;
  return max(a, smoothstep(0.62, 0.95, acc));
}

void main(){
  vec2 uv;
  vec3 d = uRot * rayDir();
  // zoom scales the angle away from forward, so it works for every projection
  if (uProj != 3){
    float th = acos(clamp(-d.z, -1.0, 1.0));
    vec2 lat = vec2(d.x, d.y);
    float l = length(lat);
    if (l > 1e-5){
      float th2 = clamp(th / uZoom, 0.0, PI);
      d = vec3(normalize(lat) * sin(th2), -cos(th2));
    }
  }
  if (!mapUV(d, uv)) { gl_FragColor = vec4(0.0); return; }
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
    gl_FragColor = vec4(0.0); return;
  }

  if (uKeyOn == 0){                      // raw video, nothing removed
    gl_FragColor = vec4(texture2D(uTex, uv).rgb, 1.0);
    return;
  }

  float a = matteAA(uv);
  a = holeFill(uv, a);
  // shrink smoothly rather than with min(), which stair-steps the edge
  if (uEro > 0.0) a = smoothstep(uEro * 0.17, 1.0, a);

  vec3 c = texture2D(uTex, uv).rgb;
  // despill: clamp the key's dominant channel toward the other two
  if (uDes > 0.0){
    float lim;
    if (uKeyChan == 2)      { lim = max(c.r, c.g); c.b = mix(c.b, min(c.b, lim), uDes); }
    else if (uKeyChan == 1) { lim = max(c.r, c.b); c.g = mix(c.g, min(c.g, lim), uDes); }
    else                    { lim = max(c.g, c.b); c.r = mix(c.r, min(c.r, lim), uDes); }
  }

  if (uOut == 1) gl_FragColor = vec4(c * a, 1.0);   // black bg, for AR glasses
  else           gl_FragColor = vec4(c * a, a);     // premultiplied, for passthrough
}`;

let gl, prog, loc = {}, tex, video, cfg, curFile, raf = 0, xrSession = null, picking = false;
let quadBuf = null;
let keyOff = false;   // user toggle: show the original

function compile(src, type) {
  const s = gl.createShader(type);
  gl.shaderSource(s, src); gl.compileShader(s);
  if (!gl.getShaderParameter(s, gl.COMPILE_STATUS))
    throw new Error(gl.getShaderInfoLog(s));
  return s;
}

function initGL() {
  if (gl) return;
  const cv = $('gl');
  gl = cv.getContext('webgl2', { alpha: true, antialias: false, xrCompatible: true })
    || cv.getContext('webgl', { alpha: true, antialias: false, xrCompatible: true });
  if (!gl) throw new Error('WebGL unavailable');

  prog = gl.createProgram();
  gl.attachShader(prog, compile(VS, gl.VERTEX_SHADER));
  gl.attachShader(prog, compile(FS, gl.FRAGMENT_SHADER));
  gl.linkProgram(prog);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS))
    throw new Error(gl.getProgramInfoLog(prog));
  gl.useProgram(prog);

  quadBuf = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf);
  gl.bufferData(gl.ARRAY_BUFFER,
    new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  const ap = gl.getAttribLocation(prog, 'p');
  gl.enableVertexAttribArray(ap);
  gl.vertexAttribPointer(ap, 2, gl.FLOAT, false, 0, 0);

  ['uTex','uInvVP','uKey','uTol','uFea','uEro','uDes','uTexel',
   'uProj','uStereo','uEye','uOut','uKeyChan','uRot','uZoom','uKeyOn','uAA','uMode',
   'uFill']
    .forEach(n => loc[n] = gl.getUniformLocation(prog, n));

  tex = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);

  gl.enable(gl.BLEND);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
}

const PROJI = { fisheye180: 0, equirect180: 1, equirect360: 2, flat: 3 };
const STEREOI = { sbs: 0, tb: 1, mono: 2 };

function setUniforms() {
  const k = cfg.key;
  gl.uniform3f(loc.uKey, k[0], k[1], k[2]);
  gl.uniform1f(loc.uTol, cfg.tol);
  gl.uniform1f(loc.uFea, cfg.fea);
  gl.uniform1f(loc.uEro, cfg.ero);
  gl.uniform1f(loc.uDes, cfg.des / 100);
  gl.uniform1f(loc.uAA, cfg.aa === undefined ? 1.5 : cfg.aa);
  // fill radius is stored in thousandths of a frame width
  gl.uniform1f(loc.uFill, (cfg.fill === undefined ? 0 : cfg.fill) / 1000);
  gl.uniform1i(loc.uProj, PROJI[cfg.proj]);
  gl.uniform1i(loc.uStereo, STEREOI[cfg.stereo]);
  gl.uniform1i(loc.uOut, cfg.out === 'black' ? 1 : 0);
  const mode = MODEI[cfg.mode || 'dist'];
  gl.uniform1i(loc.uMode, mode);
  // despill follows the mode: the screen channel is known for blue/green,
  // and a black key has no colour to spill
  gl.uniform1i(loc.uKeyChan, mode === 1 ? 2 : mode === 2 ? 1
                           : mode === 3 ? -1 : k.indexOf(Math.max(...k)));
  const w = video.videoWidth || 1, h = video.videoHeight || 1;
  gl.uniform2f(loc.uTexel, 1 / w, 1 / h);
  gl.uniformMatrix3fv(loc.uRot, false, viewMatrix());
  gl.uniform1f(loc.uZoom, view.zoom);
  // while picking, always show the untouched frame or there is nothing to aim at
  gl.uniform1i(loc.uKeyOn, (keyOff || picking) ? 0 : 1);
}

/* ---------- view state: yaw / pitch / zoom ---------- */
const view = { yaw: 0, pitch: 0, zoom: 1 };
function viewMatrix() {
  const cy = Math.cos(view.yaw),  sy = Math.sin(view.yaw);
  const cp = Math.cos(view.pitch), sp = Math.sin(view.pitch);
  // Ry(yaw) * Rx(pitch), column-major mat3
  return new Float32Array([
     cy,  sy * sp,  -sy * cp,
      0,       cp,        sp,
     sy, -cy * sp,   cy * cp
  ]);
}
function recenter() { view.yaw = 0; view.pitch = 0; view.zoom = 1; }

function upload() {
  if (video.readyState < 2) return;
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
  try { gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, gl.RGB, gl.UNSIGNED_BYTE, video); }
  catch (e) { /* frame not ready */ }
  gl.uniform1i(loc.uTex, 0);
}

const IDENT = new Float32Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]);

/* Inverse of a perspective projection, for the flat preview. Identity will not
   do: it collapses every pixel onto one ray, so dome projections render empty. */
function invPerspective(fovY, aspect, n, f) {
  const t = Math.tan(fovY / 2);
  return new Float32Array([
    aspect * t, 0, 0, 0,
    0, t, 0, 0,
    0, 0, 0, (n - f) / (2 * f * n),
    0, 0, -1, (f + n) / (2 * f * n)
  ]);
}

function drawFlat() {
  const cv = $('gl');
  const w = cv.clientWidth * devicePixelRatio | 0;
  const h = cv.clientHeight * devicePixelRatio | 0;
  if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; }

  gl.bindFramebuffer(gl.FRAMEBUFFER, null);
  gl.clearColor(0, 0, 0, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.useProgram(prog);
  gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf);
  const ap = gl.getAttribLocation(prog, 'p');
  gl.enableVertexAttribArray(ap);
  gl.vertexAttribPointer(ap, 2, gl.FLOAT, false, 0, 0);
  gl.activeTexture(gl.TEXTURE0);
  gl.bindTexture(gl.TEXTURE_2D, tex);
  upload(); setUniforms();
  gl.uniform1i(loc.uTex, 0);

  const flat = PROJI[cfg.proj] === 3;
  // sbs: two half-width views, for the glasses' 3840x1080 side-by-side mode
  const eyes = cfg.display === 'sbs' ? 2 : 1;
  const vw = (w / eyes) | 0;
  for (let e = 0; e < eyes; e++) {
    gl.viewport(e * vw, 0, vw, h);
    gl.uniformMatrix4fv(loc.uInvVP, false,
      flat ? IDENT : invPerspective(1.6, vw / Math.max(1, h), 0.1, 100));
    gl.uniform1i(loc.uEye, cfg.stereo === 'mono' ? 0 : (eyes === 2 ? e : 0));
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  }
}

let playT0 = 0, reported = false;
function loop2D() {
  if (xrSession) return;
  drawFlat();
  const q = video.getVideoPlaybackQuality ? video.getVideoPlaybackQuality() : null;
  if (q) $('stat').textContent =
    `${video.videoWidth}x${video.videoHeight} · dropped ${q.droppedVideoFrames}/${q.totalVideoFrames}`;
  // one-shot decode report ~6s after playback starts
  if (!reported && playT0 && performance.now() - playT0 > 6000) {
    reported = true;
    report('decode', {
      file: curFile.split('/').pop().slice(0, 50),
      res: video.videoWidth + 'x' + video.videoHeight,
      dropped: q ? q.droppedVideoFrames : 'n/a',
      total: q ? q.totalVideoFrames : 'n/a',
      time: video.currentTime.toFixed(1),
      ready: video.readyState,
      err: video.error ? video.error.code : 'none'
    });
  }
  raf = requestAnimationFrame(loop2D);
}

/* ---------- WebXR ---------- */
function mul(a, b) { // 4x4 column-major multiply
  const o = new Float32Array(16);
  for (let i = 0; i < 4; i++) for (let j = 0; j < 4; j++) {
    let s = 0; for (let k = 0; k < 4; k++) s += a[k * 4 + j] * b[i * 4 + k];
    o[i * 4 + j] = s;
  }
  return o;
}
function invert(m) {
  const r = new Float32Array(16), n = m;
  // general 4x4 inverse (cofactor); adequate for per-frame use
  const A = (a,b,c,d,e,f,g,h,i)=>a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
  const s = [], t = [];
  for (let c = 0; c < 4; c++) for (let rI = 0; rI < 4; rI++) {
    const sub = [];
    for (let i = 0; i < 4; i++) for (let j = 0; j < 4; j++)
      if (i !== c && j !== rI) sub.push(n[i * 4 + j]);
    const sign = ((c + rI) % 2) ? -1 : 1;
    t[rI * 4 + c] = sign * A(sub[0],sub[1],sub[2],sub[3],sub[4],sub[5],sub[6],sub[7],sub[8]);
  }
  let det = 0; for (let i = 0; i < 4; i++) det += n[i * 4] * t[i];
  if (!det) return IDENT;
  for (let i = 0; i < 16; i++) r[i] = t[i] / det;
  return r;
}

async function enterXR() {
  if (!window.__xrAR) return;
  try {
    xrSession = await navigator.xr.requestSession('immersive-ar',
      { optionalFeatures: ['local-floor'] });
  } catch (e) { showErr('Could not start AR: ' + e.message); return; }

  cancelAnimationFrame(raf);
  await gl.makeXRCompatible();
  const base = new XRWebGLLayer(xrSession, gl,
    { alpha: true, antialias: true, framebufferScaleFactor: 1.25 });
  xrSession.updateRenderState({ baseLayer: base });
  const space = await xrSession.requestReferenceSpace('local');

  VRUI.init(gl, UIAPI);

  xrSession.addEventListener('end', () => {
    xrSession = null;
    // the XR layer's framebuffer is gone: go back to the canvas, or the 2D
    // preview draws into nothing and the video plays on unseen
    try { gl.bindFramebuffer(gl.FRAMEBUFFER, null); } catch {}
    if (video && !video.paused) { video.pause(); $('btnPlay').textContent = 'Play'; }
    $('btnXR').textContent = 'Enter AR';
    document.body.classList.remove('xr');
    VRUI.markDirty();
    raf = requestAnimationFrame(loop2D);
  });
  $('btnXR').textContent = 'Exit AR';
  document.body.classList.add('xr');

  // edge-detected button state for the right controller
  const prev = {};
  let lastB = 0, padReported = false, grab = null, stickX = false, lastT = 0;

  const onFrame = (t, frame) => {
    if (!xrSession) return;
    const dt = lastT ? Math.min(0.05, (t - lastT) / 1000) : 0.016;
    lastT = t;
    const pose = frame.getViewerPose(space);
    const layer = xrSession.renderState.baseLayer;

    /* ---- input: right controller drives everything ---- */
    const srcs = Array.from(xrSession.inputSources);
    const rc = srcs.find(s => s.handedness === 'right' && s.gamepad)
            || srcs.find(s => s.gamepad);
    const rays = [];
    if (rc) {
      const gp = rc.gamepad;
      if (!padReported) {
        padReported = true;
        report('gamepad', { hand: rc.handedness, mapping: gp.mapping,
                            buttons: gp.buttons.length, axes: gp.axes.length });
      }
      const rp = frame.getPose(rc.targetRaySpace, space);
      if (rp) {
        const m = rp.transform.matrix;
        const o = [m[12], m[13], m[14]];
        const d = [-m[8], -m[9], -m[10]];           // -Z of the ray space
        rays.push({ o, d });

        const pressed = i => !!(gp.buttons[i] && gp.buttons[i].pressed);
        const edge = i => { const p = pressed(i), was = prev[i]; prev[i] = p; return p && !was; };

        const trigger = pressed(0);
        const onPanel = VRUI.point(o, d, edge(0) ? true : (trigger && true));

        // grip while the panel is up: carry it on the laser
        if (VRUI.isVisible() && pressed(1)) {
          const hm2 = pose ? pose.transform.matrix : null;
          VRUI.placeOnRay(o, d, hm2 ? [hm2[12], hm2[13], hm2[14]] : [0, 0, 0]);
        }

        // B (index 5): toggle panel. two taps inside 400 ms exits AR.
        if (edge(5)) {
          const now = performance.now();
          if (now - lastB < 400) { xrSession.end(); return; }
          lastB = now;
          const hm = pose ? pose.transform.matrix : null;
          const yaw = hm ? Math.atan2(-hm[8], hm[10]) : 0;
          const hp = hm ? [hm[12], hm[13], hm[14]] : [0, 0, 0];
          VRUI.toggleOnRay(o, d, hp);
        }
        // A (index 4): play / pause
        if (edge(4)) UIAPI.togglePlay();
        // thumbstick click (index 3): recenter
        if (edge(3)) UIAPI.recenter();

        /* ---- motion, only when the panel is not in the way ---- */
        if (!VRUI.isVisible() && picking && edge(0)) {
          const c = sampleRay(o, d);
          if (c) { cfg.key = c; picking = false; paintSwatch();
                   saveCfg(curFile, cfg); VRUI.markDirty(); }
        } else if (!VRUI.isVisible() && !picking) {
          const ax = dead(gp.axes.length > 2 ? gp.axes[2] : (gp.axes[0] || 0));
          const ay = dead(gp.axes.length > 3 ? gp.axes[3] : (gp.axes[1] || 0));

          // stick left/right: discrete skip, one per flick
          if (Math.abs(ax) > 0.6) {
            if (!stickX) { stickX = true; UIAPI.seek(UIAPI.time() + (ax > 0 ? 30 : -10)); }
          } else if (Math.abs(ax) < 0.3) stickX = false;

          // stick up/down: smooth zoom, multiplicative so it feels even
          if (ay) view.zoom = Math.min(4, Math.max(0.4, view.zoom * Math.exp(-ay * 1.3 * dt)));

          // trigger held: grab the image, 1:1 with the hand
          if (trigger) {
            const cy = Math.atan2(d[0], -d[2]);
            const cp = Math.asin(clamp1(d[1]));
            if (!grab) grab = { y: cy, p: cp, vy: view.yaw, vp: view.pitch };
            else {
              let dy = cy - grab.y;
              if (dy >  Math.PI) dy -= 2 * Math.PI;   // wrap, or it snaps at the seam
              if (dy < -Math.PI) dy += 2 * Math.PI;
              view.yaw   = grab.vy + dy;   // image follows the hand
              view.pitch = Math.min(1.35, Math.max(-1.35, grab.vp - (cp - grab.p)));
            }
          } else grab = null;
        }
      }
    }

    /* ---- render ---- */
    gl.bindFramebuffer(gl.FRAMEBUFFER, layer.framebuffer);
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    if (pose) {
      gl.useProgram(prog);
      upload(); setUniforms();
      pose.views.forEach((v, i) => {
        const vp = layer.getViewport(v);
        gl.viewport(vp.x, vp.y, vp.width, vp.height);
        const vpMat = mul(v.projectionMatrix, v.transform.inverse.matrix);
        gl.uniformMatrix4fv(loc.uInvVP, false, invert(vpMat));
        gl.uniform1i(loc.uEye, cfg.stereo === 'mono' ? 0 : i);
        // VRUI.render() leaves its own canvas texture on unit 0, so the next
        // eye would draw the UI across the whole dome. Rebind per eye.
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(gl.TEXTURE_2D, tex);
        gl.uniform1i(loc.uTex, 0);
        gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf);
        const ap = gl.getAttribLocation(prog, 'p');
        gl.enableVertexAttribArray(ap);
        gl.vertexAttribPointer(ap, 2, gl.FLOAT, false, 0, 0);
        gl.drawArrays(gl.TRIANGLES, 0, 3);
        VRUI.render(vpMat, rays);
        gl.useProgram(prog);
      });
    }
    xrSession.requestAnimationFrame(onFrame);
  };
  xrSession.requestAnimationFrame(onFrame);
}
const clamp1 = v => Math.min(1, Math.max(-1, v));
const DZ = 0.18;
const dead = v => Math.abs(v) < DZ ? 0 : (v - Math.sign(v) * DZ) / (1 - DZ);

/* what the in-VR panel is allowed to touch */
const UIAPI = {
  cfg:      () => cfg,
  paused:   () => !video || video.paused,
  time:     () => video ? video.currentTime : 0,
  duration: () => video ? video.duration : 0,
  seek:     t  => { if (video && isFinite(video.duration))
                      video.currentTime = Math.min(video.duration - 1, Math.max(0, t)); },
  togglePlay: () => { if (!video) return;
                      video.paused ? video.play() : video.pause(); },
  setCfg:   (k, delta) => {
    const lim = { tol: [0,120], fea: [0,80], ero: [0,4], des: [0,100], aa: [0,4],
                  fill: [0,40] }[k];
    if (cfg[k] === undefined) cfg[k] = DEF[k];
    const stepped = k === 'aa' ? cfg[k] + delta * 0.25 : cfg[k] + delta;
    cfg[k] = Math.round(Math.min(lim[1], Math.max(lim[0], stepped)) * 100) / 100;
    const el = { tol:'rTol', fea:'rFea', ero:'rEro', des:'rDes', aa:'rAA',
                 fill:'rFill' }[k];
    if ($(el)) $(el).value = cfg[k];
    syncLabels(); saveCfg(curFile, cfg);
  },
  zoom:     () => view.zoom,
  setZoom:  z => { view.zoom = Math.min(4, Math.max(0.4, z)); },
  recenter: () => recenter(),
  picking:  () => picking,
  togglePick: () => { picking = !picking; },
  keyOn:    () => !keyOff && !picking,
  toggleKey: () => { keyOff = !keyOff;
                     cfg.keyOffSaved = keyOff; saveCfg(curFile, cfg);
                     if ($('btnRaw')) $('btnRaw').textContent = keyOff ? 'Key: OFF' : 'Key: ON'; },
  keyRGB:   () => cfg.key,
  toggleOut: () => { cfg.out = cfg.out === 'black' ? 'alpha' : 'black';
                     if ($('selOut')) $('selOut').value = cfg.out;
                     saveCfg(curFile, cfg); },
  library:  () => { if (xrSession) xrSession.end(); closePlayer(); },
  exitXR:   () => { if (xrSession) xrSession.end(); },
  mode:      () => cfg.mode || 'dist',
  modeLabel: () => ({ dist: 'Flat colour', blue: 'Blue screen',
                      green: 'Green screen', black: 'Black / keyed'
                    }[cfg.mode || 'dist']),
  cycleMode: () => {
    const order = ['dist', 'blue', 'green', 'black'];
    const next = order[(order.indexOf(cfg.mode || 'dist') + 1) % order.length];
    cfg.mode = next;
    const d = MODEDEF[next];
    cfg.tol = d.tol; cfg.fea = d.fea; cfg.fill = d.fill;
    if ($('rFill')) $('rFill').value = cfg.fill;
    if ($('selKey')) $('selKey').value = next;
    $('rTol').value = cfg.tol; $('rFea').value = cfg.fea;
    syncLabels(); saveCfg(curFile, cfg);
  },
  autoDetect: () => {
    const r = detectKey();
    if (r && !r.retry) applyDetection(r, 'vr-panel');
    return !!(r && !r.retry);
  }
};

/* ---------- touch / mouse: pick, pan, pinch ---------- */
/* On iOS there is no WebHID, so no head tracking is possible from a page.
   Dragging to look around is the stand-in. */
const ptrs = new Map();
let dragFrom = null, pinchFrom = null;

$('gl').addEventListener('pointerdown', ev => {
  $('gl').setPointerCapture?.(ev.pointerId);
  ptrs.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });

  if (picking) {
    picking = false;
    $('btnPick').textContent = 'Pick colour';
    VRUI.markDirty();
    const cv = $('gl'), r = cv.getBoundingClientRect();
    const x = (ev.clientX - r.left) / r.width, y = (ev.clientY - r.top) / r.height;
    const c = document.createElement('canvas'); c.width = c.height = 1;
    const cx = c.getContext('2d', { willReadFrequently: true });
    try {
      // the flat view is a rectilinear window onto the dome, so go through the
      // same ray mapping the shader uses rather than treating it as a bitmap
      let got = null;
      if (PROJI[cfg.proj] === 3) {
        cx.drawImage(video, Math.floor(x * video.videoWidth),
                     Math.floor(y * video.videoHeight), 1, 1, 0, 0, 1, 1);
        const d = cx.getImageData(0, 0, 1, 1).data;
        got = [d[0], d[1], d[2]];
      } else {
        const t = Math.tan(0.8), asp = r.width / r.height;
        const dir = [(x * 2 - 1) * t * asp, -(y * 2 - 1) * t, -1];
        const l = Math.hypot(...dir);
        got = sampleRay([0, 0, 0], [dir[0] / l, dir[1] / l, dir[2] / l]);
      }
      if (got) { cfg.key = got; paintSwatch(); saveCfg(curFile, cfg); }
    } catch (e) { showErr('Could not sample pixel: ' + e.message); }
    return;
  }

  if (ptrs.size === 1) dragFrom = { x: ev.clientX, y: ev.clientY,
                                    yaw: view.yaw, pitch: view.pitch };
});

$('gl').addEventListener('pointermove', ev => {
  if (!ptrs.has(ev.pointerId)) return;
  ptrs.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });

  if (ptrs.size >= 2) {
    const [a, b] = Array.from(ptrs.values());
    const dist = Math.hypot(a.x - b.x, a.y - b.y);
    if (!pinchFrom) pinchFrom = { dist, zoom: view.zoom };
    else if (pinchFrom.dist > 10)
      view.zoom = Math.min(4, Math.max(0.4, pinchFrom.zoom * (dist / pinchFrom.dist)));
    dragFrom = null;
    return;
  }
  if (dragFrom && PROJI[cfg.proj] !== 3) {
    const r = $('gl').getBoundingClientRect();
    view.yaw   = dragFrom.yaw   + ((ev.clientX - dragFrom.x) / r.width) * 2.2;
    view.pitch = Math.min(1.35, Math.max(-1.35,
                 dragFrom.pitch - ((ev.clientY - dragFrom.y) / r.height) * 1.6));
  }
});

const endPtr = ev => {
  ptrs.delete(ev.pointerId);
  if (ptrs.size < 2) pinchFrom = null;
  if (ptrs.size === 0) dragFrom = null;
};
$('gl').addEventListener('pointerup', endPtr);
$('gl').addEventListener('pointercancel', endPtr);

/* Mirror of the shader's direction -> source-pixel mapping, so the controller
   laser can sample the real video colour in AR. Keep in step with mapUV(). */
function sampleRay(o, d) {
  if (!video || !video.videoWidth) return null;
  const m = viewMatrix();                       // column-major mat3
  let x = m[0] * d[0] + m[3] * d[1] + m[6] * d[2];
  let y = m[1] * d[0] + m[4] * d[1] + m[7] * d[2];
  let z = m[2] * d[0] + m[5] * d[1] + m[8] * d[2];

  const proj = PROJI[cfg.proj];
  if (proj !== 3) {                              // zoom, as the shader does it
    const th = Math.acos(Math.min(1, Math.max(-1, -z)));
    const l = Math.hypot(x, y);
    if (l > 1e-5) {
      const th2 = Math.min(Math.PI, Math.max(0, th / view.zoom));
      const s2 = Math.sin(th2);
      x = (x / l) * s2; y = (y / l) * s2; z = -Math.cos(th2);
    }
  }

  let u, v;
  if (proj === 0) {                              // fisheye 180
    if (z > 0) return null;
    const th = Math.acos(Math.min(1, Math.max(-1, -z)));
    if (th > Math.PI / 2) return null;
    const l = Math.hypot(x, y);
    const nx = l > 1e-5 ? x / l : 0, ny = l > 1e-5 ? y / l : 0;
    u = 0.5 + 0.5 * (th / (Math.PI / 2)) * nx;
    v = 0.5 + 0.5 * (th / (Math.PI / 2)) * ny;
  } else {
    const span = proj === 1 ? Math.PI : 2 * Math.PI;
    const lon = Math.atan2(x, -z);
    if (proj === 1 && Math.abs(lon) > Math.PI / 2) return null;
    u = lon / span + 0.5;
    v = Math.acos(Math.min(1, Math.max(-1, y))) / Math.PI;
  }
  v = 1 - v;
  const st = STEREOI[cfg.stereo];
  if (st === 0) u = u * 0.5;                     // left eye
  else if (st === 1) v = v * 0.5;
  if (u < 0 || u > 1 || v < 0 || v > 1) return null;

  const px = Math.floor(u * video.videoWidth), py = Math.floor(v * video.videoHeight);
  const c = document.createElement('canvas'); c.width = c.height = 1;
  const g = c.getContext('2d', { willReadFrequently: true });
  try {
    g.drawImage(video, px, py, 1, 1, 0, 0, 1, 1);
    const q = g.getImageData(0, 0, 1, 1).data;
    return [q[0], q[1], q[2]];
  } catch { return null; }
}

/* ---------- open / close ---------- */
function openPlayer(file, srcUrl) {
  curFile = file;
  cfg = loadCfg(file);
  playT0 = 0; reported = false;

  // guess projection + stereo from the filename
  const n = file.toLowerCase();
  if (/mkx|fisheye|180x180/.test(n)) cfg.proj = 'fisheye180';
  else if (/360/.test(n)) cfg.proj = 'equirect360';
  else if (/180/.test(n)) cfg.proj = 'equirect180';
  if (/_tb|over.?under/.test(n)) cfg.stereo = 'tb';
  else if (/sbs|_lr|3dh/.test(n)) cfg.stereo = 'sbs';

  // one player for both: key only when the file looks like AR/passthrough
  // content, so an ordinary VR movie just plays as a normal dome.
  if (cfg.keyDefaultSet !== true) {
    const looksAR = /(^|\/)ar\//.test(n) || /passthrough|chroma|alpha|green|_ar[_.]/.test(n);
    keyOff = !looksAR;
    cfg.keyDefaultSet = true;
    saveCfg(file, cfg);
  } else {
    keyOff = cfg.keyOffSaved === true;
  }

  try { initGL(); } catch (e) { showErr(e.message); return; }

  video = document.createElement('video');
  // WebKit refuses to start a detached element, and treats display:none as
  // non-renderable: keep it in the document, invisible but laid out.
  video.setAttribute('playsinline', '');
  video.setAttribute('webkit-playsinline', '');
  video.style.cssText = 'position:fixed;left:0;top:0;width:1px;height:1px;opacity:0.01;pointer-events:none;z-index:-1';
  document.body.appendChild(video);
  // same-origin, so no crossOrigin attribute: setting it forces a CORS
  // preflight that basic-auth static serving will not answer
  video.playsInline = true;
  video.preload = 'auto';
  video.src = srcUrl || (root + file);
  video.onplaying = () => { if (!playT0) playT0 = performance.now(); };

  /* Detect on the first decoded frame. If that frame is a black title card the
     detector says so, and we try again once the picture is up. */
  let autoPending = !cfg.autoDetected;
  video.onloadeddata = () => {
    if (!autoPending) return;
    const r = detectKey();
    if (r && !r.retry) { autoPending = false; applyDetection(r, 'first-frame'); }
  };
  video.ontimeupdate = () => {
    if (!autoPending || video.currentTime < 12) return;
    const r = detectKey();
    if (r && !r.retry) { autoPending = false; applyDetection(r, 'late-frame'); }
    else if (video.currentTime > 60) autoPending = false;   // give up quietly
  };

  /* A stall is silent: no 'playing', no 'error'. Report state regardless so a
     failure explains itself instead of just not working. */
  setTimeout(() => {
    if (reported || !video) return;
    reported = true;
    let buf = '0';
    try { buf = video.buffered.length ? video.buffered.end(0).toFixed(1) : '0'; } catch {}
    report('stall', {
      file: curFile.split('/').pop().slice(0, 44),
      ready: video.readyState, net: video.networkState,
      res: (video.videoWidth || 0) + 'x' + (video.videoHeight || 0),
      t: video.currentTime.toFixed(1), buffered: buf,
      paused: video.paused ? 1 : 0,
      err: video.error ? video.error.code : 'none'
    });
  }, 7000);
  video.onerror = () => { report('decode_error', {
      file: curFile.split('/').pop().slice(0,50),
      code: video.error ? video.error.code : '?',
      msg: (video.error && video.error.message || '').slice(0,60) }); showErr(
    'Video failed to load or decode — likely an unsupported codec (H.265) ' +
    'or a resolution above this device\'s decoder.'); };

  // reflect cfg into the controls
  $('rTol').value = cfg.tol; $('rFea').value = cfg.fea;
  $('rEro').value = cfg.ero; $('rDes').value = cfg.des;
  if ($('rAA')) $('rAA').value = (cfg.aa === undefined ? 1.5 : cfg.aa);
  $('selProj').value = cfg.proj; $('selStereo').value = cfg.stereo;
  $('selOut').value = cfg.out;
  if ($('selDisplay')) $('selDisplay').value = cfg.display || 'single';
  if ($('selKey')) $('selKey').value = cfg.mode || 'dist';
  paintSwatch();
  syncLabels();

  $('btnRaw').textContent = keyOff ? 'Key: OFF' : 'Key: ON';
  $('btnXR').disabled = !window.__xrAR;
  $('stage').classList.add('on');
  document.body.classList.add('playing');
  raf = requestAnimationFrame(loop2D);
  report('playcall', { file: curFile.split('/').pop().slice(0, 30),
                       paused_before: video.paused ? 1 : 0 });
  video.play().then(() => { $('tapPlay').classList.remove('on');
                            report('playok', { paused: video.paused ? 1 : 0 }); })
    .catch(err => {
      report('playfail', { file: curFile.split('/').pop().slice(0, 44),
        name: err && err.name || '?', msg: (err && err.message || '').slice(0, 80) });
      // a second, dedicated gesture satisfies WebKit even when the first did not
      $('tapPlay').classList.add('on');
    });
  $('btnPlay').textContent = 'Pause';
}

function closePlayer() {
  if (xrSession) { xrSession.end(); xrSession = null; }
  cancelAnimationFrame(raf);
  if (video) {
    video.pause(); video.removeAttribute('src'); video.load();
    if (video.parentNode) video.parentNode.removeChild(video);
  }
  $('tapPlay').classList.remove('on');
  $('stage').classList.remove('on');
  document.body.classList.remove('playing');
}

/* ---------- control wiring ---------- */
function paintSwatch() {
  const k = cfg.key.map(v => Math.round(v));
  const el = $('sw'), tx = $('swTxt');
  if (el) el.style.background = `rgb(${k[0]},${k[1]},${k[2]})`;
  if (tx) tx.textContent = `rgb ${k[0]},${k[1]},${k[2]}`;
}

function syncLabels() {
  $('vTol').textContent = cfg.tol;
  $('vFea').textContent = cfg.fea;
  $('vEro').textContent = cfg.ero;
  $('vDes').textContent = cfg.des + '%';
  if ($('vAA')) $('vAA').textContent = (cfg.aa === undefined ? 1.5 : cfg.aa);
  if ($('vFill')) $('vFill').textContent = (cfg.fill === undefined ? 0 : cfg.fill);
}
const bind = (el, k, num) => $(el).addEventListener('input', e => {
  cfg[k] = num ? +e.target.value : e.target.value;
  syncLabels(); saveCfg(curFile, cfg);
});
bind('rTol', 'tol', true); bind('rFea', 'fea', true);
bind('rEro', 'ero', true); bind('rDes', 'des', true); bind('rAA', 'aa', true);
bind('rFill', 'fill', true);
bind('selProj', 'proj'); bind('selStereo', 'stereo'); bind('selOut', 'out');
bind('selDisplay', 'display');
$('btnFull').onclick = () => {
  const st = $('stage');
  if (document.fullscreenElement) document.exitFullscreen();
  else if (st.requestFullscreen) st.requestFullscreen().catch(() => {});
  else if (st.webkitRequestFullscreen) st.webkitRequestFullscreen();
  else showErr('This browser has no fullscreen API (iPhone Safari does not). ' +
               'Use Share \u2192 Add to Home Screen and launch it from there: ' +
               'that runs with no browser chrome at all.');
};

$('btnPlay').onclick = () => {
  if (video.paused) { video.play(); $('btnPlay').textContent = 'Pause'; }
  else { video.pause(); $('btnPlay').textContent = 'Play'; }
};
$('btnPick').onclick = () => {
  picking = !picking;
  $('btnPick').textContent = picking ? 'Tap background…' : 'Pick colour';
  VRUI.markDirty();
};
$('btnRaw').onclick = () => {
  keyOff = !keyOff;
  cfg.keyOffSaved = keyOff; saveCfg(curFile, cfg);
  $('btnRaw').textContent = keyOff ? 'Key: OFF' : 'Key: ON';
  VRUI.markDirty();
};
$('btnXR').onclick = () => xrSession ? xrSession.end() : enterXR();
$('btnExit').onclick = closePlayer;
$('btnHud').onclick = () => {
  const h = $('hud').classList.toggle('hid');
  $('btnHud').textContent = h ? '▲' : '▼';
};
$('tapPlay').onclick = () => {
  if (!video) return;
  video.play().then(() => { $('tapPlay').classList.remove('on');
                            $('btnPlay').textContent = 'Pause'; })
    .catch(err => report('playfail2', { name: err && err.name || '?' }));
};
if ($('selKey')) $('selKey').onchange = e => {
  cfg.mode = e.target.value;
  const d = MODEDEF[cfg.mode] || MODEDEF.dist;
  cfg.tol = d.tol; cfg.fea = d.fea; cfg.fill = d.fill;
  if ($('rFill')) $('rFill').value = cfg.fill;
  $('rTol').value = cfg.tol; $('rFea').value = cfg.fea;
  syncLabels(); saveCfg(curFile, cfg); VRUI.markDirty();
};
$('btnSplit').onclick = () => {
  const on = document.body.classList.toggle('split');
  $('btnSplit').textContent = on ? 'Full frame' : 'Split view';
  try { localStorage.setItem('vrkey:split', on ? '1' : '0'); } catch {}
};
// split view is the default: the sliders are useless if you cannot see the frame
  document.body.classList.add('split');
  $('btnSplit').textContent = 'Full frame';
}
$('btnAuto').onclick = () => {
  const r = detectKey();
  if (!r) { showErr('No frame to analyse yet — let it start playing first.'); return; }
  if (r.retry) { showErr('This frame is almost entirely black (a title card or a ' +
                         'fade). Skip a little further in and try again.'); return; }
  applyDetection(r, 'manual');
};
/* ---------- other sources ---------- */
/* A cross-origin video cannot be uploaded as a WebGL texture, so a remote URL
   is fetched through the server's /fetch/ proxy and arrives same-origin. */
const proxied = u => '/fetch/' + u.replace(/^\s+|\s+$/g, '');

function playUrl(u) {
  if (!/^https?:\/\//i.test(u)) { showErr('Enter a full http:// or https:// URL.'); return; }
  openPlayer(u, proxied(u));
}

$('btnLocal').onclick = () => $('fileIn').click();
$('fileIn').onchange = e => {
  const f = e.target.files && e.target.files[0];
  if (!f) return;
  // an object URL is same-origin, so keying and detection work normally
  openPlayer('local:' + f.name, URL.createObjectURL(f));
  e.target.value = '';
};
$('btnUrl').onclick = () => {
  const b = $('urlbar').classList.toggle('hid');
  if (!b) $('urlIn').focus();
};
$('urlGo').onclick = () => playUrl($('urlIn').value);
$('urlIn').onkeydown = e => { if (e.key === 'Enter') playUrl($('urlIn').value); };
$('urlSave').onclick = () => {
  const u = $('urlIn').value.trim();
  if (!/^https?:\/\//i.test(u)) { showErr('Enter a full http:// or https:// URL.'); return; }
  let label = u;
  try {
    const p = new URL(u);
    const tail = p.pathname.split('/').filter(Boolean).pop() || '';
    label = p.hostname.replace(/^www\./, '') + (tail ? ' / ' + tail.slice(0, 22) : '');
  } catch (err) {}
  const a = bmLoad();
  a.push({ kind: 'site', url: u, label: label });
  bmSave(a); bmRender();
};

$('btnBm').onclick = () => {
  const a = bmLoad();
  const at = a.findIndex(b => b.kind !== 'site' && b.root === root && b.path === cwd);
  if (at >= 0) a.splice(at, 1);
  else a.push({ kind: 'folder', root: root, path: cwd, label: bmLabel(root, cwd) });
  bmSave(a); bmRender(); bmSync();
};
$('btnAll').onclick = () => {
  recursive = !recursive;
  $('btnAll').textContent = recursive ? 'Folders' : 'All videos';
  ls(cwd);
};
$('selSort').onchange = e => {
  try { localStorage.setItem('vrkey:sort', e.target.value); } catch {}
  ls(cwd);
};
$('selSort').value = sortMode();
$('btnPin').textContent = localStorage.getItem('vrkey:pin') ? 'Change PIN' : 'Set PIN';
$('btnProbe').onclick = probe;
$('btnClips').onclick = () => {
  root = root === '/media/' ? '/testclips/' : '/media/';
  $('btnClips').textContent = root === '/media/' ? 'Test clips' : 'Back to library';
  ls('');
};
if ($('btnCap')) $('btnCap').onclick = () => {
  const b = $('capBody').classList.toggle('hid');
  $('btnCap').textContent = b ? 'Details' : 'Hide';
};

document.addEventListener('visibilitychange', () => {
  if (document.hidden && video && !video.paused && !xrSession) {
    video.pause(); $('btnPlay').textContent = 'Play';
  }
});

/* ---------- go ---------- */
/* Registering a service worker is what makes the browser offer "install".
   It can be refused outright on an origin with a self-signed certificate, so
   the failure is reported rather than swallowed. */
if ('serviceWorker' in navigator) {
  navigator.serviceWorker.register('/sw.js', { scope: '/' })
    .then(() => report('sw', { state: 'registered' }))
    .catch(e => report('sw', { state: 'failed',
                               msg: (e && e.message || '').slice(0, 70) }));
} else {
  report('sw', { state: 'unsupported' });
}

/* show which build the device is actually running: with no cache-first
   service worker this should always match the server, and if it ever does
   not, that is the bug */
fetch('/version.json', { cache: 'no-store' })
  .then(r => r.json())
  .then(v => { const el = $('ver');
    if (el) el.textContent = v.commit + (v.dirty ? '+' : '') + ' \u00b7 ' + v.built;
    const elHud = $('verHud');
    if (elHud) elHud.textContent = v.commit + (v.dirty ? '+' : '') + ' \u00b7 ' + v.built; })
  .catch(() => {});

if (localStorage.getItem('vrkey:pin')) pinShow(false);
ls(''); probe();


// Update button - downloads and installs APK via ADB
$('btnUpdate').onclick = () => {
  $('btnUpdate').textContent = 'Downloading...';
  fetch('/version.json', { cache: 'no-store' })
    .then(r => r.json())
    .then(v => {
      const local = v.commit + (v.dirty ? '+' : '');
      $('btnUpdate').textContent = 'v' + local + ' -> installing...';
      return fetch('/adb-install', { method: 'POST' });
    })
    .then(r => r.json())
    .then(data => {
      $('btnUpdate').textContent = data.status === 'ok' ? 'Updated, reloading...' : 'Update failed';
      if (data.status === 'ok') setTimeout(() => location.reload(), 1000);
    })
    .catch(() => {
      $('btnUpdate').textContent = 'Update failed';
    });
};
