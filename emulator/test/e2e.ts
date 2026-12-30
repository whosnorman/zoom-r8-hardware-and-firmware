// End to end: the real emulator, card and viewer, driven in headless Chrome by clicking the 3D model.
//   bun test/e2e.ts [OUT [APP]]  about a minute; writes screenshots and report.txt to OUT (default test/out); APP: only that one
// Build first (cargo build --release). Every app that mkcard.py finds built is started; those in JOBS are also played.
import { chromium, type Page } from "playwright-core";
import { constants, copyFile, mkdir, rm, writeFile } from "node:fs/promises";
import { join } from "node:path";
const E = join(import.meta.dir, ".."), out = process.argv[2] ?? join(import.meta.dir, "out"); await mkdir(out, { recursive: true });
const report: string[] = []; let failures = 0;
const check = (name: string, ok: unknown, got?: unknown) => { if (!ok) failures++; const l = `${ok ? "ok  " : "FAIL"} ${name}${ok || got === undefined ? "" : "\n" + (typeof got === "string" ? got : JSON.stringify(got))}`; report.push(l); console.log(l); };
const browser = await chromium.launch({ channel: "chrome", args: ["--use-angle=metal", "--autoplay-policy=no-user-gesture-required"] });
const base = join(out, "card.img"), made = await Bun.$`python3 ${E}/mkcard.py --force ${base}`.text();
const APPS = [...made.matchAll(/R8APPS\/(\w+)\.BIN/g)].map(m => m[1]).sort();     // in the chooser's order
const strip = (n: number) => 184 + 88.6 * n;                               // positions on the panel photo, in pixels
const AT: Record<string, [number, number]> = { UP: [1089, 824], DOWN: [1089, 958], ENTER: [1089, 891], EXIT: [1214, 762], STOP: [1025 + 90.5 * 2, 643], PLAY: [1025 + 90.5 * 3, 643], POWER: [1268, 33] };

async function worker(port: number, apps: string[], jobs = JOBS) {
  const card = join(out, `card-${port}.img`); await copyFile(base, card, constants.COPYFILE_FICLONE);
  const srv = Bun.spawn([`${E}/target/release/r8emu`, "serve", "--card", card, "--port", String(port)], { stdout: "pipe", stderr: "inherit" });
  await srv.stdout.getReader().read();
  const page = await browser.newPage({ viewport: { width: 1600, height: 1000 } }); page.on("pageerror", e => check("no page error", false, String(e)));
  try {
    await page.goto(`http://localhost:${port}`); await page.waitForFunction("window.r8?.ready && r8.connected");
    const d = new Device(page);
    for (const app of apps) {
      await d.until(`${app}: the chooser lists the apps`, t => t.startsWith("R8 APPS") && t.includes(`1/${APPS.length}`));
      for (let i = 0; i < APPS.indexOf(app); i++) await d.click("DOWN");
      await d.click("ENTER"); await page.waitForTimeout(500);
      if (jobs[app]) await jobs[app](d); else await d.until(`${app}: draws something of its own`, t => t.trim() && !t.startsWith("R8 APPS"));
      await page.screenshot({ path: join(out, `${app}.png`) });
      check(`${app}: no fault`, (await d.eval("r8.status.fault")) === null, await d.eval("r8.status"));
      await d.click("POWER"); await d.until(`${app}: power off`, async () => (await d.eval("r8.power")) === 0); await page.waitForTimeout(300); await d.click("POWER");
    }
  } finally { await page.close(); srv.kill(); await rm(card); }
}
class Device {
  constructor(public page: Page) {}
  eval(js: string) { return this.page.evaluate(js) as Promise<any>; }
  async click(at: string | [number, number], hold = 40) {
    const [x, y] = typeof at === "string" ? AT[at] : at; const p = await this.page.evaluate(v => (window as any).r8.project(...v), [(x - 800) / 100, .12, (y - 538) / 100]) as [number, number];
    await this.page.mouse.move(...p); await this.page.mouse.down(); await this.page.waitForTimeout(hold); await this.page.mouse.up(); await this.page.waitForTimeout(80);
  }
  async until(name: string, ok: (lcd: string) => unknown, ms = 15000) {
    const end = Date.now() + ms; let t = ""; while (Date.now() < end) { t = await this.eval("r8.lcdText"); if (await ok(t)) return check(name, true); await this.page.waitForTimeout(50); }
    check(name, false, t);
  }
  /** what the app sends to the outputs during ms, straight from the socket: sample rate reached and loudest sample */
  async sound(ms: number) {
    return this.page.evaluate(ms => new Promise<{ rate: number, peak: number }>(done => {
      const ws = new WebSocket(`ws://${location.host}/ws`); ws.binaryType = "arraybuffer"; let n = 0, peak = 0, t0 = 0;
      ws.onmessage = m => { if (typeof m.data === "string" || new Uint8Array(m.data)[0] !== 3) return; const s = new Int16Array(m.data, 4); if (!t0) { t0 = performance.now(); return; } n += s.length / 2; for (const x of s) peak = Math.max(peak, Math.abs(x)); };
      setTimeout(() => { ws.close(); done({ rate: n / (performance.now() - t0) * 1000, peak }); }, ms);
    }), ms);
  }
  async soundOk(app: string) { const s = await this.sound(3000); check(`${app}: sound at full rate (${s.rate.toFixed(0)} frames/s, peak ${s.peak})`, Math.abs(s.rate - 44100) < 1500 && s.peak > 300, s); }
}

