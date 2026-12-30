// The R8 as a three.js model. Positions are pixels of images/r8.jpg (1600 x 1077), evened out for its slight
// perspective; one world unit is 100 of them, y is up, and the top panel is y = 0.
import * as THREE from 'three';

const W = 1600, H = 1077, CX = 800, CY = 538, U = 100;
export const wx = px => (px - CX) / U, wz = py => (py - CY) / U;
const flat = g => g.rotateX(-Math.PI / 2);                      // shapes are drawn in the panel plane, extruded upwards
const chan = n => 184 + 88.6 * n;                               // x of channel strip n (0-7, 8 = MASTER)
export const FADER_TOP = 658, FADER_BOTTOM = 838;

function rrect(px, py, w, h, r, T = THREE.Shape) {              // centred rounded rectangle, photo pixels
  const s = new T(), x = wx(px - w / 2), y = -wz(py + h / 2); w /= U; h /= U; r /= U;
  s.moveTo(x + r, y); s.lineTo(x + w - r, y); s.absarc(x + w - r, y + r, r, -Math.PI / 2, 0); s.lineTo(x + w, y + h - r);
  s.absarc(x + w - r, y + h - r, r, 0, Math.PI / 2); s.lineTo(x + r, y + h); s.absarc(x + r, y + h - r, r, Math.PI / 2, Math.PI);
  s.lineTo(x, y + r); s.absarc(x + r, y + r, r, Math.PI, 1.5 * Math.PI); return s;
}
const circle = (px, py, r, T = THREE.Shape) => { const s = new T(); s.absarc(wx(px), -wz(py), r / U, 0, Math.PI * 2); return s; };
function poly(pts, r = 0, T = THREE.Shape) {                    // polygon with rounded corners, photo pixels
  const s = new T(), v = pts.map(([x, y]) => new THREE.Vector2(wx(x), -wz(y))), n = v.length; r /= U;
  v.forEach((p, i) => {
    const a = v[(i + n - 1) % n].clone().sub(p).setLength(r).add(p), b = v[(i + 1) % n].clone().sub(p).setLength(r).add(p);
    i ? s.lineTo(a.x, a.y) : s.moveTo(a.x, a.y); s.quadraticCurveTo(p.x, p.y, b.x, b.y);
  });
  s.closePath(); return s;
}
// Solid with a rounded top edge: base at y = 0, outline kept, straight walls in any holes.
function extrude(shape, depth, bevel, seg = 3, curveSegments = 10) {
  const clean = ps => ps.filter((p, i) => p.distanceTo(ps[(i + ps.length - 1) % ps.length]) > 1e-4);
  const raw = shape.extractPoints(curveSegments), pts = clean(raw.shape), holes = raw.holes.map(clean);
  if (THREE.ShapeUtils.isClockWise(pts)) pts.reverse(); for (const h of holes) if (!THREE.ShapeUtils.isClockWise(h)) h.reverse();
  const P = [], Nn = [], I = [];
  const normals = ps => ps.map((p, i) => {
    const a = ps[(i + ps.length - 1) % ps.length], b = ps[(i + 1) % ps.length], u = p.clone().sub(a).normalize(), v = b.clone().sub(p).normalize();
    const n = new THREE.Vector2(u.y + v.y, -u.x - v.x).normalize(); return { n, miter: Math.min(2, 1 / Math.max(.3, n.x * u.y - n.y * u.x)) };
  });
  const walls = (ps, rings) => {
    const ns = normals(ps), base = P.length / 3, L = ps.length; let last;
    for (const [inset, y, t] of rings) last = ps.map((p, i) => {
      const { n, miter } = ns[i], x = p.x - n.x * inset * miter, q = p.y - n.y * inset * miter;
      P.push(x, y, -q); Nn.push(n.x * Math.cos(t), Math.sin(t), -n.y * Math.cos(t)); return new THREE.Vector2(x, q);
    });
    for (let r = 0; r < rings.length - 1; r++) for (let i = 0; i < L; i++) { const a = base + r * L + i, b = base + r * L + (i + 1) % L; I.push(a, b, b + L, a, b + L, a + L); }
    return last;
  };
  const rings = [[0, 0, 0], [0, depth - bevel, 0]];
  for (let k = 1; k <= seg; k++) { const t = k / seg * Math.PI / 2; rings.push([bevel * (1 - Math.cos(t)), depth - bevel + bevel * Math.sin(t), t]); }
  const rim = walls(pts, rings), inner = holes.map(h => walls(h, [[0, 0, 0], [0, depth, 0]])), base = P.length / 3;
  for (const p of [rim, ...inner].flat()) { P.push(p.x, depth, -p.y); Nn.push(0, 1, 0); }
  for (const f of THREE.ShapeUtils.triangulateShape(rim, inner)) I.push(...f.map(k => base + k));
  const g = new THREE.BufferGeometry(); g.setIndex(I);
  g.setAttribute('position', new THREE.Float32BufferAttribute(P, 3)); g.setAttribute('normal', new THREE.Float32BufferAttribute(Nn, 3));
  g.setAttribute('uv', new THREE.Float32BufferAttribute(P.flatMap((_, i) => i % 3 ? [] : [P[i] / 2, P[i + 2] / 2]), 2));
  return g;
}

