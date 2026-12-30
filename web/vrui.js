'use strict';
/* In-VR overlay panel: a Canvas2D UI drawn to a texture, hung on a quad in
   front of the viewer, driven by a controller laser. Traditional VR-player
   layout — transport, scrub, key controls, view controls. */

const VRUI = (() => {

/* Two presentations: 'bar' is a slim transport strip low in the view, the way
   an ordinary video player looks. 'full' expands to the key-tuning controls. */
const SIZES = {
  bar:  { cw: 1200, ch: 440, w: 1.70, drop: -0.30 },
  full: { cw: 1200, ch: 1140, w: 1.95, drop: -0.05 }
};
// type sizes, ~3x the originals relative to the panel
const FZ = { btn: 58, val: 62, sub: 38, time: 46, sw: 46 };
let mode = 'bar';
let scale = 1.0;                       // user multiplier, persisted
let PANEL_D = 1.8;
try { const v = parseFloat(localStorage.getItem('vrkey:scale'));
      if (v >= 0.5 && v <= 2.5) scale = v; } catch {}
const S  = () => SIZES[mode];
let CW = SIZES.bar.cw, CH = SIZES.bar.ch;
const panelW = () => S().w * scale;
const panelH = () => panelW() * S().ch / S().cw;

const VS = `attribute vec3 p; attribute vec2 t; varying vec2 vT;
uniform mat4 uVP, uM;
void main(){ vT = t; gl_Position = uVP * uM * vec4(p,1.0); }`;

const FS = `precision mediump float; varying vec2 vT;
uniform sampler2D uTex; uniform float uA;
void main(){ vec4 c = texture2D(uTex, vT); float a = c.a*uA;
              gl_FragColor = vec4(c.rgb*a, a); }`;

const LVS = `attribute vec3 p; uniform mat4 uVP; void main(){ gl_Position = uVP*vec4(p,1.0); }`;
const LFS = `precision mediump float; uniform vec4 uC; void main(){ gl_FragColor = uC; }`;

let gl, prog, lprog, cv, cx, tex, quad, line, loc = {}, lloc = {};
let ctxApi = null;                  // supplied by app.js
let visible = false, dirty = true;
let panel = { pos: [0, 0, -PANEL_D], yaw: 0 };
let widgets = [], hover = null, lastDraw = 0;
let scrubbing = false;

/* ---------- small gl helpers ---------- */
function sh(src, type) {
  const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
  if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
  return s;
}
function link(vs, fs) {
  const p = gl.createProgram();
  gl.attachShader(p, sh(vs, gl.VERTEX_SHADER));
  gl.attachShader(p, sh(fs, gl.FRAGMENT_SHADER));
  gl.linkProgram(p);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
  return p;
}

/* ---------- matrix helpers (column-major) ---------- */
function mul(a, b) {
  const o = new Float32Array(16);
  for (let i = 0; i < 4; i++) for (let j = 0; j < 4; j++) {
    let s = 0; for (let k = 0; k < 4; k++) s += a[k * 4 + j] * b[i * 4 + k];
    o[i * 4 + j] = s;
  }
  return o;
}
function panelModel() {
  const c = Math.cos(panel.yaw), s = Math.sin(panel.yaw);
  const hw = panelW() / 2, hh = panelH() / 2;
  // rotate about Y, translate to pos; scale baked into the quad verts below
  return new Float32Array([
    c * hw, 0, -s * hw, 0,
    0, hh, 0, 0,
    s, 0, c, 0,
    panel.pos[0], panel.pos[1], panel.pos[2], 1
  ]);
}
function panelBasis() {
  const c = Math.cos(panel.yaw), s = Math.sin(panel.yaw);
  return { R: [c, 0, -s], U: [0, 1, 0], N: [s, 0, c], C: panel.pos };
}

/* ---------- UI layout + drawing ---------- */
function fmt(t) {
  if (!isFinite(t)) return '--:--';
  t = Math.max(0, t | 0);
  const h = (t / 3600) | 0, m = ((t % 3600) / 60) | 0, s = t % 60;
  return (h ? h + ':' + String(m).padStart(2, '0') : m) + ':' + String(s).padStart(2, '0');
}

function layout() {
  const w = [];
  const btn = (id, x, y, bw, bh, label, sub) =>
    w.push({ id, x, y, w: bw, h: bh, label, sub, type: 'btn' });

  if (mode === 'bar') {
    w.push({ id: 'scrub', x: 30, y: 26, w: CW - 60, h: 76, type: 'scrub' });
    btn('back10',   30, 150, 240, 128, '\u00ab 10s');
    btn('play',    288, 150, 310, 128, ctxApi.paused() ? '\u25b6 Play' : '\u2759\u2759 Pause');
    btn('fwd30',   616, 150, 240, 128, '30s \u00bb');
    btn('exit',    930, 150, 240, 128, 'Exit AR');
    btn('settings', 30, 296, 310, 124, 'Settings');
    btn('recenter',358, 296, 300, 124, 'Recenter');
    btn('library', 676, 296, 260, 124, 'Library');
    btn('key',     954, 296, 216, 124, ctxApi.keyOn() ? 'Key ON' : 'Key OFF');
    return w;
  }

  btn('bar',       30,  24, 240, 120, '\u25c0 Bar');
  btn('play',     288,  24, 310, 120, ctxApi.paused() ? '\u25b6 Play' : '\u2759\u2759 Pause');
  btn('recenter', 616,  24, 300, 120, 'Recenter');
  btn('library',  934,  24, 236, 120, 'Library');

  w.push({ id: 'scrub', x: 30, y: 170, w: CW - 60, h: 76, type: 'scrub' });

  const kv = ctxApi.cfg();
  stepper(w, 'tol',  30, 282, 'Tolerance', kv.tol);
  stepper(w, 'fea', 620, 282, 'Feather',   kv.fea);
  stepper(w, 'ero',  30, 424, 'Shrink',    kv.ero);
  stepper(w, 'des', 620, 424, 'Despill',   kv.des + '%');
  stepper(w, 'aa',   30, 566, 'Edge AA',   (kv.aa === undefined ? 1.5 : kv.aa));
  stepper(w, 'zoom',620, 566, 'Zoom',      ctxApi.zoom().toFixed(2) + 'x');
  stepper(w, 'fill',  30, 708, 'Fill holes', kv.fill === undefined ? 0 : kv.fill);
  stepper(w, 'panel', 620, 984, 'UI size',  scale.toFixed(2) + 'x');

  btn('pick', 620, 708, 270, 120, ctxApi.picking() ? 'Tap bg\u2026' : 'Pick colour');
  btn('key',  908, 708, 262, 120, ctxApi.keyOn() ? 'Key ON' : 'Key OFF');
  btn('out',  620, 846, 550, 110, kv.out === 'black' ? 'Out: Black' : 'Out: Transparent');

  w.push({ id: 'swatch', x: 30, y: 846, w: 520, h: 110, type: 'swatch' });

  // key mode belongs in here too: the mode is what actually decides whether a
  // file keys at all, and tolerance cannot make up for the wrong one
  btn('mode', 30, 984, 420, 110, 'Key: ' + ctxApi.modeLabel());
  btn('auto', 466, 984, 300, 110, 'Auto');
  return w;
}

function stepper(w, id, x, y, label, val) {
  w.push({ id: id + '-', x, y, w: 118, h: 128, label: '\u2212', type: 'btn' });
  w.push({ id: id + 'v', x: x + 126, y, w: 300, h: 128, label: String(val),
           sub: label, type: 'val' });
  w.push({ id: id + '+', x: x + 432, y, w: 118, h: 128, label: '+', type: 'btn' });
}

function draw() {
  widgets = layout();
  cx.clearRect(0, 0, CW, CH);

  // panel background
  cx.fillStyle = 'rgba(14,17,22,0.90)';
  roundRect(8, 8, CW - 16, CH - 16, 20); cx.fill();
  cx.strokeStyle = 'rgba(74,158,255,0.45)'; cx.lineWidth = 2; cx.stroke();

  for (const g of widgets) {
    const hot = hover === g.id;
    if (g.type === 'scrub') {
      const d = ctxApi.duration() || 1, t = ctxApi.time();
      cx.fillStyle = '#2a323f'; roundRect(g.x, g.y + 16, g.w, 12, 6); cx.fill();
      cx.fillStyle = '#4a9eff';
      roundRect(g.x, g.y + 16, Math.max(12, g.w * (t / d)), 12, 6); cx.fill();
      const kx = g.x + g.w * (t / d);
      cx.fillStyle = hot || scrubbing ? '#fff' : '#cfe3ff';
      cx.beginPath(); cx.arc(kx, g.y + 22, hot || scrubbing ? 16 : 12, 0, 6.284); cx.fill();
      cx.fillStyle = '#8b97a6'; cx.font = FZ.time + 'px system-ui'; cx.textAlign = 'left';
      cx.fillText(fmt(t), g.x, g.y + 2);
      cx.textAlign = 'right';
      cx.fillText(fmt(d), g.x + g.w, g.y + 2);
      continue;
    }
    if (g.type === 'swatch') {
      const k = ctxApi.keyRGB();
      cx.fillStyle = `rgb(${k[0]},${k[1]},${k[2]})`;
      roundRect(g.x, g.y, 110, g.h, 12); cx.fill();
      cx.strokeStyle = '#2a323f'; cx.lineWidth = 2; cx.stroke();
      cx.fillStyle = '#8b97a6'; cx.font = FZ.sub + 'px system-ui';
      cx.textAlign = 'left'; cx.textBaseline = 'middle';
      cx.fillText('key colour', g.x + 126, g.y + 22);
      cx.fillStyle = '#e6edf3'; cx.font = '600 ' + FZ.sw + 'px system-ui';
      cx.fillText(`${k[0]}, ${k[1]}, ${k[2]}`, g.x + 126, g.y + 52);
      continue;
    }
    // button / value chip
    cx.fillStyle = g.type === 'val' ? 'rgba(0,0,0,0)' : (hot ? '#2d6cb5' : '#1b222c');
    roundRect(g.x, g.y, g.w, g.h, 12); cx.fill();
    if (g.type !== 'val') {
      cx.strokeStyle = hot ? '#4a9eff' : '#2a323f'; cx.lineWidth = 2; cx.stroke();
    }
    cx.fillStyle = '#e6edf3';
    cx.font = (g.type === 'val' ? '600 ' + FZ.val + 'px ' : FZ.btn + 'px ') + 'system-ui';
    cx.textAlign = 'center'; cx.textBaseline = 'middle';
    cx.fillText(g.label, g.x + g.w / 2, g.y + g.h / 2 + (g.sub ? 6 : 0));
    if (g.sub) {
      cx.fillStyle = '#8b97a6'; cx.font = FZ.sub + 'px system-ui';
      cx.fillText(g.sub, g.x + g.w / 2, g.y + 12);
    }
  }
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, cv);
  dirty = false;
}
function roundRect(x, y, w, h, r) {
  cx.beginPath();
  cx.moveTo(x + r, y); cx.arcTo(x + w, y, x + w, y + h, r);
  cx.arcTo(x + w, y + h, x, y + h, r); cx.arcTo(x, y + h, x, y, r);
  cx.arcTo(x, y, x + w, y, r); cx.closePath();
}

/* ---------- ray -> panel hit ---------- */
function hit(o, d) {
  const b = panelBasis();
  const den = d[0] * b.N[0] + d[1] * b.N[1] + d[2] * b.N[2];
  if (Math.abs(den) < 1e-6) return null;
  const cv_ = [b.C[0] - o[0], b.C[1] - o[1], b.C[2] - o[2]];
  const t = (cv_[0] * b.N[0] + cv_[1] * b.N[1] + cv_[2] * b.N[2]) / den;
  if (t < 0) return null;
  const P = [o[0] + d[0] * t, o[1] + d[1] * t, o[2] + d[2] * t];
  const rel = [P[0] - b.C[0], P[1] - b.C[1], P[2] - b.C[2]];
  const x = rel[0] * b.R[0] + rel[1] * b.R[1] + rel[2] * b.R[2];
  const y = rel[0] * b.U[0] + rel[1] * b.U[1] + rel[2] * b.U[2];
  if (Math.abs(x) > panelW() / 2 || Math.abs(y) > panelH() / 2) return null;
  return { t, P, cx: (x / panelW() + 0.5) * CW, cy: (0.5 - y / panelH()) * CH };
}
function at(px, py) {
  for (const g of widgets)
    if (px >= g.x && px <= g.x + g.w && py >= g.y && py <= g.y + g.h) return g;
  return null;
}

/* ---------- public ---------- */
function init(glc, api) {
  gl = glc; ctxApi = api;
  cv = document.createElement('canvas'); cv.width = CW; cv.height = CH;
  mode = 'bar';
  cx = cv.getContext('2d');
  prog = link(VS, FS); lprog = link(LVS, LFS);
  ['uVP','uM','uTex','uA'].forEach(n => loc[n] = gl.getUniformLocation(prog, n));
  ['uVP','uC'].forEach(n => lloc[n] = gl.getUniformLocation(lprog, n));

  quad = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, quad);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1,0, 0,1,   1,-1,0, 1,1,   1,1,0, 1,0,
    -1,-1,0, 0,1,   1, 1,0, 1,0,  -1,1,0, 0,0 ]), gl.STATIC_DRAW);
  line = gl.createBuffer();

  tex = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  dirty = true;
}