/** A bot for Pong that only sees the LCD and only moves the faders */
async function pongBot(d: Device) {
  await d.page.addScriptTag({ type: "module", content: `
    import { FONT6 } from "/font6.js";
    const back = () => { const [a, b, c] = [896, 906, 1023].map(i => r8.lcd[i]); return a & b | b & c | a & c; };      // the background; the ball covers one at most
    const px = (x, y) => (r8.lcd[(y >> 3) * 128 + x] ^ back()) >> (y & 7) & 1, T = window.pong = { keep: [true, true], hunt: null, seen: [0, 0], px };
    T.pad = p => { for (let y = 0, n = 0; y < 64; y++) { n = px(p ? 125 : 2, y) ? n + 1 : 0; if (n === 14) return y - 13; } };   // 14 high: not the ball
    T.box = () => { const row = (x, y) => { for (let i = 0; i < 13; i++) if (!px(x + i, y)) return false; return true; };       // the mystery box's corner
      for (let y = 10; y < 51; y++) for (let x = 24; x < 92; x++) if (px(x, y) && px(x, y + 12) && px(x, y + 6) && px(x + 12, y + 6) && row(x, y) && row(x, y + 12)) return [x, y]; };
    T.text = (cx, y, n) => {                                     // n characters centred on cx
      let s = ""; for (let c = 0; c < n; c++) { let h = ""; for (let k = 0; k < 6; k++) { let b = 0; for (let r = 0; r < 8; r++) b |= px(cx - 3 * n + c * 6 + k, y + r) << r; h += b.toString(16).padStart(2, "0"); }
        const i = FONT6.match(/.{12}/g).indexOf(h); s += i < 0 ? "?" : String.fromCharCode(32 + i); } return s; };
    setInterval(() => { if (T.off) return; for (const p of [0, 1]) for (let x = 5; x < 24; x++) for (let y = 0; y < 62; y++) if (px(p ? 127 - x : x, y)) {
      T.seen[p]++; if (x > 8 && x < 16 && y > 9 && y < 50) { let w = 0, h = 0; while (px(p ? 127 - x - w : x + w, y)) w++; while (px(p ? 127 - x : x, y + h)) h++; T.size = [w, h]; } 
      let off = 0; const box = T.hunt === null ? null : T.box();             // hit it off centre: player hunt at the box, the other away from it
      if (box) { const far = box[1] > 25 ? 5 : 52, aim = p === T.hunt ? box[1] + 3 : far, dist = p ? 115 - box[0] : box[0] + 6; off = Math.max(-8, Math.min(8, (aim - y) / (4.6 * dist / 57))); }
      const top = T.keep[p] ? Math.max(0, Math.min(50, Math.round(y - 4 - off))) : y > 31 ? 0 : 50;
      r8.send({ t: "fader", n: p ? 7 : 0, v: Math.round(127 * (1 - top / 50)) }); x = 99; break; } }, 8);` });
  const T = (js: string) => d.eval(`pong.${js}`), fader = (n: number, v: number) => d.eval(`r8.send({ t: "fader", n: ${n}, v: ${v} })`);
  await d.eval("pong.off = true");
  return { T, fader };
}
async function pong(d: Device) {
  const { T, fader } = await pongBot(d);
  await d.until("PONG: starts on a dark screen at stock's contrast", async () => await T("text(64, 40, 14)") === "any key starts" && await d.eval("r8.lcd[1023]") === 255 && await d.eval("r8.contrast") === 18);
  await d.click([723, 437]); await d.until("PONG: a key under the screen makes it light", async () => await d.eval("r8.lcd[1023]") === 0);
  await d.click([966, 437]); await d.until("PONG: and dark again", async () => await d.eval("r8.lcd[1023]") === 255);
  await fader(0, 127); await fader(7, 0); await d.until("PONG: fader 1 moves the left paddle, fader 8 the right", async () => await T("pad(0)") === 0 && await T("pad(1)") === 50);
  await d.eval(`r8.send({ t: "wheel", d: 5 })`); await d.until("PONG: the wheel moves the right paddle up from there", async () => await T("pad(1)") === 30);
  await fader(0, 64); await d.page.waitForTimeout(200); check("PONG: the wheel's position holds while fader 1 moves", await T("pad(1)") === 30, await T("pad(1)"));
  await fader(7, 127); await d.until("PONG: moving fader 8 takes the paddle back", async () => await T("pad(1)") === 0);
  await d.click([strip(3), 976]); await d.eval("pong.off = false"); await d.page.waitForTimeout(12000);
  const seen = await T("seen"), size = await T("size"); check("PONG: the ball is 6 pixels wide and high", String(size) === "6,6", size);
  check(`PONG: both paddles return the ball for 11 s (score ${await T("text(32, 0, 1)")}:${await T("text(96, 0, 1)")})`, await T("text(32, 0, 1)") === "0" && await T("text(96, 0, 1)") === "0" && seen[0] > 50 && seen[1] > 50, seen);
  await d.page.screenshot({ path: join(out, "PONG-rally.png") });
  await T("keep = [false, true]");
  await d.until("PONG: the right player wins 11:0", async () => await T("text(96, 16, 3)") === "WIN" && await T("text(32, 16, 4)") === "LOSE" && await T("text(96, 0, 2)") === "11" && await T("text(32, 0, 1)") === "0", 60000);
  await d.eval("pong.off = true"); await d.page.screenshot({ path: join(out, "PONG-won.png") });
  await d.click("PLAY"); await d.until("PONG: a key starts a new game at 0:0", async () => await T("text(96, 0, 1)") === "0" && await T("text(64, 40, 14)") !== "any key starts");
  await d.eval("pong.off = false"); await d.until("PONG: the new game scores", async () => await T("text(96, 0, 1)") !== "0", 20000);
  await d.click([1025 + 90.5 * 4, 546]); await d.until("PONG: MARK/CLEAR goes back to the start screen at 0:0", async () => await T("text(64, 40, 14)") === "any key starts" && await T("text(32, 0, 1)") === "0" && await T("text(96, 0, 1)") === "0" && await T("text(96, 16, 3)") !== "WIN");
}

