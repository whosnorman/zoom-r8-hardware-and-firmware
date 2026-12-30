// Stand-in for the emulator server, for working on the viewer alone: bun test/viewer-mock.ts [port]
// Serves web/, sends a plausible screen, LEDs, audio and serial text, and logs what the viewer sends (GET /log).
import { readFileSync } from "node:fs";
import { join, normalize } from "node:path";
const web = join(import.meta.dir, "../web"), log: any[] = [], faders = [95, 10, 40, 20, 50, 30, 90, 15, 85];
const src = readFileSync(join(import.meta.dir, "../../cbuild/forth/font.h"), "utf8").split("FONT6")[1];
const font = [...src.matchAll(/\{([^{}]*)\}/g)].map(m => m[1].split(",").map(Number)).filter(g => g.length === 6);
let power = 1, last = "none", move = "";                       // move: a 6 x 6 block crossing the screen at 72 pixels/s, "dark" or "light"
const leds = [0, 0b010, 1, 0, 1, 1, 0, 0]; leds[7] |= 2; leds[3] |= 4; leds[5] |= 4;
function lcd() {
  const b = new Uint8Array(1026); b[0] = 1; b[1] = 0x12;
  ["FORTH CONFIGURED", "S55 E154 R2 X0 -6177", "s the words, Ctrl-C s", "tops a running word", "last: " + last, " blocks 1..8191 (the", "gap), n 2..128 -2  ok", "0123456789 abcdefghij"]
    .forEach((t, r) => [...t].slice(0, 21).forEach((c, k) => b.set(font[c.charCodeAt(0) - 32], 2 + r * 128 + k * 6)));
  return power ? b : new Uint8Array(1026).fill(1, 0, 1);
}
function moving() {
  const b = new Uint8Array(1026).fill(move === "light" ? 255 : 0); b[0] = 1; b[1] = 0x12;
  const x = 10 + Math.floor(performance.now() * .072 % 100); for (let k = 0; k < 6; k++) b[2 + 3 * 128 + x + k] ^= 0x7E; return b;
}
setInterval(() => { if (move) server.publish("all", moving()); }, 16);
const panel = () => new Uint8Array([2, power, ...(power ? leds : Array(8).fill(0)), power ? 0b00100100 : 0, power ? 1 : 0, ...faders]);
const server = Bun.serve({
  port: Number(process.argv[2] ?? 8099),
  fetch(req, s) {
    const p = new URL(req.url).pathname;
    if (p === "/ws") return s.upgrade(req) ? undefined : new Response("ws", { status: 400 });
    if (p === "/log") return Response.json(log);
    return new Response(Bun.file(join(web, normalize(p === "/" ? "/index.html" : p))));
  },
  websocket: {
    open(ws) { ws.subscribe("all"); ws.send(lcd()); ws.send(panel()); ws.send(new Uint8Array([4, ...new TextEncoder().encode("R8 Forth\r\nok\r\n")])); },
    message(ws, m) {
      if (typeof m !== "string") { log.push({ t: "audio", bytes: m.length }); return; }
      const o = JSON.parse(m); log.push(o);
      if (o.t === "move") move = o.block;
      if (o.t === "power") power = o.on ? 1 : 0;
      if (o.t === "fader") faders[o.n] = o.v;
      if (o.t === "key" && o.down) last = "key " + o.id.toString(16).toUpperCase();
      if (o.t === "serial") ws.send(new Uint8Array([4, ...new TextEncoder().encode(o.s.replace("\r", "  ok\r\n"))]));
      server.publish("all", lcd()); server.publish("all", panel());
    },
  },
});
let phase = 0, sent = 0; const t0 = performance.now();
setInterval(() => { const n = Math.floor((performance.now() - t0) * 44.1) - sent, b = new ArrayBuffer(4 + n * 4), v = new DataView(b); v.setUint8(0, 3); v.setUint16(2, 44100, true); for (let i = 0; i < n; i++) { const s = Math.sin(phase += 0.0627) * 3000; v.setInt16(4 + i * 4, s, true); v.setInt16(6 + i * 4, s, true); } sent += n; if (power) server.publish("all", new Uint8Array(b)); }, 15);
setInterval(() => server.publish("all", JSON.stringify({ speed: 1, fault: null, usb: "open" })), 500);
console.log("http://localhost:" + server.port);