function canvas(w, h, draw) { const c = document.createElement('canvas'); c.width = w; c.height = h; draw(c.getContext('2d')); return c; }
function texture(c, aniso) { const t = new THREE.CanvasTexture(c); t.colorSpace = THREE.SRGBColorSpace; t.anisotropy = aniso; return t; }
const FONT = (px, italic) => `${italic ? 'italic 700' : '600'} ${px}px Silk, "Arial Narrow", sans-serif`;

// ---- silkscreen
const INK = '#d8d7d2';
function silkscreen(c) {
  c.scale(2.56, 2.56);
  c.fillStyle = '#1b1b1c'; c.fillRect(0, 0, W, H);
  c.fillStyle = c.strokeStyle = INK; c.textAlign = 'center'; c.textBaseline = 'middle'; c.lineWidth = 1.6;
  const t = (s, x, y, px = 17, al = 'center') => { c.font = FONT(px); c.textAlign = al; c.fillText(s, x, y); };
  const line = (...p) => { c.beginPath(); p.forEach(([x, y], i) => i ? c.lineTo(x, y) : c.moveTo(x, y)); c.stroke(); };
  const boxed = (s, x, y, w) => { c.beginPath(); c.roundRect(x - w / 2, y - 8.5, w, 17, 3); c.stroke(); t(s, x, y + .8, 14); };
  const tri = (x, y, d, s = 7) => { c.beginPath(); c.moveTo(x + d * s, y); c.lineTo(x - d * s, y - s * .75); c.lineTo(x - d * s, y + s * .75); c.fill(); };
  // back edge
  t('INPUT 1', 228, 66); t('INPUT 2', 378, 66);
  t('L', 615, 58); t('R', 716, 58); t('OUTPUT', 799, 58); line([586, 58], [606, 58]); line([624, 58], [706, 58]); line([726, 58], [766, 58]); line([832, 58], [848, 58]);
  t('PHONES', 980, 56); line([898, 56], [948, 56]); line([1012, 56], [1062, 56]);
  t('CONTROL IN', 1145, 56); t('OFF', 1222, 56, 14); t('POWER', 1268, 56); t('ON', 1312, 56, 14); line([1234, 56], [1241, 56]); line([1294, 56], [1301, 56]);
  // names
  c.font = '800 36px "Arial Black", "Helvetica Neue", Arial, sans-serif'; c.fillText('ZOOM', 272, 121, 190);
  c.save(); c.fillStyle = '#8e8e8d'; c.font = 'italic 900 62px "Arial Black", "Helvetica Neue", Arial, sans-serif'; c.fillText('R8', 1160, 130, 112); c.restore();
  c.font = FONT(20, true); c.textAlign = 'left'; c.fillText('Recorder:Sampler', 1230, 122); c.fillText('Interface:Controller', 1230, 141);
  // inputs
  line([317, 150], [309, 406]); line([466, 146], [461, 406]);
  t('1', 242, 164, 21); t('2', 390, 164, 21);
  t('GUITAR', 176, 187, 14, 'left'); t('BASS', 176, 201, 14, 'left'); t('(Hi-Z)', 176, 215, 14, 'left'); t('MIC', 242, 187, 14); t('LINE', 242, 201, 14);
  t('BUILT-IN', 290, 187, 14); t('MIC', 290, 201, 14);
  line([192, 224], [192, 236], [216, 236]); line([242, 208], [242, 216]); line([292, 208], [292, 236], [268, 236]);
  t('MIC', 343, 184, 14); t('LINE', 343, 198, 14); t('BUILT-IN', 434, 184, 14); t('MIC', 434, 198, 14);
  line([343, 206], [343, 236], [364, 236]); line([436, 206], [436, 236], [416, 236]);
  for (const x of [228, 376]) {
    t('PEAK', x - 39, 276, 14); t('GAIN', x + 13, 273, 14); t('LINE', x - 35, 391, 14); t('MIC', x + 47, 387, 14); t('ON/OFF', x + 6, 414, 14);
    c.beginPath(); c.arc(x, 338, 57, -1.15, 2.45); c.stroke();
    for (const a of [-1.15, -.45, .35, 1.1, 1.85, 2.45]) line([x + 47 * Math.cos(a), 338 + 47 * Math.sin(a)], [x + 57 * Math.cos(a), 338 + 57 * Math.sin(a)]);
    line([x - 28, 441], [x - 14, 441]);
  }
  t('PHANTOM', 540, 122, 14); t('OFF', 505, 148, 14); t('ON', 574, 147, 14); line([521, 180], [557, 180]);
  t('METRONOME', 540, 204, 14); t('OUTPUT', 495, 220, 13); t('+', 495, 232, 13); t('PHONES', 495, 244, 13); t('PHONES', 586, 224, 13); t('ONLY', 580, 237, 13);
  line([580, 246], [580, 254], [539, 254], [539, 259]); t('BALANCE', 538, 268, 14);
  c.beginPath(); c.arc(537, 333, 58, -1.3, 2.75); c.stroke();
  t('MASTER', 490, 387, 14); boxed('DIRECT', 495, 404, 48); t('CLICK', 583, 387, 14); boxed('DAW', 578, 404, 48);
  // the groove between the two halves
  c.save(); c.strokeStyle = '#111'; c.lineWidth = 3; line([140, 474], [1424, 474]); c.strokeStyle = '#4a4a4c'; c.lineWidth = 1.4; line([140, 477], [1424, 477]); c.restore();
  // right-hand keys
  ['EFFECT', 'USB', 'TOOL', 'PROJECT'].forEach((s, k) => t(s, 1145 + 83 * k, 217)); ['TEMPO', 'RHYTHM', 'TRACK', 'PAN/EQ'].forEach((s, k) => t(s, 1145 + 83 * k, 319));
  line([1100, 292], [1420, 292]);
  ['AUTO PUNCH I/O', 'A-B REPEAT', '', '', 'MARK/CLEAR'].forEach((s, k) => t(s, 1025 + 90.5 * k, 518, 14.5));
  for (const k of [0, 1, 2, 3, 4]) boxed('F' + (k + 1), 1025 + 90.5 * k, 581, 38);
  line([1170, 508], [1170, 501], [1266, 501]); line([1322, 501], [1422, 501], [1422, 508]); t('MARKER', 1294, 501, 14);
  tri(1201, 518, -1); tri(1214, 518, -1); line([1192, 512], [1192, 524]); tri(1290, 518, 1); tri(1303, 518, 1); line([1312, 512], [1312, 524]);
  line([1025, 613], [1025, 606], [1096, 606]); line([1134, 606], [1206, 606], [1206, 613]); tri(1112, 606, -1); tri(1125, 606, -1); line([1103, 600], [1103, 612]);
  ['REW', 'FF', 'STOP', 'PLAY', 'REC'].forEach((s, k) => t(s, 1025 + 90.5 * k, 688, 18));
  // channel strips
  const marks = [[656, '+12'], [682, '+6'], [697, '0'], [724, '-5'], [751, '-10'], [779, '-20'], [807, '-40'], [838, '-∞']];
  for (let n = 0; n < 9; n++) {
    const x = chan(n); line([x - 31, 540], [x - 20, 540]); t(n < 8 ? String(n + 1) : 'MASTER', x, 577, n < 8 ? 22 : 19);
    if (n === 0) for (const [y, s] of marks) t(s, x - 34, y, 14, 'right'); else for (const [y] of marks) c.fillRect(x - 51, y - (y === 697 ? 3.5 : 1.8), y === 697 ? 22 : 14, y === 697 ? 7 : 3.6);
    t(['KICK', 'SNARE', 'CLOSED HAT', 'OPEN HAT', 'CRASH', 'RIDE', 'TOM1', 'TOM2', 'REPEAT/STOP'][n], x, 926, n === 2 || n === 3 || n === 8 ? 15.5 : 18);
  }
  for (const [y, s] of marks) { t(s, chan(8) + 37, y, 15, 'left'); }
}