const boxes: string[] = [];
/** player p collects a mystery box and freezes the other, once with each of their two buttons */
const pongFreeze = (p: 0 | 1, buttons: [string, [number, number]][]) => async (d: Device) => {
  const { T, fader } = await pongBot(d), who = ["left", "right"][p], other = 1 - p;
  await T(`hunt = ${p}`);
  for (const [name, at] of buttons) {                          // each in a new game, so that nobody wins meanwhile, which ends a freeze
    await d.click([1025 + 90.5 * 4, 546]); await d.click([strip(3), 976]); await T("off = false"); const t0 = Date.now();
    if (name === buttons[0][0]) { await d.until("PONG: a mystery box appears", async () => await T("box()")); const s = (Date.now() - t0) / 1000; check(`PONG: after ${s.toFixed(1)} s`, s > 9 && s < 12, `pads ${await d.eval("r8.pads")}`); await d.page.screenshot({ path: join(out, "PONG-box.png") }); }
    await d.until("PONG: the box is there", async () => await T("box()")); boxes.push(String(await T("box()")));
    await d.until(`PONG: the ${who} player collects a box and their pad lights`, async () => await d.eval("r8.pads") & (p ? 0x80 : 1), 45000);
    await T("off = true"); await fader(0, 64); await fader(7, 64); await d.page.waitForTimeout(300);
    // in the page, every 4 ms: when the paddle first vanishes (hit) its fader moves to the top; note when it follows
    await d.page.evaluate(o => { const T = (window as any).pong, r8 = (window as any).r8; T.froze = null; let hit = 0, blinks = 0, was = false, prev: unknown = 0; const t0 = performance.now(), log: unknown[] = T.log = [];
      const t = setInterval(() => { const at = T.pad(o), gone = at === undefined; if (at !== prev) { log.push([Math.round(performance.now() - t0), at ?? "-", T.text(32, 0, 1) + ":" + T.text(96, 0, 1), r8.status.speed]); prev = at; } if (gone && !was) blinks++; was = gone;
        if (gone && !hit) { hit = performance.now(); r8.send({ t: "fader", n: o ? 7 : 0, v: 127 }); } if (hit && at === 0) { clearInterval(t); T.froze = { s: (performance.now() - hit) / 1000, blinks }; } }, 4); }, other);
    await d.click(at); check(`PONG: ${name} uses up the bullet`, !(await d.eval("r8.pads") & (p ? 0x80 : 1)));
    await d.page.waitForTimeout(250); await d.page.screenshot({ path: join(out, `PONG-shot-${who}.png`) });
    await d.until("PONG: the bullet hits and the other paddle thaws again", async () => await T("froze"), 8000);
    const f = await T("froze"); check(`PONG: it blinked ${f?.blinks} times and could not move for ${f?.s.toFixed(2)} s`, f && f.s > 1.8 && f.s < 2.2 && f.blinks === 4, await T("log"));
  }
};

