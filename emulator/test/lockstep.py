#!/usr/bin/env python3
"""Compare the emulator with the reference simulator (tools/sim674.py) on a real app: every EVERY cycles both must be
at the same packet with the same 64 registers. TSCL runs 50x fast in both, so start-up delays are short.
Needs card.img (mkcard.py; only read) and a release build. Usage: python3 lockstep.py APPDIR/NAME [seconds]    e.g. blippoo/BLIPPOO (cbuild/blippoo/out/BLIPPOO.BIN)"""
import os, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); W = os.path.join(HERE, '..', '..'); sys.path.insert(0, os.path.join(W, 'tools'))
import sim674 as S, r8board, r8sd, r8usb, struct
EVERY, K = 500, 50
app, name = sys.argv[1].split('/'); limit = float(sys.argv[2]) if len(sys.argv) > 2 else 45
path = os.path.join(W, 'cbuild', app, 'out', name + '.BIN'); d = open(path, 'rb').read()
class Image(dict):                                     # the emulator's card image, read block by block; writes stay in memory
    f = open(os.path.join(HERE, '..', 'card.img'), 'rb')
    def __contains__(self, n): return True
    def __missing__(self, n): self.f.seek(n * 512); return self.f.read(512)
blocks = os.path.getsize(Image.f.name) // 512
sim = S.Sim(); magic, ver, load, n, entry, crc, top, nseg = struct.unpack('<8I', d[:32]); sim.write(load, d[32:32 + n]); o = 32 + n
for _ in range(nseg if ver == 2 else 0): a, m = struct.unpack_from('<2I', d, o); sim.write(a, d[o + 8:o + 8 + m]); o += 8 + m
B = r8board.Board(sim, time_scale=K); C = r8sd.SdModel(sim, blocks=blocks, image=None); C.image = Image(); r8usb.Musb(sim, B, vbus_sensed=False)     # no computer on the cable
sim.R[35] = 0xcafe0000
marks = []; mark = [EVERY]; t0 = time.time()
class Done(Exception): pass
orig = sim.packet
def packet(pc):
    if sim.cycle >= mark[0]:
        h = 0x811c9dc5
        for v in sim.R + [pc, sim.cycle & 0xffffffff]: h = ((h ^ v) * 0x01000193) & 0xffffffff
        marks.append(f'{sim.cycle} {pc:x} {h:08x}'); mark[0] += EVERY
        if len(marks) % 100 == 0 and time.time() - t0 > limit: raise Done
    return orig(pc)
sim.packet = packet; end = ''
try: sim.run(entry, 0xcafe0000, max_cycles=10 ** 12)
except Done: pass
except Exception as e: end = f' (reference stopped: {e!r})'
card = os.path.join(tempfile.mkdtemp(), 'card.img'); subprocess.run(['cp', '-c' if sys.platform == 'darwin' else '--reflink=auto', Image.f.name, card], check=True)
try: r = subprocess.run([os.path.join(HERE, '..', 'target', 'release', 'r8emu'), 'trace', path, '--card', card, '--scale', str(K), '--every', str(EVERY), '--count', str(len(marks))], capture_output=True, text=True).stdout.splitlines()
finally: os.remove(card); os.rmdir(os.path.dirname(card))
bad = next((i for i, (a, b) in enumerate(zip(marks, r)) if a != b), None)
if bad is None and len(r) >= len(marks) > 0: print(f'PASS {name}: {len(marks)} checkpoints over {sim.cycle:,} cycles, {sim.ninstr:,} instructions, {sim.ints_taken} interrupts{end}')
else: print(f'FAIL {name}: first difference at checkpoint {bad} of {len(marks)}{end}\n  reference {marks[bad-1:bad+2] if bad is not None else marks[-1:]}\n  emulator  {r[bad-1:bad+2] if bad is not None else r[-3:]}'); sys.exit(1)