const LCD_FRAG = `
uniform sampler2D dots; uniform float power, contrast; varying vec2 vUv;
void main() {
  vec2 p = (vUv - .5) * vec2(247. / 236., 178. / 142.) + .5;                      // the 128 x 64 dots inside the lit area
  vec2 g = p * vec2(128., 64.), w = fwidth(g), f = fract(g), n = floor(g + .5), s = n + clamp((g - n) / w, -.5, .5);
  float on = 0.;
  if (p.x > 0. && p.x < 1. && p.y > 0. && p.y < 1.) on = texture2D(dots, vec2(s.x / 128., 1. - s.y / 64.)).r;
  vec2 e = smoothstep(vec2(0.), w + .08, f) * smoothstep(vec2(0.), w + .08, 1. - f);
  float ink = on * mix(1., e.x * e.y, .8 * clamp(1.3 - 3. * max(w.x, w.y), 0., 1.)) * clamp(.78 + (contrast - 14.) * .03, .15, .97);
  float d = length((vUv - .5) * vec2(1.1, 1.));
  vec3 lit = mix(vec3(1., .60, .002), vec3(.94, .43, .0), smoothstep(.15, .75, d));
  vec3 col = mix(vec3(.055, .05, .03), lit, power);
  gl_FragColor = vec4(mix(col, col * vec3(.10, .085, .06), ink), 1.);
  #include <colorspace_fragment>
}`;

