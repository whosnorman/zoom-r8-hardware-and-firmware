// Drives the viewer in headless Chrome against viewer-mock.ts and checks what it sends and draws.
//   bun test/viewer-check.ts <folder for screenshots>       (Bun fetches playwright-core itself; needs Google Chrome)
import { chromium } from "playwright-core";
import { join } from "node:path";
const out = process.argv[2] ?? ".", port = 8123, url = `http://localhost:${port}`;
const mock = Bun.spawn(["bun", join(import.meta.dir, "viewer-mock.ts"), String(port)], { stdout: "pipe" });
await mock.stdout.getReader().read();
let failures = 0;
const check = (name: string, ok: boolean, got?: unknown) => { if (!ok) failures++; console.log(ok ? "ok  " : "FAIL", name, ok ? "" : JSON.stringify(got)); };
const log = async () => await (await fetch(url + "/log")).json() as any[];
const browser = await chromium.launch({ channel: "chrome", args: ["--use-angle=metal", "--use-fake-ui-for-media-stream", "--use-fake-device-for-media-stream"] });
const errors: string[] = [];
async function open(o: object) {
  const p = await (await browser.newContext(o)).newPage();
  await p.addInitScript(() => {                                  // listen in on whatever reaches the speakers
    const connect = AudioNode.prototype.connect as any;
    AudioNode.prototype.connect = function (to: any, ...a: any[]) { if (to instanceof AudioDestinationNode) connect.call(this, (window as any).tap = new AnalyserNode(this.context, { fftSize: 32768 })); return connect.call(this, to, ...a); } as any;
  });
  p.on("pageerror", e => errors.push(String(e))); p.on("console", m => { if (["error", "warning"].includes(m.type())) errors.push(m.text()); });
  await p.goto(url); await p.waitForFunction("window.r8?.ready"); await p.waitForTimeout(500); return p;
}
const w = (px: number, py: number, y = 0.12) => [(px - 800) / 100, y, (py - 538) / 100];          // photo pixels -> model
try {
  const p = await open({ viewport: { width: 1600, height: 1000 } });
  const at = (px: number, py: number, y?: number) => p.evaluate(v => (window as any).r8.project(...v), w(px, py, y)) as Promise<[number, number]>;
  const during = async (f: () => Promise<unknown>) => { const n = (await log()).length; await f(); await p.waitForTimeout(80); return (await log()).slice(n); };
  await p.screenshot({ path: join(out, "viewer-main.png") });
  check("lcdText", (await p.evaluate("r8.lcdText")).startsWith("FORTH CONFIGURED\n"), await p.evaluate("r8.lcdText"));
  check("serial", (await p.evaluate("r8.serial")).includes("R8 Forth"));

  const strip = (n: number) => 184 + 88.6 * n, keys: Record<string, [number, number]> = {
    0x80: [232, 441], 0x85: [380, 441], 0x81: [1145, 246], 0x82: [1228, 246], 0x83: [1311, 246], 0x84: [1394, 246], tempo: [1145, 349], 0x87: [1228, 349], 0x88: [1311, 349], 0x89: [1394, 349],
    0x93: [1214, 762], 0x94: [1089, 824], 0x95: [1089, 958], 0x96: [1156, 891], 0x97: [1022, 891], 0x98: [1089, 891], 0xA7: [strip(8), 976],
  };
  [0x8F, 0x90, 0x91, 0x92, 0x99, 0x9A, 0x9B, 0x9C, 0x9D].forEach((id, n) => keys[id] = [strip(n), 540]);
  for (let k = 0; k < 5; k++) { keys[0x8A + k] = [1025 + 90.5 * k, 546]; keys[0x9E + k] = [1025 + 90.5 * k, 643]; if (k < 4) keys[0xA3 + k] = [723 + 81 * k, 437]; }
  const bad: unknown[] = [];
  for (const [id, xy] of Object.entries(keys)) {
    const got = await during(async () => { await p.mouse.move(...await at(...xy)); await p.mouse.down(); await p.mouse.move(700, 20); await p.mouse.up(); });
    const want = [true, false].map(down => id === "tempo" ? { t: "tempo", down } : { t: "key", id: +id, down });
    if (JSON.stringify(got) !== JSON.stringify(want)) bad.push([(+id).toString(16), got]);
  }
  check(`${Object.keys(keys).length} keys send down, then up when released elsewhere`, !bad.length, bad);

  for (let n = 1; n <= 8; n++) {
    const got = await during(async () => { await p.mouse.move(...await at(strip(n - 1), 976)); await p.mouse.down(); await p.mouse.up(); });
    check(`pad ${n}`, got.length === 2 && got[0].t === "pad" && got[0].n === n && got[0].v > 90 && got[1].v === 0, got);
  }
  const soft = await during(async () => { await p.mouse.move(...await at(strip(0) - 26, 976)); await p.mouse.down(); await p.mouse.up(); });
  check("pad edge is softer", soft[0]?.v > 0 && soft[0]?.v < 60, soft);

  for (const n of [1, 8]) {
    const v0 = await p.evaluate(k => (window as any).r8.faders[k], n), y = 838 - v0 / 127 * 180;
    const got = await during(async () => { await p.mouse.move(...await at(strip(n), y, .4)); await p.mouse.down(); await p.mouse.move(...await at(strip(n), y - (n === 1 ? 90 : -60), .4), { steps: 6 }); await p.mouse.up(); });
    const want = v0 + (n === 1 ? 63.5 : -42.3), v = await p.evaluate(k => (window as any).r8.faders[k], n);
    check(`fader ${n} drag ${v0} -> ${v}`, got.length > 3 && got.every(m => m.t === "fader" && m.n === n) && Math.abs(v - want) < 5, got);
  }
  const turn = await during(async () => { await p.mouse.move(...await at(1348, 820, .2)); await p.mouse.down(); for (let a = -90; a <= 0; a += 10) await p.mouse.move(...await at(1348 + 70 * Math.cos(a * Math.PI / 180), 890 + 70 * Math.sin(a * Math.PI / 180), .2)); await p.mouse.up(); });
  check("wheel, quarter turn clockwise", Math.abs(turn.reduce((s, m) => s + (m.t === "wheel" ? m.d : 99), 0) - 6) <= 1, turn);
  const roll = await during(async () => { await p.mouse.move(...await at(1348, 890, .2)); await p.mouse.wheel(0, 90); });
  check("wheel, scroll", roll.reduce((s, m) => s + m.d, 0) === 3, roll);
  const kb = await during(async () => { for (const k of ["ArrowUp", "Enter", "Escape", " ", "]", "3", "Shift+Digit2"]) await p.keyboard.press(k); });
  check("keyboard", JSON.stringify(kb.filter(m => m.down ?? m.v ?? m.d).map(m => m.id ?? m.n ?? m.d)) === JSON.stringify([0x94, 0x98, 0x93, 0xA1, 1, 3, 0x90]), kb);
  check("press()", (await during(() => p.evaluate("r8.press(0xA1, 40)"))).length === 2);
  const orbit = await during(async () => { await p.mouse.move(80, 500); await p.mouse.down(); await p.mouse.move(400, 300, { steps: 5 }); await p.mouse.up(); });
  check("dragging the background sends nothing", orbit.length === 0, orbit);
  await p.screenshot({ path: join(out, "viewer-orbit.png") });
  await p.click("#b-view"); await p.click("#b-serial"); await p.fill("#s-in", "1 2 + .");
  check("console sends a line", JSON.stringify(await during(() => p.press("#s-in", "Enter"))) === JSON.stringify([{ t: "serial", s: "1 2 + .\r" }]));
  await p.click("#b-help"); await p.waitForTimeout(200); await p.screenshot({ path: join(out, "viewer-panels.png") }); await p.click("#b-help"); await p.click("#b-serial");
  const mic = await during(async () => { await p.click("#b-mic"); await p.waitForTimeout(1500); await p.click("#b-mic"); });
  const bytes = mic.reduce((s, m) => s + (m.t === "audio" ? m.bytes - 2 : 0), 0); check(`line input streams (${bytes} bytes in about 1.5 s)`, bytes > 100000 && bytes < 400000, mic.length);
  const heard = await p.evaluate(() => {
    const a = (window as any).tap as AnalyserNode, d = new Float32Array(a.fftSize); a.getFloatTimeDomainData(d);
    let ups = 0, jump = 0; for (let i = 1; i < d.length; i++) { if (d[i - 1] < 0 && d[i] >= 0) ups++; jump = Math.max(jump, Math.abs(d[i] - d[i - 1])); }
    return { hz: ups * a.context.sampleRate / d.length, peak: Math.max(...d), jump };
  });
  check(`the mock's 440 Hz tone plays without clicks (${heard.hz.toFixed(0)} Hz)`, Math.abs(heard.hz - 440) < 6 && heard.peak > .02 && heard.jump < heard.peak * .08, heard);
  const f0 = await p.evaluate("r8.frames") as number; await p.waitForTimeout(1500); const f1 = await p.evaluate("r8.frames") as number;
  check(`idle draws nothing (${f1 - f0} frames)`, f1 - f0 < 3);
  const shades = () => p.evaluate(() => { const r = (window as any).r8, want = Array.from({ length: 8192 }, (_, i) => (r.lcd[(i >> 10) * 128 + (i & 127)] >> (i >> 7 & 7) & 1) * 255); return Math.max(...Array.from(r.panel as Uint8Array, (v, i) => Math.abs(v - want[i]))); });
  check("a still picture reaches full contrast", (await shades()) === 0, await shades());
  const peak: Record<string, number> = {}, tool: Record<string, number> = {};
  for (const block of ["dark", "light"]) {                       // the same 6 pixel block at 72 pixels/s
    await p.evaluate(block => (window as any).r8.send({ t: "move", block }), block); await p.waitForTimeout(1500);
    const rec = join(out, `viewer-${block}.lcd`), shots = join(out, `viewer-${block}`), rows = Bun.$`python3 ${import.meta.dir}/../tools/panel.py record ${port} 2 ${rec}`.quiet();
    peak[block] = await p.evaluate(light => new Promise<number>(done => { let best = 0; const end = performance.now() + 1500; (function look() { for (const v of (window as any).r8.panel) best = Math.max(best, light ? 255 - v : v); if (performance.now() < end) requestAnimationFrame(look); else done(best / 255); })(); }), block === "light");
    await p.screenshot({ path: join(out, `viewer-moving-${block}.png`), clip: { x: 640, y: 120, width: 420, height: 320 } }); await rows;
    await Bun.$`python3 ${import.meta.dir}/../tools/panel.py show ${rec} ${shots}`.quiet();
    tool[block] = +await Bun.$`python3 -B -c ${`import sys; sys.path.insert(0, sys.argv[1]); import panel
f = list(panel.RECORD.iter_unpack(open(sys.argv[2], "rb").read())); t = [f[-1][0] * (.75 + i / 200) for i in range(50)]
print(max(max((1 - v if sys.argv[3] == "light" else v) for v in p) for p in panel.panels(f, t)))`} ${import.meta.dir}/../tools ${rec} ${block}`.text();
  }
  const pc = (o: Record<string, number>) => `dark ${(o.dark * 100).toFixed(0)}%, light ${(o.light * 100).toFixed(0)}%`;
  check(`moving blocks do not reach full contrast (${pc(peak)})`, peak.dark > .72 && peak.dark < .95 && peak.light > .7 && peak.light < .92, peak);
  check(`tools/panel.py agrees (${pc(tool)})`, Math.abs(tool.dark - peak.dark) < .07 && Math.abs(tool.light - peak.light) < .07, tool);
  await p.click("#b-lcd"); await p.waitForTimeout(100); check("Slow LCD off shows the exact pixels", (await shades()) === 0 && await p.textContent("#b-lcd") === "Slow LCD off", await shades());
  await p.click("#b-lcd"); await p.waitForTimeout(100); check("Slow LCD on fades again", (await shades()) > 20, await shades());
  await p.evaluate(`r8.send({ t: "move", block: "" })`); await p.waitForTimeout(2000);
  const g0 = await p.evaluate("r8.frames") as number; await p.waitForTimeout(1000); const g1 = await p.evaluate("r8.frames") as number; check(`idle again after movement (${g1 - g0} frames)`, g1 - g0 < 3 && (await shades()) === 0);
  await p.mouse.move(...await at(1268, 33)); await p.mouse.down(); await p.mouse.up(); await p.waitForTimeout(500);
  check("power off", await p.evaluate("r8.power") === 0); await p.screenshot({ path: join(out, "viewer-off.png") });
  await p.mouse.down(); await p.mouse.up(); await p.waitForTimeout(300); check("power on", await p.evaluate("r8.power") === 1);

  const z = await open({ viewport: { width: 1400, height: 900 }, deviceScaleFactor: 2 });
  await z.mouse.move(750, 330); for (let i = 0; i < 6; i++) await z.mouse.wheel(0, -240); await z.waitForTimeout(400); await z.screenshot({ path: join(out, "viewer-close.png") });
  for (const [name, width, height] of [["portrait", 390, 844], ["landscape", 844, 390]] as const) {
    const m = await open({ viewport: { width, height }, deviceScaleFactor: 3, hasTouch: true, isMobile: true }); await m.screenshot({ path: join(out, `viewer-${name}.png`) });
    if (name === "landscape") {
      const [a, b] = await Promise.all([[1145, 246], [1311, 246]].map(q => m.evaluate(v => (window as any).r8.project(...v), w(q[0], q[1])))) as [number, number][];
      const n = (await log()).length, cdp = await m.context().newCDPSession(m), pt = (q: number[], id: number) => ({ x: q[0], y: q[1], id });
      await cdp.send("Input.dispatchTouchEvent", { type: "touchStart", touchPoints: [pt(a, 0)] }); await cdp.send("Input.dispatchTouchEvent", { type: "touchStart", touchPoints: [pt(a, 0), pt(b, 1)] });
      await cdp.send("Input.dispatchTouchEvent", { type: "touchEnd", touchPoints: [] }); await m.waitForTimeout(150);
      const got = (await log()).slice(n); check("two fingers hold two keys", got.length === 4 && got[0].id === 0x81 && got[1].id === 0x83 && got[1].down && !got[2].down, got);
    }
  }
  check("no page errors", !errors.length, errors);
} finally { await browser.close(); mock.kill(); }
console.log(failures ? `FAILURES: ${failures}` : "FAILURES: none"); process.exit(failures ? 1 : 0);
