#!/usr/bin/env python3
"""What the eye sees on the R8's slow LCD, without a browser.

  panel.py record PORT SECONDS OUT.lcd [JSON ...]   record a running emulator; each JSON message is sent first, 60 ms apart:
                                                    '{"t":"key","id":161,"down":true}' '{"t":"key","id":161,"down":false}'
  panel.py show IN.lcd OUTDIR [SECONDS ...]         PNG of the panel at each time (default: 12 spread evenly) and sheet.png,
                                                    left to right, top to bottom

A .lcd file is a series of records: time in seconds (little-endian double), then 1024 bytes as in the LCD's memory
(page * 128 + column, bit 0 on top, 1 = dark). Anything can write one: struct.pack("<d1024s", t, lcd).
The first picture counts as having been there for long. The response times come from ../web/slowlcd.js."""
import json, math, os, re, socket, struct, sys, time, zlib

JS = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../web/slowlcd.js")).read()
DARKEN, CLEAR = (int(n) / 1000 for n in re.search(r"DARKEN_MS = (\d+), CLEAR_MS = (\d+)", JS).groups())
RECORD = struct.Struct("<d1024s")

def record(port, seconds, out, *messages):
    s = socket.create_connection(("localhost", int(port)))
    s.sendall(f"GET /ws HTTP/1.1\r\nHost: localhost:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
              "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: AAAAAAAAAAAAAAAAAAAAAA==\r\n\r\n".encode())
    f = s.makefile("rb")
    if b" 101 " not in f.readline(): sys.exit("the emulator refused the connection")
    while f.readline() != b"\r\n": pass
    for m in messages:
        m = json.dumps(json.loads(m)).encode(); assert len(m) < 126
        s.sendall(bytes([0x81, 0x80 | len(m), 0, 0, 0, 0]) + m); time.sleep(.06)      # a mask of zeros
    start, n = time.monotonic(), 0
    with open(out, "wb") as o:
        while (t := time.monotonic() - start) < float(seconds):                          # the status text arrives twice a second
            size = f.read(2)[1]
            if size > 125: size = int.from_bytes(f.read(2 if size == 126 else 8), "big")
            data = f.read(size)
            if size == 1026 and data[0] == 1: o.write(RECORD.pack(time.monotonic() - start, data[2:])); n += 1
    print(f"{n} pictures in {float(seconds):g} s -> {out}")

def pixels(lcd): return [lcd[(i >> 10) * 128 + (i & 127)] >> (i >> 7 & 7) & 1 for i in range(8192)]

def panels(frames, times):
    """Yields the darkness (0..1) of the 128 x 64 pixels at each of the ascending times."""
    k, t, goal = 0, frames[0][0], pixels(frames[0][1]); level = [float(g) for g in goal]
    def advance(to):
        d, c = math.exp((t - to) / DARKEN), math.exp((t - to) / CLEAR)
        return [g - (g - v) * (d if g else c) for g, v in zip(goal, level)]
    for want in times:
        while k + 1 < len(frames) and frames[k + 1][0] <= want:
            k += 1; level = advance(frames[k][0]); t, goal = frames[k][0], pixels(frames[k][1])
        if want > t: level = advance(want); t = want
        yield level

SHADES = [bytes(round(255 * (1.055 * v ** (1 / 2.4) - .055 if v > .0031308 else 12.92 * v)) for v in (c * (1 - .9 * i / 255) for c in (1, .56, .002)))
          for i in range(256)]                                                           # as in web/device.js: ink mixed in linear light

def picture(level, z):
    """Rows of RGB bytes, z x z for each pixel."""
    return [row for y in range(64) for row in [b"".join(SHADES[round(v * 255)] * z for v in level[y * 128:y * 128 + 128])] * z]

def png(path, rows):
    part = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]) // 3, len(rows), 8, 2, 0, 0, 0))
                + part(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows))) + part(b"IEND", b""))

def show(path, out, *times):
    frames = list(RECORD.iter_unpack(open(path, "rb").read()))
    if not frames: sys.exit("no pictures in " + path)
    a, b = frames[0][0], frames[-1][0]
    times = sorted(map(float, times)) or [a + (b - a) * (i + 1) / 12 for i in range(12)]
    os.makedirs(out, exist_ok=True); sheet, gap = [], b"\xff" * 3 * 6
    levels = list(panels(frames, times))
    for t, level in zip(times, levels): png(os.path.join(out, f"{t:07.3f}.png"), picture(level, 6))
    blank = [b"\xff" * 128 * 3 * 3] * 192
    for i in range(0, len(levels), 3):
        row = [picture(v, 3) for v in levels[i:i + 3]]; row += [blank] * (min(3, len(levels)) - len(row))
        sheet += [gap.join(r) for r in zip(*row)]; sheet += [b"\xff" * len(sheet[0])] * 6
    png(os.path.join(out, "sheet.png"), sheet[:-6])
    print(f"{len(times)} pictures and sheet.png in {out}, at", " ".join(f"{t:.3f}" for t in times), "s")

if __name__ == "__main__":
    if len(sys.argv) < 4 or sys.argv[1] not in ("record", "show") or (sys.argv[1] == "record" and len(sys.argv) < 5): sys.exit(__doc__)
    {"record": record, "show": show}[sys.argv[1]](*sys.argv[2:])
