// Crescent Prism engine: a faceted 3D crescent mark and low-poly "facet field"
// surfaces, rendered with Canvas 2D. No dependencies. Used by the design-system
// page; the same mesh is the master for app icon / favicon production renders.
(function (global) {
  'use strict';

  // ---------- palettes ----------
  const PALETTES = {
    spectrum: ['#ffe2b8', '#ff9ab0', '#c08cff', '#7a5cf0', '#46d9ff', '#9ff3e0'],
    mono: ['#f2f4f7', '#d4d9e1', '#aeb6c2', '#8a93a1', '#c9d6e6', '#e8eef6'],
  };
  function hex(h) { const v = parseInt(h.slice(1), 16); return [v >> 16 & 255, v >> 8 & 255, v & 255]; }
  function mix(a, b, t) { return [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t]; }
  function rgb(c, k = 1) { return `rgb(${Math.max(0, Math.min(255, c[0] * k)) | 0},${Math.max(0, Math.min(255, c[1] * k)) | 0},${Math.max(0, Math.min(255, c[2] * k)) | 0})`; }
  function rand(seed) { return function () { seed |= 0; seed = seed + 0x6D2B79F5 | 0; let t = Math.imul(seed ^ seed >>> 15, 1 | seed); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; }; }
  function norm(v) { const l = Math.hypot(v[0], v[1], v[2]) || 1; return [v[0] / l, v[1] / l, v[2] / l]; }
  function sub(a, b) { return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]; }
  function cross(a, b) { return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]; }
  function dot(a, b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
  const motionPreference = global.matchMedia?.('(prefers-reduced-motion: reduce)');

  // ---------- crescent mesh (y up, viewer at +z) ----------
  // Crescent = outer circle (0,0,r=1) minus inner circle (0.4,0.3,r=0.85).
  // Each cross-section runs outer edge -> ridge -> second ridge -> inner edge,
  // giving gem-like faces on the front and a shallower cut on the back.
  function crescentMesh() {
    const U = 14;
    const c2 = [0.36, 0.27], r2 = 0.79, r1 = 1;
    const phi = Math.atan2(c2[1], c2[0]);
    const d = Math.hypot(c2[0], c2[1]);
    const a = (r1 * r1 - r2 * r2 + d * d) / (2 * d);
    const alpha = Math.acos(a / r1);
    const t0 = phi + alpha, t1 = phi - alpha + Math.PI * 2;          // outer arc, long way round
    const pt = t => [Math.cos(t), Math.sin(t)];
    const beta = p => Math.atan2(p[1] - c2[1], p[0] - c2[0]);
    let b0 = beta(pt(t0)), b1 = beta(pt(t1));
    // inner arc passes the side of circle 2 that faces the origin
    const facing = Math.atan2(-c2[1], -c2[0]);
    const within = (s, e, x) => { const n = v => ((v % (2 * Math.PI)) + 2 * Math.PI) % (2 * Math.PI); return n(x - s) <= n(e - s); };
    let span = ((b1 - b0) % (2 * Math.PI) + 2 * Math.PI) % (2 * Math.PI);
    if (!within(b0, b1, facing)) span = span - 2 * Math.PI;
    const rows = [0, 0.3, 0.64, 1], front = [0, 0.5, 0.38, 0], back = [0, -0.24, -0.18, 0];
    const rnd = rand(11);
    const grid = [], grid2 = [];
    for (let i = 0; i <= U; i++) {
      const u = i / U;
      const o = pt(t0 + (t1 - t0) * u);
      const bi = b0 + span * u;
      const n = [c2[0] + r2 * Math.cos(bi), c2[1] + r2 * Math.sin(bi)];
      const taper = Math.pow(Math.sin(Math.PI * u), 0.75);
      const jitter = 0.85 + rnd() * 0.3;
      // irregular cut: interior rows wander across the width, ridges vary in height
      const vs = rows.map((v, j) => j === 0 || j === rows.length - 1 ? v : v + (rnd() - 0.5) * 0.12);
      grid.push(vs.map((v, j) => [o[0] + (n[0] - o[0]) * v, o[1] + (n[1] - o[1]) * v, front[j] * taper * jitter]));
      grid2.push(vs.map((v, j) => [o[0] + (n[0] - o[0]) * v, o[1] + (n[1] - o[1]) * v, back[j] * taper]));
    }
    // centre the shape
    let minx = 1e9, maxx = -1e9, miny = 1e9, maxy = -1e9;
    grid.forEach(r => r.forEach(p => { minx = Math.min(minx, p[0]); maxx = Math.max(maxx, p[0]); miny = Math.min(miny, p[1]); maxy = Math.max(maxy, p[1]); }));
    const cx = (minx + maxx) / 2, cy = (miny + maxy) / 2, s = 2 / Math.max(maxx - minx, maxy - miny);
    const fix = p => [(p[0] - cx) * s, (p[1] - cy) * s, p[2] * s];
    const tris = [];
    const add = (g, flip) => {
      for (let i = 0; i < U; i++) for (let j = 0; j < rows.length - 1; j++) {
        const A = fix(g[i][j]), B = fix(g[i + 1][j]), C = fix(g[i + 1][j + 1]), D = fix(g[i][j + 1]);
        const quad = (i + j) % 2 ? [[A, B, C], [A, C, D]] : [[A, B, D], [B, C, D]];
        for (const t of quad) {
          const area = Math.abs(cross(sub(t[1], t[0]), sub(t[2], t[0]))[2]);
          if (area < 1e-5) continue;
          tris.push({p: flip ? [t[0], t[2], t[1]] : t, u: (i + 0.5) / U, j, k: rnd() * 2 - 1});
        }
      }
    };
    add(grid, false);
    add(grid2, true);
    // orient every triangle so its normal points away from the mesh's middle plane
    for (const t of tris) {
      const n = cross(sub(t.p[1], t.p[0]), sub(t.p[2], t.p[0]));
      const zc = (t.p[0][2] + t.p[1][2] + t.p[2][2]) / 3;
      if ((zc >= 0 && n[2] < 0) || (zc < 0 && n[2] > 0)) t.p = [t.p[0], t.p[2], t.p[1]];
    }
    return tris;
  }
  const MESH = crescentMesh();

  function facetColor(t, mode) {
    const pal = PALETTES[mode].map(hex);
    const x = Math.min(0.999, Math.max(0, t.u)) * (pal.length - 1);
    const k = Math.floor(x);
    const base = mix(pal[k], pal[k + 1], x - k);
    // alternate rows pick a neighbouring tone so adjacent facets read as cut glass
    return t.j % 2 ? mix(base, pal[(k + 2) % pal.length], 0.28) : base;
  }

  // ---------- renderer ----------
  function rotate(p, yaw, pitch, roll) {
    let [x, y, z] = p;
    let c = Math.cos(roll), s = Math.sin(roll); [x, y] = [x * c - y * s, x * s + y * c];
    c = Math.cos(yaw); s = Math.sin(yaw); [x, z] = [x * c + z * s, -x * s + z * c];
    c = Math.cos(pitch); s = Math.sin(pitch); [y, z] = [y * c - z * s, y * s + z * c];
    return [x, y, z];
  }

  function drawMark(ctx, w, h, state, mode, options = {}) {
    const scale = Math.min(w, h) * (options.scale || 0.36);
    const cx = w / 2, cy = h / 2, f = 5.2;
    const light = norm(state.light || [-0.45, 0.55, 0.75]);
    const half = norm([light[0], light[1], light[2] + 1]);
    const faces = [];
    for (const t of MESH) {
      const p = t.p.map(v => rotate(v, state.yaw, state.pitch, state.roll));
      const n = norm(cross(sub(p[1], p[0]), sub(p[2], p[0])));
      if (n[2] <= 0) continue;                                     // back-facing
      const lambert = Math.max(0, dot(n, light));
      const spec = Math.pow(Math.max(0, dot(n, half)), mode === 'mono' ? 18 : 28);
      const base = facetColor(t, mode);
      const k = (0.4 + 0.8 * lambert) * (1 + t.k * 0.09);
      const lit = mix(base.map(c => c * k), [255, 255, 255], Math.min(1, spec * (mode === 'mono' ? 0.75 : 0.55)));
      const scr = p.map(v => { const q = f / (f - v[2]); return [cx + v[0] * q * scale, cy - v[1] * q * scale]; });
      faces.push({scr, z: (p[0][2] + p[1][2] + p[2][2]) / 3, color: rgb(lit), edge: spec > 0.35});
    }
    faces.sort((a, b) => a.z - b.z);
    if (options.glow) {
      ctx.save();
      ctx.shadowColor = mode === 'mono' ? 'rgba(200,215,235,.35)' : 'rgba(170,130,255,.45)';
      ctx.shadowBlur = scale * 0.5;
    }
    for (const face of faces) {
      ctx.beginPath();
      ctx.moveTo(face.scr[0][0], face.scr[0][1]);
      ctx.lineTo(face.scr[1][0], face.scr[1][1]);
      ctx.lineTo(face.scr[2][0], face.scr[2][1]);
      ctx.closePath();
      ctx.fillStyle = face.color;
      ctx.strokeStyle = face.color;
      ctx.lineWidth = Math.max(0.6, scale / 180);
      ctx.fill();
      ctx.stroke();
      if (face.edge && options.edges !== false) {
        ctx.strokeStyle = 'rgba(255,255,255,.55)';
        ctx.lineWidth = Math.max(0.5, scale / 260);
        ctx.stroke();
      }
    }
    if (options.glow) ctx.restore();
  }

  function fit(canvas) {
    const dpr = Math.min(2, global.devicePixelRatio || 1);
    const r = canvas.getBoundingClientRect();
    const w = Math.max(1, Math.round(r.width)), h = Math.max(1, Math.round(r.height));
    if (canvas.width !== w * dpr || canvas.height !== h * dpr) { canvas.width = w * dpr; canvas.height = h * dpr; }
    const ctx = canvas.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    return {ctx, w, h};
  }

  const REST = {yaw: -0.42, pitch: 0.22, roll: -0.18};

  // Interactive mark: follows the pointer, floats when idle, spins on click.
  function mountMark(canvas, getMode, options = {}) {
    const state = {...REST, light: [-0.45, 0.55, 0.75]};
    const target = {...REST, light: [-0.45, 0.55, 0.75]};
    let visible = true, hovering = false, spin = 0, t0 = performance.now(), raf = 0;
    const host = options.host || canvas;
    const pointerArea = options.pointerArea || host;
    const tilt = options.tiltScale ?? 1;
    let lastFrame = t0;
    const frame = now => {
      raf = 0;
      if (!visible) return;
      const elapsed = Math.min(64, Math.max(0, now - lastFrame));
      lastFrame = now;
      const t = (now - t0) / 1000;
      const still = motionPreference?.matches;
      if (still) {
        Object.assign(target, REST, {light: [-0.45, 0.55, 0.75]});
        spin = 0;
      } else if (!hovering) {
        target.yaw = REST.yaw + Math.sin(t * 0.6) * 0.32 * tilt;
        target.pitch = REST.pitch + Math.sin(t * 0.43) * 0.1 * tilt;
        target.light = [-0.45 + Math.sin(t * 0.5) * 0.25, 0.55, 0.75];
      }
      const follow = options.followTimeMs ? -Math.expm1(-elapsed / options.followTimeMs) : 0.09;
      const e = still ? 1 : follow;
      state.yaw += (target.yaw + spin - state.yaw) * e;
      state.pitch += (target.pitch - state.pitch) * e;
      state.roll += (target.roll - state.roll) * e;
      state.light = state.light.map((v, i) => v + (target.light[i] - v) * e);
      if (spin && Math.abs(target.yaw + spin - state.yaw) < 0.02) { state.yaw -= spin; spin = 0; }
      const {ctx, w, h} = fit(canvas);
      ctx.clearRect(0, 0, w, h);
      drawMark(ctx, w, h, state, getMode(), options);
      if (!still) raf = requestAnimationFrame(frame);
    };
    const kick = () => { if (!raf) raf = requestAnimationFrame(frame); };
    pointerArea.addEventListener('pointermove', ev => {
      if (!visible || canvas.hidden || motionPreference?.matches || ev.pointerType === 'touch') return;
      const r = (options.pointerArea || canvas).getBoundingClientRect();
      if (!r.width || !r.height) return;
      const x = (ev.clientX - r.left) / r.width - 0.5, y = (ev.clientY - r.top) / r.height - 0.5;
      hovering = true;
      target.yaw = REST.yaw + x * 1.6 * tilt;
      target.pitch = REST.pitch + y * 1.1 * tilt;
      target.light = [x * 1.6, -y * 1.6 + 0.3, 0.8];
      kick();
    });
    const endHover = () => { hovering = false; kick(); };
    pointerArea.addEventListener('pointerleave', endHover);
    motionPreference?.addEventListener('change', endHover);
    host.addEventListener('click', () => { if (!motionPreference?.matches) { spin += Math.PI * 2; kick(); } });
    if ('IntersectionObserver' in global) {
      new IntersectionObserver(es => { visible = es[0].isIntersecting; if (visible) kick(); }).observe(canvas);
    }
    if ('ResizeObserver' in global) new ResizeObserver(kick).observe(canvas);
    kick();
    return {redraw: kick};
  }

  // Static render at the resting pose (icons, favicons).
  function renderStatic(canvas, mode, options = {}) {
    const {ctx, w, h} = fit(canvas);
    ctx.clearRect(0, 0, w, h);
    if (options.background) { ctx.fillStyle = options.background; ctx.fillRect(0, 0, w, h); }
    drawMark(ctx, w, h, {...REST, light: [-0.45, 0.55, 0.75]}, mode, options);
  }

  function markDataURL(size, mode, background) {
    const c = document.createElement('canvas');
    c.width = c.height = size;
    const ctx = c.getContext('2d');
    if (background) { ctx.fillStyle = background; ctx.fillRect(0, 0, size, size); }
    drawMark(ctx, size, size, {...REST, light: [-0.45, 0.55, 0.75]}, mode, {scale: 0.42, edges: size >= 48});
    return c.toDataURL('image/png');
  }

  // ---------- facet field (low-poly surface lit by the pointer) ----------
  function mountField(canvas, getColors, options = {}) {
    const cell = options.cell || 46;
    let light = [-0.4, 0.5, 0.8], pts = null, size = [0, 0], raf = 0;
    const build = (w, h) => {
      const rnd = rand(options.seed || 5);
      const cols = Math.ceil(w / cell) + 2, rows = Math.ceil(h / cell) + 2;
      pts = [];
      for (let y = 0; y < rows; y++) {
        const row = [];
        for (let x = 0; x < cols; x++) {
          const edge = x === 0 || y === 0 || x === cols - 1 || y === rows - 1;
          row.push([(x - 1 + (edge ? 0 : (rnd() - 0.5) * 0.7)) * cell, (y - 1 + (edge ? 0 : (rnd() - 0.5) * 0.7)) * cell, rnd() * cell * 0.9]);
        }
        pts.push(row);
      }
      size = [w, h];
    };
    const draw = () => {
      raf = 0;
      const {ctx, w, h} = fit(canvas);
      if (!pts || size[0] !== w || size[1] !== h) build(w, h);
      const [ca, cb, depth] = getColors();
      const A = hex(ca), B = hex(cb), D = hex(depth);
      const L = norm(light), H = norm([L[0], L[1], L[2] + 1]);
      ctx.clearRect(0, 0, w, h);
      for (let y = 0; y < pts.length - 1; y++) for (let x = 0; x < pts[y].length - 1; x++) {
        const a = pts[y][x], b = pts[y][x + 1], c = pts[y + 1][x + 1], d = pts[y + 1][x];
        const pair = (x + y) % 2 ? [[a, b, c], [a, c, d]] : [[a, b, d], [b, c, d]];
        for (const t of pair) {
          const n = norm(cross(sub(t[1], t[0]), sub(t[2], t[0]))).map((v, i) => i === 2 ? Math.abs(v) : v);
          const nn = [n[0], -n[1], n[2]];
          const lam = Math.max(0, dot(nn, L)), sp = Math.pow(Math.max(0, dot(nn, H)), 30);
          const mx = (t[0][0] + t[1][0] + t[2][0]) / 3 / w, my = (t[0][1] + t[1][1] + t[2][1]) / 3 / h;
          const tone = mix(mix(A, B, Math.min(1, Math.max(0, mx * 0.8 + my * 0.3))), D, Math.min(0.85, my * (options.fade || 0.9)));
          const col = mix(tone.map(v => v * (0.24 + 0.52 * lam)), [255, 255, 255], sp * 0.22);
          ctx.beginPath(); ctx.moveTo(t[0][0], t[0][1]); ctx.lineTo(t[1][0], t[1][1]); ctx.lineTo(t[2][0], t[2][1]); ctx.closePath();
          ctx.fillStyle = rgb(col); ctx.strokeStyle = rgb(col); ctx.lineWidth = 0.8; ctx.fill(); ctx.stroke();
        }
      }
    };
    const kick = () => { if (!raf) raf = requestAnimationFrame(draw); };
    const host = options.host || canvas;
    host.addEventListener('pointermove', ev => {
      const r = canvas.getBoundingClientRect();
      light = [((ev.clientX - r.left) / r.width - 0.5) * 2.2, -((ev.clientY - r.top) / r.height - 0.5) * 2.2, 0.75];
      kick();
    });
    host.addEventListener('pointerleave', () => { light = [-0.4, 0.5, 0.8]; kick(); });
    if ('ResizeObserver' in global) new ResizeObserver(kick).observe(canvas);
    kick();
    return {redraw: kick};
  }

  global.CrescentPrism = {mountMark, renderStatic, markDataURL, mountField, PALETTES};
})(window);