export async function buildDevice(aniso) {
  await Promise.all([document.fonts.load(FONT(20)), document.fonts.load(FONT(20, true))]);
  const root = new THREE.Group(), hits = [], keys = {}, statusLeds = [], tick = [];
  const grain = texture(canvas(256, 256, c => { const d = c.createImageData(256, 256); for (let i = 0; i < d.data.length; i += 4) { d.data[i] = d.data[i + 1] = d.data[i + 2] = 110 + Math.random() * 90; d.data[i + 3] = 255; } c.putImageData(d, 0, 0); }), aniso);
  grain.colorSpace = THREE.NoColorSpace; grain.wrapS = grain.wrapT = THREE.RepeatWrapping;
  const fine = grain.clone(); fine.repeat.set(12, 8);
  const mat = (color, roughness = .55, o = {}) => new THREE.MeshStandardMaterial({ color, roughness, metalness: 0, ...o });
  const M = {
    shell: mat(0x0f0f10, .5, { bumpMap: grain, bumpScale: .25 }), dark: mat(0x0b0b0c, .8), key: mat(0x151516, .42), trans: mat(0x111112, .38),
    black: mat(0x0b0b0c, .42), cap: mat(0x0d0d0e, .45), red: mat(0xa82a20, .48), white: mat(0xe9e7e0, .5), grey: mat(0x3d434a, .5), rail: mat(0x0d0d0e, .42, { bumpMap: grain, bumpScale: .3 }),
  };
  const add = (g, m, parent = root, shadow = true) => { const o = new THREE.Mesh(g, m); o.castShadow = shadow; o.receiveShadow = true; parent.add(o); return o; };
  const at = (g, px, py, y) => g.translate(wx(px), y, wz(py));
  const hit = (ctl, px, py, w, h, y = .5) => { const o = new THREE.Mesh(new THREE.BoxGeometry(w / U, y, h / U)); o.position.set(wx(px), y / 2, wz(py)); o.visible = false; o.userData.ctl = ctl; root.add(o); hits.push(o); return o; };
  const label = (w, h, y, px, py, draw, o = {}, parent = root) => {       // printed or lit marking lying on a surface
    const map = texture(canvas(w * 6, h * 6, c => { c.scale(6, 6); c.translate(w / 2, h / 2); c.fillStyle = c.strokeStyle = o.ink ?? INK; c.textAlign = 'center'; c.textBaseline = 'middle'; draw(c); }), aniso);
    const m = new THREE.MeshStandardMaterial({ map, transparent: true, roughness: .5, depthWrite: false, polygonOffset: true, polygonOffsetFactor: -2 });
    const g = flat(new THREE.PlaneGeometry(w / U, h / U)); return add(at(g, px, py, y), m, parent, false);
  };

  // ---- panel plate, with real openings
  const outline = [[62, 22], [1538, 22], [1584, 1050], [16, 1050]];
  const plate = poly(outline, 46), holes = plate.holes, P = THREE.Path;
  const small = [], wide = [];                                             // [px, py, key id]
  for (let k = 0; k < 4; k++) { small.push([1145 + 83 * k, 246, 0x81 + k], [1145 + 83 * k, 349, k ? 0x86 + k : 'tempo']); }
  small.push([232, 441, 0x80], [380, 441, 0x85]);
  for (let n = 0; n < 9; n++) small.push([chan(n), 540, n < 4 ? 0x8F + n : n < 8 ? 0x95 + n : 0x9D]);
  for (let k = 0; k < 5; k++) { wide.push([1025 + 90.5 * k, 546, 74, 33, 0x8A + k], [1025 + 90.5 * k, 643, 75, 53, [0x9E, 0x9F, 0xA0, 0xA1, 0xA2][k]]); }
  for (const [x, y] of small) holes.push(rrect(x, y, 41, 41, 5, P));
  for (const [x, y, w, h] of wide) holes.push(rrect(x, y, w + 7, h + 7, 5, P));
  for (let n = 0; n < 9; n++) { holes.push(rrect(chan(n), 748, 22, 232, 4, P), rrect(chan(n), 976, 71, 67, 6, P)); }
  holes.push(circle(1214, 762, 34, P), circle(1348, 890, 121, P), circle(1089, 891, 91, P), rrect(840, 300, 330, 210, 6, P));
  for (let k = 0; k < 4; k++) holes.push(rrect(723 + 81 * k, 437, 41, 41, 5, P));
  const pg = extrude(plate, .355, .035, 3, 24).translate(0, -.355, 0);
  const pos = pg.attributes.position, uv = pg.attributes.uv;
  for (let i = 0; i < pos.count; i++) uv.setXY(i, (pos.getX(i) * U + CX) / W, 1 - (pos.getZ(i) * U + CY) / H);
  add(pg, mat(0xffffff, .52, { map: texture(canvas(4096, 2757, silkscreen), aniso), bumpMap: fine, bumpScale: .12 }));
  add(at(flat(new THREE.PlaneGeometry(14.4, 9.6)), CX, CY, -.34), M.dark, root, false);
  const lower = extrude(poly([[68, 20], [1532, 20], [1591, 1057], [9, 1057]], 50), 1.45, .14, 4, 16).translate(0, -1.72, 0);
  add(lower, M.shell);

  // ---- side rails
  for (const s of [1, -1]) {
    const X = x => s > 0 ? x : 1600 - x, pts = [[1452 + (s < 0 ? 18 : 0), 12], [1546, 12], [1574, 420], [1594, 1060], [1503 + (s < 0 ? 10 : 0), 1060], [1457 + (s < 0 ? 18 : 0), 560]].map(([x, y]) => [X(x), y]);
    if (s < 0) pts.reverse();
    add(extrude(poly(pts, 34), .54, .2, 8, 12).translate(0, -.26, 0), M.rail);
    for (let k = 0; k < 4; k++) add(at(new THREE.BoxGeometry(.045, .03, .32), X(1524 + 12 * k), 1003, .273), M.dark, root, false);
  }

  // ---- display
  const bz = poly([[634, 140], [1056, 140], [1066, 300], [1078, 467], [608, 467], [620, 300]], 26);
  bz.holes.push(rrect(843, 271, 368, 236, 10, P)); for (let k = 0; k < 4; k++) bz.holes.push(rrect(723 + 81 * k, 437, 41, 41, 5, P));
  add(extrude(bz, .2, .085, 6, 12), mat(0x121213, .45, { bumpMap: grain, bumpScale: .2 }));
  const mask = rrect(843, 271, 372, 240, 8); mask.holes.push(rrect(843, 272, 247, 178, 8, P));
  add(at(flat(new THREE.ShapeGeometry(mask)), CX, CY, .075), mat(0x2d2b2a, .4), root, false);
  const dots = new THREE.DataTexture(new Uint8Array(128 * 64), 128, 64, THREE.RedFormat); dots.minFilter = dots.magFilter = THREE.LinearFilter; dots.needsUpdate = true;
  const lcdMat = new THREE.ShaderMaterial({ uniforms: { dots: { value: dots }, power: { value: 0 }, contrast: { value: 16 } }, toneMapped: false, fragmentShader: LCD_FRAG,
    vertexShader: 'varying vec2 vUv; void main() { vUv = uv; gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.); }' });
  add(at(flat(new THREE.PlaneGeometry(2.49, 1.8)), 843, 272, .06), lcdMat, root, false);
  add(at(flat(new THREE.PlaneGeometry(3.68, 2.36)), 843, 271, .1), new THREE.MeshPhysicalMaterial({ color: 0, roughness: .12, transparent: true, opacity: .06, specularIntensity: .6 }), root, false);
  const back = new THREE.PointLight(0xffb020, 0, 4, 1.6); back.position.set(wx(843), .9, wz(272)); root.add(back);

  // ---- keys: a group per key, so it can travel
  const addKey = (id, g, m, travel, box) => { const grp = new THREE.Group(); add(g, m, grp); root.add(grp); keys[id] = { obj: grp, travel, y: 0, down: 0 }; if (box) hit({ kind: 'key', id }, ...box); return grp; };
  for (const [x, y, id] of small) addKey(id, extrude(rrect(x, y, 35, 35, 4), .42, .035).translate(0, -.29, 0), M.key, .07, [x, y, 46, 50, .25]);
  for (let k = 0; k < 4; k++) addKey(0xA3 + k, extrude(rrect(723 + 81 * k, 437, 35, 35, 4), .46, .035).translate(0, -.17, 0), M.key, .07, [723 + 81 * k, 437, 60, 54, .4]);
  const glyph = {
    0x9E: c => { for (const x of [-7, 8]) { c.beginPath(); c.moveTo(x - 7, 0); c.lineTo(x + 7, -6); c.lineTo(x + 7, 6); c.fill(); } },
    0x9F: c => { for (const x of [-8, 7]) { c.beginPath(); c.moveTo(x + 7, 0); c.lineTo(x - 7, -6); c.lineTo(x - 7, 6); c.fill(); } },
    0xA0: c => c.fillRect(-10, -9, 20, 18), 0xA1: c => { c.beginPath(); c.moveTo(11, 0); c.lineTo(-9, -10); c.lineTo(-9, 10); c.fill(); }, 0xA2: c => { c.beginPath(); c.arc(0, 0, 10, 0, 7); c.fill(); },
  };
  const lamps = {};
  for (const [x, y, w, h, id] of wide) {
    const grp = addKey(id, extrude(rrect(x, y, w, h, 5), .42, .04).translate(0, -.29, 0), id >= 0x9E ? M.trans : M.key, .07, [x, y, w + 12, h + 10, .25]);
    if (glyph[id]) { const l = label(50, 40, .133, x, y, glyph[id], { ink: id < 0xA0 ? INK : '#fff' }, grp); if (id >= 0xA0) lamps[id] = l.material; }
  }
  // ---- EXIT, cursor ring, ENTER
  const disc = (x, y, r, h, b) => extrude(circle(x, y, r), h, b, 5, 40);
  add(new THREE.RingGeometry(.33, .37, 48).rotateX(-Math.PI / 2).translate(wx(1214), .004, wz(762)), M.dark, root, false);
  label(56, 26, .165, 1214, 762, c => { c.font = FONT(17); c.fillText('EXIT', 0, 1); }, {}, addKey(0x93, disc(1214, 762, 30, .46, .07).translate(0, -.3, 0), M.trans, .07, [1214, 762, 74, 74, .3]));
  const ringPts = [[.93, 0], [.95, .1], [1.0, .17], [1.07, .17], [1.13, .1], [1.17, 0]].map(([x, y]) => new THREE.Vector2(x, y));
  add(at(new THREE.LatheGeometry(ringPts, 96), 1089, 891, -.005), M.black);
  [[0x94, 90], [0x97, 180], [0x95, 270], [0x96, 0]].forEach(([id, deg]) => {
    const s = new THREE.Shape(), a = deg * Math.PI / 180, R = .88, r = .455, g = .055, cx = wx(1089), cy = -wz(891);   // a quarter ring with parallel gaps
    const A = Math.PI / 4 - Math.asin(g / R), B = Math.PI / 4 - Math.asin(g / r);
    s.absarc(cx, cy, R, a - A, a + A); s.absarc(cx, cy, r, a + B, a - B, true); s.closePath();
    const grp = addKey(id, extrude(s, .46, .05, 4, 24).translate(0, -.3, 0), M.trans, .07);
    label(24, 24, .163, 1089 + 67 * Math.cos(a), 891 - 67 * Math.sin(a), c => { c.rotate(-a); c.beginPath(); c.moveTo(8, 0); c.lineTo(-6, -7); c.lineTo(-6, 7); c.fill(); }, {}, grp);
    const m = grp.children[0]; m.userData.ctl = { kind: 'key', id }; hits.push(m);
  });
  label(64, 26, .195, 1089, 891, c => { c.font = FONT(18); c.fillText('ENTER', 0, 1); }, {}, addKey(0x98, disc(1089, 891, 37, .5, .07).translate(0, -.31, 0), M.trans, .07, [1089, 891, 76, 76, .3]));

  // ---- jog wheel: a turned disc with two finger dimples, in a rim with grip notches
  add(at(new THREE.LatheGeometry([[1.12, -.3], [1.12, .03], [1.15, .07], [1.2, .07], [1.24, 0]].map(p => new THREE.Vector2(...p)), 96), 1348, 890, 0), M.black);
  const wheel = new THREE.Group(); wheel.position.set(wx(1348), 0, wz(890)); root.add(wheel);
  const dimples = [[.39, -.43, .35], [-.28, .57, .32]];
  const top = []; for (let k = 0; k <= 60; k++) top.push([k / 60 * .99, .2]); top.push([1.02, .185], [1.04, .15], [1.045, -.3]);
  const wg = new THREE.LatheGeometry(top.map(p => new THREE.Vector2(...p)), 256), wp = wg.attributes.position;
  for (let i = 0; i < wp.count; i++) {
    const x = wp.getX(i), z = wp.getZ(i), r = Math.hypot(x, z); let y = wp.getY(i);
    if (r < 1) for (const [dx, dz, dr] of dimples) { const d = Math.hypot(x - dx, z - dz) / dr; if (d < 1.12) y -= .15 * Math.pow(.5 + .5 * Math.cos(Math.PI * d / 1.12), .8); }
    else if (y < .19) { const n = 1 - .018 * (Math.sin(Math.atan2(z, x) * 72) > 0 ? 1 : 0); wp.setX(i, x * n); wp.setZ(i, z * n); }
    wp.setY(i, y);
  }
  wg.computeVertexNormals(); add(wg, mat(0x0e0e0f, .38, { side: THREE.DoubleSide }), wheel);
  hit({ kind: 'wheel' }, 1348, 890, 212, 212, .22);

  // ---- faders: a ribbed cap, dished along its length
  const prof = new THREE.Shape(), L = .64, top0 = u => .34 + .16 * (u / L) ** 2; prof.moveTo(-L, 0); prof.lineTo(-L + .02, top0(L));
  for (let k = 0; k < 24; k++) { const u = -L + .05 + k * (2 * L - .1) / 24, w = (2 * L - .1) / 24, y = top0(u + w / 2); if (Math.abs(u + w / 2) < .06) { prof.lineTo(u, y); prof.lineTo(u + w, y); } else { prof.lineTo(u + w * .1, y - .035); prof.lineTo(u + w * .35, y); prof.lineTo(u + w * .75, y); prof.lineTo(u + w * .95, y - .035); } }
  prof.lineTo(L - .02, top0(L)); prof.lineTo(L, 0); prof.closePath();
  const capG = new THREE.ExtrudeGeometry(prof, { depth: .54, bevelThickness: .03, bevelSize: .03, bevelOffset: -.03, bevelSegments: 2 }).translate(0, 0, -.27).applyMatrix4(new THREE.Matrix4().makeBasis(new THREE.Vector3(0, 0, 1), new THREE.Vector3(0, 1, 0), new THREE.Vector3(-1, 0, 0)));
  const lineG = new THREE.BoxGeometry(.6, .34, .045).translate(0, .185, 0), stemG = new THREE.BoxGeometry(.1, .5, .3).translate(0, -.1, 0);
  const faders = [];
  for (let n = 0; n < 9; n++) {
    const f = new THREE.Group(); add(capG, n < 8 ? M.cap : M.red, f); add(lineG, M.white, f, false); add(stemG, M.dark, f, false);
    f.position.set(wx(chan(n)), .06, wz(FADER_BOTTOM)); root.add(f); faders.push(f);
    const h = hit({ kind: 'fader', n }, chan(n), 748, 74, 130, .55); root.remove(h); f.add(h); h.position.set(0, .25, 0);
  }

  // ---- pads
  const pads = [];
  for (let n = 0; n < 9; n++) {
    const m = mat(0xa9a9a5, .6, { emissive: 0xffa030, emissiveIntensity: 0 }), id = n < 8 ? 'pad' + (n + 1) : 0xA7;
    addKey(id, extrude(rrect(chan(n), 976, 65, 61, 7), .46, .05, 4).translate(0, -.3, 0), m, .06);
    hit(n < 8 ? { kind: 'pad', n: n + 1, x: wx(chan(n)), z: wz(976) } : { kind: 'key', id }, chan(n), 976, 74, 70, .25); pads.push(m);
  }

  // ---- LEDs, each with a soft halo on the panel
  const haloT = texture(canvas(64, 64, c => { const g = c.createRadialGradient(32, 32, 3, 32, 32, 32); g.addColorStop(0, 'rgba(255,255,255,.8)'); g.addColorStop(.35, 'rgba(255,255,255,.22)'); g.addColorStop(1, 'rgba(255,255,255,0)'); c.fillStyle = g; c.fillRect(0, 0, 64, 64); }), 1);
  const domeG = new THREE.SphereGeometry(.088, 24, 12, 0, Math.PI * 2, 0, Math.PI / 2).scale(1, .75, 1);
  const led = (px, py, off) => {
    add(at(new THREE.RingGeometry(.086, .108, 32).rotateX(-Math.PI / 2), px, py, .004), M.dark, root, false);
    const m = mat(off, .25), h = new THREE.MeshBasicMaterial({ map: haloT, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, toneMapped: false });
    add(at(domeG.clone(), px, py, 0), m, root, false); const halo = add(at(flat(new THREE.PlaneGeometry(.75, .75)), px, py, .075), h, root, false); halo.visible = false; halo.receiveShadow = false;
    return color => { m.color.set(color ? 0x000000 : off); m.emissive.set(color || 0); m.emissiveIntensity = 1; m.toneMapped = !color; halo.visible = !!color; if (color) h.color.set(color); };
  };
  for (let n = 0; n < 9; n++) statusLeds.push(led(chan(n) - 40, 540, 0x8a8a84));
  const RED0 = 0x5a1410, leds = { onoff1: led(190, 441, RED0), onoff2: led(338, 441, RED0), peak1: led(189, 294, RED0), peak2: led(337, 294, RED0), tempo: led(1102, 351, RED0) };

  // ---- input controls (decoration: they are analogue, the software never sees them)
  const knob = (px, py, r, m, a) => {
    const g = new THREE.Group(), s = new THREE.Shape(), N = 40; g.position.set(wx(px), 0, wz(py)); root.add(g);
    for (let k = 0; k <= N * 4; k++) { const t = k / (N * 4) * Math.PI * 2, q = r / U * (k % 4 < 2 ? 1 : .955); k ? s.lineTo(q * Math.cos(t), q * Math.sin(t)) : s.moveTo(q, 0); }
    add(flat(new THREE.ExtrudeGeometry(s, { depth: .33, bevelThickness: .05, bevelSize: .05, bevelOffset: -.05, bevelSegments: 3 })), m, g); add(new THREE.CylinderGeometry(r / U + .02, r / U + .05, .1, 48).translate(0, .05, 0), m, g);
    add(new THREE.BoxGeometry(.045, .02, r / U * .8).translate(0, .382, -r / U * .45), M.white, g, false); g.rotation.y = a;
  };
  knob(228, 338, 38, M.black, -.35); knob(376, 338, 38, M.black, .3); knob(537, 333, 43, M.grey, -1.25);
  for (const [x, y, d, m] of [[242, 236, 0, M.black], [390, 236, 0, M.black], [539, 148, -6, M.black], [539, 232, 0, M.grey]]) {
    add(at(flat(new THREE.ShapeGeometry(rrect(800, 538, 42, 25, 12))), x, y, .004), M.dark, root, false); add(at(new THREE.CylinderGeometry(.12, .13, .12, 32), x + d, y, .06), m); add(at(new THREE.SphereGeometry(.12, 24, 8, 0, 7, 0, 1.6).scale(1, .35, 1), x + d, y, .12), m);
  }

  // ---- back edge: sockets, and the power switch (made reachable from above)
  for (const [x, r] of [[228, .5], [378, .5]]) { add(new THREE.CylinderGeometry(r, r, .3, 40).rotateX(Math.PI / 2).translate(wx(x), -.72, wz(8)), M.black); }
  for (const x of [615, 716, 980, 1145]) add(new THREE.CylinderGeometry(.17, .17, .22, 6).rotateX(Math.PI / 2).translate(wx(x), -.7, wz(6)), mat(0x8d8a82, .35, { metalness: .9 }));
  add(at(flat(new THREE.ShapeGeometry(rrect(800, 538, 66, 20, 6))), 1268, 33, .004), M.dark, root, false);
  const sw = add(extrude(rrect(800, 538, 26, 15, 3), .2, .03), M.white); sw.position.set(wx(1268), 0, wz(33)); hit({ kind: 'power' }, 1268, 38, 110, 46, .3);

  // ---- state from the server
  const GREEN = 0x28ff3c, ORANGE = 0xff8a10, RED = 0xff2010;
  let powerX = -.18; sw.position.x = wx(1268) + powerX;
  tick.push(() => { const to = wx(1268) + powerX, d = to - sw.position.x; if (Math.abs(d) < .002) { sw.position.x = to; return false; } sw.position.x += d * .3; return true; });
  tick.push(() => { let busy = false; for (const id in keys) { const k = keys[id], to = k.down ? -k.travel : 0, d = to - k.y; if (!d) continue; k.y = Math.abs(d) < .002 ? to : k.y + d * .45; k.obj.position.y = k.y; busy = true; } return busy; });
  const setLamp = (id, color, on) => { const m = lamps[id]; m.color.set(on ? 0x000000 : 0x303032); m.emissive.set(on ? color : 0); m.emissiveIntensity = 1; m.toneMapped = !on; };
  const api = {
    root, hits, keys, faders, wheel,
    animate: () => tick.map(f => f()).some(Boolean),
    setFader(n, v) { const z = wz(FADER_BOTTOM - v / 127 * (FADER_BOTTOM - FADER_TOP)); if (faders[n].position.z === z) return; faders[n].position.z = z; },
    setLcd(bytes, contrast) { const d = dots.image.data; for (let y = 0; y < 64; y++) for (let x = 0; x < 128; x++) d[y * 128 + x] = bytes[(y >> 3) * 128 + x] >> (y & 7) & 1 ? 255 : 0; dots.needsUpdate = true; lcdMat.uniforms.contrast.value = contrast; },
    setPanel({ power, leds: b, pads: p, gpio }) {
      lcdMat.uniforms.power.value = power; back.intensity = power ? 1.1 : 0; powerX = power ? .18 : -.18;
      for (let n = 0; n < 9; n++) { const bit = n >> 2, k = (n & 3) * 2, r = power && b[k] >> bit & 1, g = power && b[k + 1] >> bit & 1; statusLeds[n](r && g ? ORANGE : r ? RED : g ? GREEN : 0); }
      const x = k => power && b[k] >> 2 & 1; setLamp(0xA1, GREEN, x(2)); setLamp(0xA0, GREEN, x(3)); setLamp(0xA2, RED, x(4)); leds.onoff1(x(5) ? RED : 0); leds.onoff2(x(6) ? RED : 0);
      leds.tempo(power && gpio & 1 ? RED : 0); leds.peak1(power && gpio & 2 ? RED : 0); leds.peak2(power && gpio & 4 ? RED : 0);
      for (let k = 0; k < 8; k++) pads[k].emissiveIntensity = power && p >> k & 1 ? .9 : 0;
    },
  };
  api.setPanel({ power: 0, leds: new Uint8Array(8), pads: 0, gpio: 0 });
  return api;
}