let lastYaw = 0, lastPos = [0, 0, 0];
function place() {
  // yaw convention: 0 means facing -Z, matching the offsets below
  panel.yaw = lastYaw;
  panel.pos = [lastPos[0] + Math.sin(lastYaw) * -PANEL_D,
               lastPos[1] + S().drop * scale,
               lastPos[2] + Math.cos(lastYaw) * -PANEL_D];
}
function sizeCanvas() {
  CW = S().cw; CH = S().ch;
  if (cv.width !== CW || cv.height !== CH) { cv.width = CW; cv.height = CH; }
}
/* Put the panel where the controller is aiming, turned to face the viewer.
   Lets you park it wherever suits, rather than always dead ahead. */
function placeOnRay(o, d, headPos) {
  const p = [o[0] + d[0] * PANEL_D, o[1] + d[1] * PANEL_D, o[2] + d[2] * PANEL_D];
  panel.pos = p;
  const h = headPos || [0, 0, 0];
  panel.yaw = Math.atan2(h[0] - p[0], h[2] - p[2]);
  dirty = true;
}
function showOnRay(o, d, headPos) {
  visible = true;
  lastPos = headPos || [0, 0, 0];
  sizeCanvas();
  placeOnRay(o, d, headPos);
}
function toggleOnRay(o, d, headPos) {
  visible ? (visible = false) : showOnRay(o, d, headPos);
}

