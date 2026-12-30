// R8 viewer: draws what the emulator sends and sends back what the hands do. No emulation happens here.
import * as THREE from 'three';
import { OrbitControls } from 'three/addons/OrbitControls.js';
import { RoomEnvironment } from 'three/addons/RoomEnvironment.js';
import { buildDevice, FADER_TOP, FADER_BOTTOM } from './device.js';
import { FONT6 } from './font6.js';
import * as audio from './audio.js';
import { slowLcd } from './slowlcd.js';

const $ = id => document.getElementById(id), canvas = $('view');

// ---------------------------------------------------------------- state and connection
const r8 = window.r8 = { lcd: new Uint8Array(1024), leds: new Uint8Array(8), pads: 0, gpio: 0, faders: new Uint8Array(9), power: 0, contrast: 16, serial: '', status: { speed: 0, fault: null, usb: 'off' }, connected: false };
let ws, retry = 250, dev, slow = true;
const screen = slowLcd();
function connect() {
  ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/ws`); ws.binaryType = 'arraybuffer';
  ws.onopen = () => { retry = 250; r8.connected = true; showStatus(); };
  ws.onclose = () => { r8.connected = false; releaseAll(); showStatus(); setTimeout(connect, retry); retry = Math.min(retry * 1.6, 4000); };
  const last = []; ws.onmessage = ({ data }) => {
    if (typeof data === 'string') { r8.status = JSON.parse(data); showStatus(); return; }
    const b = new Uint8Array(data), first = !last[b[0]];
    if (b[0] < 3) { if (last[b[0]]?.every((v, i) => v === b[i])) return; last[b[0]] = b; }      // nothing new to draw
    if (b[0] === 1) { r8.contrast = b[1]; r8.lcd.set(b.subarray(2, 1026)); screen.show(r8.lcd, performance.now(), first || !slow); invalidate(); }
    else if (b[0] === 2) {
      r8.power = b[1]; r8.leds = b.slice(2, 10); r8.pads = b[10]; r8.gpio = b[11]; r8.faders = b.slice(12, 21); applyPanel(); showStatus();
    } else if (b[0] === 3) audio.play(b[2] | b[3] << 8, new Int16Array(data.slice(4)));
    else if (b[0] === 4) serialIn(new TextDecoder('latin1').decode(b.subarray(1)));
  };
}
const send = r8.send = o => { if (ws?.readyState === 1) ws.send(o instanceof Uint8Array ? o : JSON.stringify(o)); };
r8.press = (id, ms = 60) => new Promise(done => { key(id, true); setTimeout(() => { key(id, false); done(); }, ms); });
const glyphs = new Map(); for (let k = 0; k < 95; k++) glyphs.set(FONT6.slice(k * 12, k * 12 + 12), String.fromCharCode(32 + k));
Object.defineProperty(r8, 'lcdText', { get() {                      // 8 rows of 21 characters; '#' where it is not text
  return Array.from({ length: 8 }, (_, r) => Array.from({ length: 21 }, (_, c) => {
    const g = r8.lcd.subarray(r * 128 + c * 6, r * 128 + c * 6 + 6), hex = x => Array.from(g, v => (v ^ x).toString(16).padStart(2, '0')).join('');
    return glyphs.get(hex(0)) ?? glyphs.get(hex(255)) ?? '#';
  }).join('').trimEnd()).join('\n');
} });
Object.defineProperty(r8, 'panel', { get() { screen.advance(performance.now()); return Uint8Array.from(screen.level, v => Math.round(v * 255)); } });   // what the eye sees: darkness 0..255 at [y * 128 + x]
function showStatus() {
  const s = r8.status, el = $('status'), usb = { connected: ', USB connected', open: ', USB console open' }[s.usb] ?? '';
  el.dataset.s = !r8.connected ? 'wait' : s.fault ? 'bad' : 'ok';
  $('statustext').textContent = !r8.connected ? 'Connecting to the emulator' : s.fault ? 'Stopped: ' + s.fault : !r8.power ? 'Power is off. Slide POWER, top right' : `Running at ${Math.round(s.speed * 100)}%${usb}`;
}

// ---------------------------------------------------------------- scene
const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, alpha: true });
renderer.toneMapping = THREE.NeutralToneMapping; renderer.toneMappingExposure = 1.05;
renderer.shadowMap.enabled = true; renderer.shadowMap.type = THREE.PCFShadowMap; renderer.shadowMap.autoUpdate = false;
const scene = new THREE.Scene(), camera = new THREE.PerspectiveCamera(17, 1, 5, 200);
const pm = new THREE.PMREMGenerator(renderer); scene.environment = pm.fromScene(new RoomEnvironment(), .03).texture; scene.environmentIntensity = .4;
const sun = new THREE.DirectionalLight(0xfff4e4, 2.3); sun.position.set(-9, 14, -6); sun.castShadow = true; sun.shadow.mapSize.set(4096, 4096); sun.shadow.radius = 3.5; sun.shadow.bias = -.0004; sun.shadow.normalBias = .012;
Object.assign(sun.shadow.camera, { left: -11, right: 11, top: 9, bottom: -9, near: 2, far: 32 }); scene.add(sun);
const fill = new THREE.DirectionalLight(0xdfe8ff, .7); fill.position.set(8, 9, 9); scene.add(fill);
const soft = document.createElement('canvas'); soft.width = 1024; soft.height = 768;                  // the shadow the body rests in
const sc = soft.getContext('2d'); for (const [blur, a] of [[24, .55], [110, .5]]) { sc.shadowColor = `rgba(0,0,0,${a})`; sc.shadowBlur = blur; sc.shadowOffsetX = 2000; sc.fillRect(-1788, 180, 624, 420); }
const ground = new THREE.Mesh(new THREE.PlaneGeometry(1024 * 15.8 / 624, 768 * 15.8 / 624).rotateX(-Math.PI / 2), new THREE.MeshBasicMaterial({ map: new THREE.CanvasTexture(soft), transparent: true, depthWrite: false, toneMapped: false }));
ground.position.set(.25, -1.73, .35); scene.add(ground);

let queued = false, moved = true;
function invalidate(shadows) { if (shadows) moved = true; if (!queued) { queued = true; requestAnimationFrame(frame); } }
function frame() {
  queued = false;
  const busy = dev?.animate(); if (busy) moved = true;
  const fading = screen.advance(performance.now()); dev?.setLcd(screen.level, r8.contrast);
  controls.update();
  if (moved) { renderer.shadowMap.needsUpdate = true; moved = false; }
  renderer.render(scene, camera);
  if (busy || fading) invalidate();
}
function fit() {                                                     // whole device in view, seen from the player's side
  const portrait = camera.aspect < 1, t = Math.tan(camera.fov * Math.PI / 360), d = Math.max(16.9 / (2 * t * camera.aspect), 12.2 / (2 * t));
  controls.maxDistance = d * 1.5; controls.minDistance = 7; controls.target.set(0, 0, portrait ? 0 : .25);
  camera.position.setFromSphericalCoords(d, .3, 0).add(controls.target); controls.update(); invalidate();
}
function resize() { const w = innerWidth, h = innerHeight; renderer.setPixelRatio(Math.min(devicePixelRatio, 2)); renderer.setSize(w, h, false); camera.aspect = w / h; camera.updateProjectionMatrix(); invalidate(); }

// ---------------------------------------------------------------- hands on the device (registered before the orbit controls)
const ray = new THREE.Raycaster(), held = new Map(), keyCount = {}, plane = new THREE.Plane(new THREE.Vector3(0, 1, 0), 0);
function aim(e) { ray.setFromCamera(new THREE.Vector2(e.clientX / innerWidth * 2 - 1, 1 - e.clientY / innerHeight * 2), camera); return ray; }
const pick = e => dev && aim(e).intersectObjects(dev.hits, false)[0];
const onPlane = (e, y) => { plane.constant = -y; return aim(e).ray.intersectPlane(plane, new THREE.Vector3()); };
function key(id, down) {                                             // several fingers or keys may hold the same button
  const n = keyCount[id] = Math.max(0, (keyCount[id] ?? 0) + (down ? 1 : -1));
  if (down ? n !== 1 : n !== 0) return;
  send(id === 'tempo' ? { t: 'tempo', down } : { t: 'key', id, down }); travel(id, down);
}
function pad(n, v) { send({ t: 'pad', n, v }); travel('pad' + n, v > 0); }
function travel(id, down) { const k = dev?.keys[id]; if (k) { k.down = down; invalidate(true); } }
function wheel(d) { if (!d) return; send({ t: 'wheel', d }); dev.wheel.rotation.y -= d * Math.PI / 12; invalidate(true); }
function applyPanel() {
  if (!dev) return;
  const dragging = new Set([...held.values()].filter(h => h.kind === 'fader').map(h => h.n));
  dev.setPanel(r8); r8.faders.forEach((v, n) => { if (!dragging.has(n)) dev.setFader(n, v); }); invalidate(true);
}
function release(id) {
  const h = held.get(id); if (!h) return; held.delete(id);
  if (h.kind === 'key') key(h.id, false); else if (h.kind === 'pad') pad(h.n, 0);
}
function releaseAll() { for (const id of [...held.keys()]) release(id); }

canvas.addEventListener('pointerdown', e => {
  soundOnGesture(); document.activeElement?.blur?.();
  if (e.button) return;
  const p = pick(e); if (!p) return;
  e.stopImmediatePropagation(); e.preventDefault(); canvas.setPointerCapture(e.pointerId);
  const c = p.object.userData.ctl, h = { ...c };
  if (c.kind === 'key') key(c.id, true);
  else if (c.kind === 'pad') { const d = Math.max(Math.abs(p.point.x - c.x), Math.abs(p.point.z - c.z)) / .33; pad(c.n, Math.round(118 - 95 * Math.min(1, d))); }
  else if (c.kind === 'power') send({ t: 'power', on: !r8.power });
  else if (c.kind === 'fader') { h.y = p.point.y; h.z = onPlane(e, h.y).z; h.v = r8.faders[c.n]; h.last = h.v; }
  else if (c.kind === 'wheel') { h.a = angle(e); h.acc = 0; }
  held.set(e.pointerId, h);
});
const angle = e => { const p = onPlane(e, .2), w = dev.wheel.position; return Math.atan2(p.z - w.z, p.x - w.x); };
canvas.addEventListener('pointermove', e => {
  const h = held.get(e.pointerId);
  if (!h) { if (e.pointerType === 'mouse' && !e.buttons) canvas.style.cursor = pick(e) ? 'pointer' : 'grab'; return; }
  e.stopImmediatePropagation();
  if (h.kind === 'fader') {
    const v = Math.max(0, Math.min(127, Math.round(h.v + (h.z - onPlane(e, h.y).z) * 100 / (FADER_BOTTOM - FADER_TOP) * 127)));
    if (v !== h.last) { h.last = v; send({ t: 'fader', n: h.n, v }); dev.setFader(h.n, v); invalidate(true); }
  } else if (h.kind === 'wheel') {
    const a = angle(e); let d = a - h.a; if (d > Math.PI) d -= 2 * Math.PI; if (d < -Math.PI) d += 2 * Math.PI;
    h.a = a; h.acc += d * 12 / Math.PI; const n = Math.trunc(h.acc); h.acc -= n; wheel(n);
  }
});
for (const t of ['pointerup', 'pointercancel', 'lostpointercapture']) canvas.addEventListener(t, e => { if (held.has(e.pointerId)) { if (t !== 'lostpointercapture') e.stopImmediatePropagation(); release(e.pointerId); applyPanel(); } });
let scroll = 0;
canvas.addEventListener('wheel', e => {
  if (pick(e)?.object.userData.ctl.kind !== 'wheel') return;
  e.preventDefault(); e.stopImmediatePropagation();
  scroll += e.deltaMode ? e.deltaY * 30 : e.deltaY; const n = Math.trunc(scroll / 30); scroll -= n * 30; wheel(Math.max(-8, Math.min(8, n)));
}, { passive: false });
canvas.addEventListener('contextmenu', e => e.preventDefault());

const controls = new OrbitControls(camera, canvas);
Object.assign(controls, { minPolarAngle: 0.02, maxPolarAngle: 1.15, minAzimuthAngle: -.7, maxAzimuthAngle: .7, rotateSpeed: .5, screenSpacePanning: false, zoomToCursor: true });
controls.addEventListener('change', () => {
  const t = controls.target, x = THREE.MathUtils.clamp(t.x, -7, 7), z = THREE.MathUtils.clamp(t.z, -4.5, 4.5);
  camera.position.x += x - t.x; camera.position.z += z - t.z; camera.position.y -= t.y; t.set(x, 0, z); invalidate();
});

// ---------------------------------------------------------------- keyboard
const K = (codes, id, keyName, what) => ({ codes, id, keyName, what });
const MAP = [
  K(['ArrowUp'], 0x94, '↑ ↓ ← →', 'Cursor'), K(['ArrowDown'], 0x95), K(['ArrowRight'], 0x96), K(['ArrowLeft'], 0x97),
  K(['Enter'], 0x98, 'Enter', 'ENTER'), K(['Escape', 'Backspace'], 0x93, 'Esc', 'EXIT'),
  K(['BracketLeft'], 'w-', '[ ]', 'Wheel back / forward'), K(['BracketRight'], 'w+'),
  K(['Space'], 0xA1, 'Space', 'PLAY'), K(['KeyS'], 0xA0, 'S', 'STOP'), K(['KeyR'], 0xA2, 'R', 'REC'), K(['Comma'], 0x9E, ', .', 'REW / FF'), K(['Period'], 0x9F),
  K(['KeyZ'], 0xA3, 'Z X C V', 'Keys under the screen'), K(['KeyX'], 0xA4), K(['KeyC'], 0xA5), K(['KeyV'], 0xA6),
  K(['F1'], 0x8A, 'F1 – F5', 'F1 – F5'), K(['F2'], 0x8B), K(['F3'], 0x8C), K(['F4'], 0x8D), K(['F5'], 0x8E),
  K(['KeyE'], 0x81, 'E U O P', 'EFFECT, USB, TOOL, PROJECT'), K(['KeyU'], 0x82), K(['KeyO'], 0x83), K(['KeyP'], 0x84),
  K(['KeyT'], 'tempo', 'T Y K N', 'TEMPO, RHYTHM, TRACK, PAN/EQ'), K(['KeyY'], 0x87), K(['KeyK'], 0x88), K(['KeyN'], 0x89),
];
const byCode = Object.fromEntries(MAP.flatMap(m => m.codes.map(c => [c, m.id])));
$('h-list').innerHTML = [...MAP.filter(m => m.keyName).map(m => [m.keyName, m.what]), ['1 – 8', 'Pads'], ['9', 'REPEAT/STOP'], ['Shift 1 – 9', 'Status keys, MASTER'], ['?', 'This list']].map(([k, w]) => `<dt>${k}</dt><dd>${w}</dd>`).join('');
addEventListener('keydown', e => {
  if (e.target.closest?.('input, button') || e.metaKey || e.ctrlKey || e.altKey) return;
  if (e.key === '?') { toggle('help', 'b-help'); return; }
  const d = /^Digit([1-9])$/.exec(e.code)?.[1], id = d ? (e.shiftKey ? [0x8F, 0x90, 0x91, 0x92, 0x99, 0x9A, 0x9B, 0x9C, 0x9D][d - 1] : d === '9' ? 0xA7 : 'pad') : byCode[e.code];
  if (id === undefined) return;
  e.preventDefault(); soundOnGesture();
  if (id === 'w-' || id === 'w+') { wheel(id === 'w+' ? 1 : -1); return; }
  if (e.repeat || held.has(e.code)) return;
  if (id === 'pad') { held.set(e.code, { kind: 'pad', n: +d }); pad(+d, 90); } else { held.set(e.code, { kind: 'key', id }); key(id, true); }
});
addEventListener('keyup', e => release(e.code)); addEventListener('blur', releaseAll);

// ---------------------------------------------------------------- sound, console, small controls
let sound = false, touched = false, micOn = false;
async function setSound(on) {
  sound = on; const b = $('b-sound');
  if (!audio.available()) { b.textContent = 'Sound needs localhost or https'; b.disabled = $('b-mic').disabled = true; return; }
  b.setAttribute('aria-pressed', on); b.textContent = on ? 'Sound on' : 'Sound off';
  await audio.setVolume(on ? +$('volume').value : 0);
}
addEventListener('pointerup', audio.resume);                         // touch counts as a gesture only when it ends
function soundOnGesture() { if (!touched) { touched = true; setSound(true); } }
$('b-sound').onclick = () => { touched = true; setSound(!sound); };
$('volume').oninput = () => { touched = true; setSound(true); };
$('b-mic').onclick = async () => {
  const b = $('b-mic');
  try { await audio.setMic(!micOn, send); micOn = !micOn; b.textContent = micOn ? 'Input on' : 'Input off'; b.setAttribute('aria-pressed', micOn); }
  catch (e) { b.textContent = e.name === 'NotAllowedError' ? 'Input blocked by the browser' : 'No audio input'; }
};
function toggle(id, button, show = $(id).hidden) { $(id).hidden = !show; $(button).setAttribute('aria-pressed', show); if (show && id === 'serial') { $('s-out').scrollTop = 1e9; $('s-in').focus(); } }
$('b-serial').onclick = () => toggle('serial', 'b-serial'); $('s-close').onclick = () => toggle('serial', 'b-serial', false);
$('b-help').onclick = () => toggle('help', 'b-help'); $('h-close').onclick = () => toggle('help', 'b-help', false);
$('b-view').onclick = fit;
$('b-lcd').onclick = () => { slow = !slow; $('b-lcd').textContent = slow ? 'Slow LCD on' : 'Slow LCD off'; $('b-lcd').setAttribute('aria-pressed', slow); screen.show(r8.lcd, performance.now(), !slow); invalidate(); };
let shown = '';
function serialIn(s) {
  r8.serial = (r8.serial + s).slice(-200000);
  for (const ch of s) { if (ch === '\b') shown = shown.slice(0, -1); else if (ch === '\n' || ch >= ' ') shown += ch; }
  shown = shown.slice(-60000); const o = $('s-out'), end = o.scrollHeight - o.scrollTop - o.clientHeight < 30; o.textContent = shown; if (end) o.scrollTop = o.scrollHeight;
}
$('s-form').onsubmit = e => { e.preventDefault(); send({ t: 'serial', s: $('s-in').value + '\r' }); $('s-in').value = ''; };
$('s-break').onclick = () => send({ t: 'serial', s: '\x03' }); $('s-clear').onclick = () => { shown = ''; $('s-out').textContent = ''; };

// ---------------------------------------------------------------- go
connect(); resize(); addEventListener('resize', resize);
buildDevice(renderer.capabilities.getMaxAnisotropy()).then(d => { dev = d; scene.add(d.root); applyPanel(); fit(); r8.ready = true; });
Object.defineProperty(r8, 'frames', { get: () => renderer.info.render.frame });
// Page position of a point of the model, for tests.
r8.project = (x, y, z) => { const v = new THREE.Vector3(x, y, z).project(camera); return [(v.x + 1) / 2 * innerWidth, (1 - v.y) / 2 * innerHeight]; };