const JOBS: Record<string, (d: Device) => Promise<void>> = {
  AGAR: async d => {
    await d.until("AGAR: bacteria grow and pads 1-3 light for the living strains", async () => await d.eval("r8.lcd.reduce((n, b) => n + 8 - b.toString(2).replaceAll('0', '').length, 0)") > 700 && (await d.eval("r8.pads") & 7) > 0, 30000);
    await d.click("STOP"); await d.page.waitForTimeout(3000); const still = await d.eval("r8.lcd.join()"); await d.page.waitForTimeout(1500);
    check("AGAR: STOP holds the dish still", still === await d.eval("r8.lcd.join()"));
    await d.eval(`r8.send({ t: "pad", n: 8, v: 90 })`); await d.until("AGAR: a pad works at the brush, also when paused", async () => still !== await d.eval("r8.lcd.join()") && await d.eval("r8.pads") & 128);
    await d.click("PLAY"); await d.page.waitForTimeout(3000);
  },
  TESTAPP: async d => {
    await d.until("TESTAPP: starts", t => t.includes("hello from the R8"));
    await d.click("PLAY"); await d.until("TESTAPP: PLAY arrives as key A1", t => t.includes("A1"));
    await d.eval(`r8.send({ t: "wheel", d: 5 })`); await d.until("TESTAPP: the wheel counts to 5", t => /wheel:\s*5/.test(t));
    await d.click("EXIT"); await d.until("TESTAPP: EXIT restarts into the chooser", t => t.includes(`1/${APPS.length}`));
    for (let i = 0; i < APPS.indexOf("TESTAPP"); i++) await d.click("DOWN"); await d.click("ENTER"); await d.until("TESTAPP: starts again", t => t.includes("hello from the R8"));
  },
  FORTH: async d => {
    await d.until("FORTH: the USB console connects", async () => (await d.eval("r8.serial")).includes("R8 Forth"));
    await d.eval(`r8.send({ t: "serial", s: ": sq dup * ; 12 sq .\\r" })`);
    await d.until("FORTH: a new word runs", async () => /144\s+ok/.test(await d.eval("r8.serial")));
  },
  PADTEST: async d => {
    await d.until("PADTEST: starts", t => t.includes("PAD+KEY TEST"));
    const before = await d.eval("r8.lcdText"); await d.click([strip(2), 976]); await d.until("PADTEST: a pad hit shows", t => t !== before);
  },
  PONG: pong,
  POWERLOG: async d => { await d.until("POWERLOG: starts", t => t.includes("POWER LOG")); },
  SAMPLER: async d => { await d.until("SAMPLER: lists the loops on the card", t => t.includes("BASS.WAV") && t.includes("TICK.WAV")); await d.eval(`r8.send({ t: "fader", n: 0, v: 100 })`); await d.soundOk("SAMPLER"); },
  BLIPPOO: async d => { await d.until("BLIPPOO: starts", t => t.startsWith("BLIPPOO")); await d.soundOk("BLIPPOO"); },
  FREEDOOM: async d => {
    const px = `r8.lcd.reduce((s, b) => { for (; b; b &= b - 1) s++; return s }, 0)`, pic = async () => (await d.eval(px)) > 1000;
    await d.until("FREEDOOM: draws a picture", pic, 30000);
    await d.click("EXIT"); await d.until("FREEDOOM: EXIT opens the menu", t => /new game/i.test(t));
    for (let i = 0; i < 3; i++) { await d.click("ENTER"); await d.page.waitForTimeout(500); }              // new game, episode, skill
    await d.until("FREEDOOM: a game starts", pic); await d.eval(`r8.send({ t: "fader", n: 1, v: 110 })`);       // walk forward
    const f = await d.page.evaluate(async () => { const r = (window as any).r8; let n = 0, last = ""; const end = performance.now() + 3000; while (performance.now() < end) { const s = String(r.lcd); if (s !== last) { n++; last = s; } await new Promise(q => setTimeout(q, 4)); } return n / 3; });
    check(`FREEDOOM: ${f.toFixed(0)} pictures/s`, f > 20); await d.soundOk("FREEDOOM");
  },
};
for (const app of Object.keys(JOBS)) if (!APPS.includes(app)) { report.push(`skip ${app}: not built`); console.log(report.at(-1)); }
const heavy = APPS.filter(a => ["SAMPLER", "BLIPPOO", "FREEDOOM"].includes(a));                  // two emulators side by side
const only = process.argv[3], want = (a: string) => !only || a === only;
await Promise.all([worker(8141, APPS.filter(a => want(a) && !heavy.includes(a))), worker(8142, heavy.filter(want)), ...(APPS.includes("PONG") && want("PONG") ? [
  worker(8143, ["PONG"], { PONG: pongFreeze(0, [["ON/OFF 1", [232, 441]], ["KICK", [strip(0), 976]]]) }),
  worker(8144, ["PONG"], { PONG: pongFreeze(1, [["TOM2", [strip(7), 976]], ["ENTER", AT.ENTER]]) }),
  worker(8145, ["PONG"], { PONG: pongFreeze(1, [["EFFECT", [1145, 246]]]) })] : [])]);
if (boxes.length) check(`PONG: the mystery box moves around (${boxes.join("; ")})`, new Set(boxes).size > 2);
await browser.close(); await rm(base); report.push(failures ? `FAILURES: ${failures}` : "FAILURES: none"); console.log(report.at(-1));
await writeFile(join(out, "report.txt"), report.join("\n") + "\n"); process.exit(failures ? 1 : 0);