function show(headYaw, headPos) {
  visible = true; dirty = true;
  lastYaw = headYaw; lastPos = headPos || [0, 0, 0];
  sizeCanvas(); place();
  if (typeof report === 'function') report('panel', {
    mode, CW, CH, cvw: cv.width, cvh: cv.height,
    pw: panelW().toFixed(3), ph: panelH().toFixed(3),
    scale: scale.toFixed(2), widgets: widgets.length,
    pos: panel.pos.map(v => v.toFixed(2)).join('/'),
    yaw: headYaw.toFixed(2)
  });
}
function toggle(headYaw, headPos) {
  visible ? (visible = false) : show(headYaw, headPos);
}
function setMode(m) {
  const keep = panel.pos.slice(), kyaw = panel.yaw;
  mode = m; sizeCanvas();
  panel.pos = keep; panel.yaw = kyaw;   // expand in place, do not jump
  dirty = true;
}
function resize(delta) {
  scale = Math.min(2.5, Math.max(0.5, scale + delta));
  try { localStorage.setItem('vrkey:scale', scale.toFixed(2)); } catch {}
  place(); dirty = true;
}
function isVisible() { return visible; }
function markDirty() { dirty = true; }

/* pointer update from a controller ray. returns true if the ray is on the panel */
function point(o, d, trigger) {
  if (!visible) return false;
  const h = hit(o, d);
  const g = h ? at(h.cx, h.cy) : null;
  const id = g ? g.id : null;
  if (id !== hover) { hover = id; dirty = true; }

  if (scrubbing) {
    if (h) {
      const sb = widgets.find(x => x.id === 'scrub');
      if (sb) { ctxApi.seek(Math.min(1, Math.max(0,
        (h.cx - sb.x) / sb.w)) * ctxApi.duration()); dirty = true; }
    }
    if (!trigger) scrubbing = false;
    return true;
  }
  if (trigger && g) {
    if (g.type === 'scrub') { scrubbing = true; return true; }
    fire(g.id);
    return true;
  }
  return !!h;
}

const STEP = { tol: 2, fea: 2, ero: 1, des: 5, aa: 1, zoom: 0.1, fill: 2 };
function fire(id) {
  const m = id.match(/^(tol|fea|ero|des|aa|zoom|fill)([-+])$/);
  if (m) {
    const k = m[1], s = (m[2] === '+' ? 1 : -1) * STEP[k];
    if (k === 'zoom') ctxApi.setZoom(ctxApi.zoom() + s);
    else ctxApi.setCfg(k, s);
    dirty = true; return;
  }
  switch (id) {
    case 'play':     ctxApi.togglePlay(); break;
    case 'back10':   ctxApi.seek(ctxApi.time() - 10); break;
    case 'fwd30':    ctxApi.seek(ctxApi.time() + 30); break;
    case 'recenter': ctxApi.recenter(); break;
    case 'pick':     ctxApi.togglePick(); break;
    case 'key':      ctxApi.toggleKey(); break;
    case 'panel-':   resize(-0.1); break;
    case 'panel+':   resize(+0.1); break;
    case 'out':      ctxApi.toggleOut(); break;
    case 'library':  ctxApi.library(); break;
    case 'mode':     ctxApi.cycleMode(); break;
    case 'auto':     ctxApi.autoDetect(); break;
    case 'settings': setMode('full'); break;
    case 'bar':      setMode('bar'); break;
    case 'exit':     ctxApi.exitXR(); break;
  }
  dirty = true;
}

/* draw the panel and the laser for this eye */
function render(vp, rays) {
  if (!visible) return;
  const now = performance.now();
  if (dirty || now - lastDraw > 250) { draw(); lastDraw = now; }

  gl.useProgram(lprog);
  gl.uniformMatrix4fv(lloc.uVP, false, vp);
  gl.uniform4f(lloc.uC, 0.29, 0.62, 1.0, 0.85);
  for (const r of rays) {
    const h = hit(r.o, r.d);
    const len = h ? h.t : 3.0;
    gl.bindBuffer(gl.ARRAY_BUFFER, line);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
      r.o[0], r.o[1], r.o[2],
      r.o[0] + r.d[0] * len, r.o[1] + r.d[1] * len, r.o[2] + r.d[2] * len
    ]), gl.DYNAMIC_DRAW);
    const ap = gl.getAttribLocation(lprog, 'p');
    gl.enableVertexAttribArray(ap);
    gl.vertexAttribPointer(ap, 3, gl.FLOAT, false, 0, 0);
    gl.drawArrays(gl.LINES, 0, 2);
  }

  gl.useProgram(prog);
  gl.bindBuffer(gl.ARRAY_BUFFER, quad);
  const ap = gl.getAttribLocation(prog, 'p');
  const at_ = gl.getAttribLocation(prog, 't');
  gl.enableVertexAttribArray(ap); gl.vertexAttribPointer(ap, 3, gl.FLOAT, false, 20, 0);
  gl.enableVertexAttribArray(at_); gl.vertexAttribPointer(at_, 2, gl.FLOAT, false, 20, 12);
  gl.activeTexture(gl.TEXTURE0);
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.uniform1i(loc.uTex, 0);
  gl.uniform1f(loc.uA, 1.0);
  gl.uniformMatrix4fv(loc.uVP, false, vp);
  gl.uniformMatrix4fv(loc.uM, false, panelModel());
  gl.drawArrays(gl.TRIANGLES, 0, 6);
}

return { init, show, toggle, isVisible, point, render, markDirty, resize,
         setMode, showOnRay, toggleOnRay, placeOnRay };
})();
