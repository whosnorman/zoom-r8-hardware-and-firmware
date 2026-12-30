#!/usr/bin/env python3
"""FREEDOOM app (cbuild/doom) in sim674 with the board model. The game data (cbuild/doom/vendor/freedoom1.wad) is
placed in memory in place of the card read (28 MB through the card model would take hours), and waiting for the
next game tic advances the clock at once. Checks: the data file is read from a simulated card (its first 300 KB); the engine starts and draws its title frame; EXIT opens the menu;
ENTER three times starts a level; the view is drawn with our status line (health 100, ammo 50); the picture is a
dithered image (neither blank nor full); sound voices start; REC fires (ammo drops). Saves each LCD picture as a PNG
in tools/out/freedoom/. Slow: tens of minutes. Usage: python3 test_freedoom.py [--frames N]"""
import os, sys, struct, time, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import sim674 as S, r8board
W = os.path.join(HERE, '..')
OUT = os.path.join(HERE, 'out', 'freedoom'); os.makedirs(OUT, exist_ok=True)
fails = []
def check(n, c):
    print(('PASS ' if c else 'FAIL ') + n, flush=True)
    if not c: fails.append(n)
wad = open(os.path.join(W, 'cbuild', 'doom', 'vendor', 'freedoom1.wad'), 'rb').read()
# ---- part 1: the real card read, with the first 300 KB of the data file on a simulated card (fragmented)
import r8sd, fat32img
part = wad[:300_000]
F = fat32img.Fat32(); F.mkdir('DOOM'); F.add('DOOM/FREEDOOM.WAD', part, fragment=True)
blocks, nblk = F.image()
s1 = S.Sim()
_, _, y1, _ = S.load_elf(s1, os.path.join(W, 'cbuild', 'doom', 'out', 'freedoom.out'))
B1 = r8board.Board(s1, clock=True, time_scale=1)
C1 = r8sd.SdModel(s1, blocks=nblk + 1024, hc=True, image=blocks)
s1.mocks[y1['delay_us']] = lambda s: None
class Loaded(Exception): pass
def loaded(s): raise Loaded
s1.mocks[y1['panel_init']] = loaded            # the first thing after the data file is in memory
for r in range(64): s1.R[r] = 0
t1 = time.time(); got = False
try: s1.run(y1['r8_boot'], 0xcafe0000, max_cycles=10 ** 11)
except Loaded: got = True
except Exception as e: print('  loader stopped:', repr(e))
print(f'  card read: {s1.cycle / 1e6:.0f} M cycles in {time.time() - t1:.0f} s')
check('the data file is read from DOOM/FREEDOOM.WAD on the card into memory, exactly',
      got and s1.rd32(y1['dm_wad_size']) == len(part) and s1.read(0xC1000000, len(part)) == part)
check('no card protocol errors', not C1.errors)
check('MAR194 set (the data file reaches 0xC2000000)', s1.rd32(0x01848308) == 1)

# ---- part 2: the engine, with the whole data file placed in memory
sim = S.Sim()
base, img, syms, top = S.load_elf(sim, os.path.join(W, 'cbuild', 'doom', 'out', 'freedoom.out'))
B = r8board.Board(sim, clock=True, time_scale=1)
sim.mocks[syms['delay_us']] = lambda s: None
def load_wad(s):
    a = 0xC1000000
    for off in range(0, len(wad), 0x10000):
        s._pg(a + off)[:len(wad[off:off + 0x10000])] = wad[off:off + 0x10000]
    s.wr32(syms['dm_wad_size'], len(wad))
sim.mocks[syms['dm_load_wad']] = load_wad
def sleep_ms(s):                                # waiting for a tic: move the clock instead
    s.wr32(syms['dm_ms'], s.rd32(syms['dm_ms']) + max(1, s.arg(0)))
sim.mocks[syms['DG_SleepMs']] = sleep_ms
class Quit(Exception): pass
def restart(s): raise Quit
sim.mocks[syms['r8_restart']] = restart

def png(name):
    rows = []
    for y in range(64):
        r = bytearray([0])
        for x in range(128):
            dark = B.lcd[(y >> 3) * 128 + x] >> (y & 7) & 1
            r += bytes([40 if dark else 215]) * 4
        rows += [bytes(r)] * 4
    raw = b''.join(rows)
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    open(os.path.join(OUT, name + '.png'), 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 512, 256, 8, 0, 0, 0, 0))
        + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
def mus_state():                                # (playing, instruments found, most voices sounding) in r8/mus.c
    return (sim.rd32(syms['playing']), sim.rd32(syms['genmidi']) != 0, sum(sim.read(syms['vv'] + 108 * i + 72, 1)[0] for i in range(12)))
def dark_share(): return sum(bin(b).count('1') for b in B.lcd) / 8192
def frames(): return sim.rd32(syms['dm_frames'])
def now_s(): return sim.cycle / B.cpu_hz
def key(st):
    B.send(now_s() + 0.0005, [st, 3]); B.send(now_s() + 0.02, [st, 4])
def wait_frames(n):
    f = frames() + n
    while frames() < f: yield
DIG = {(0x1F,0x11,0x1F): '0', (0x12,0x1F,0x10): '1', (0x1D,0x15,0x17): '2', (0x15,0x15,0x1F): '3', (0x07,0x04,0x1F): '4',
       (0x17,0x15,0x1D): '5', (0x1F,0x15,0x1D): '6', (0x01,0x01,0x1F): '7', (0x1F,0x15,0x1F): '8', (0x17,0x15,0x1F): '9',
       (0x04,0x0E,0x04): '+', (0x04,0x04,0x04): '-', (0, 0, 0): ' '}
def status(x0, n):                              # our 3 x 5 digits on LCD rows 58..62
    return ''.join(DIG.get(tuple(B.lcd[7 * 128 + x0 + 4 * i + k] >> 2 & 0x1F for k in range(3)), '?') for i in range(n)).strip()
def ammo():
    for x0, n in ((115, 3), (119, 2), (123, 1)):
        t = status(x0, n)
        if t and '?' not in t and ' ' not in t: return t
    return None
out = {}; T0 = time.time()
def note(s): print(f'  [{time.time() - T0:6.0f} s, {sim.cycle / 1e6:8.1f} M cycles, frame {frames()}] {s}', flush=True)
def flow():
    while not frames(): yield
    for st, v in ((0xCB, 100), (0xCA, 40), (0xC9, 40), (0xC4, 64)):     # MASTER up, brightness, edges, fader 2 in the middle
        B.send(now_s() + 0.0005, [st, v])
    note('first frame'); png('1-title'); out['title_dark'] = dark_share()
    yield from wait_frames(2)
    key(0x93); yield from wait_frames(3)        # EXIT: the menu
    note('menu'); png('2-menu'); out['menu'] = bytes(B.lcd)
    key(0x94); yield from wait_frames(2)        # UP from the first row: the added "Controls" row
    key(0x98); yield from wait_frames(2); out['ctl1'] = sim.rd32(syms['old_controls']); png('2b-controls')
    key(0x98); yield from wait_frames(2); out['ctl2'] = sim.rd32(syms['old_controls'])
    key(0x95); yield from wait_frames(2)        # DOWN: back to the first row
    key(0x98); yield from wait_frames(3)        # ENTER: new game -> episodes
    png('3-episode')
    key(0x98); yield from wait_frames(3)        # ENTER: episode 1 -> skill
    png('4-skill')
    key(0x98)                                   # ENTER: start
    for i in range(400):                        # the level loads, the screen melts, the view appears
        yield from wait_frames(1)
        if status(1, 4).startswith('+'): break
    yield from wait_frames(40)                  # the melt finishes, the weapon comes up
    out['mus'] = mus_state(); note('in the level, music %r' % (out['mus'],)); png('5-level'); out['health'] = status(1, 4); out['ammo'] = ammo(); out['level_dark'] = dark_share()
    out['lcd_level'] = bytes(B.lcd)
    B.send(now_s() + 0.0005, [0x98, 3]); yield from wait_frames(45); B.send(now_s() + 0.0005, [0x98, 4])   # ENTER: fire
    yield from wait_frames(4)
    note('after firing'); png('6-fired'); out['ammo2'] = ammo(); out['lcd_fired'] = bytes(B.lcd)
    B.send(now_s() + 0.0005, [0xC4, 127]); yield from wait_frames(10)      # fader 2 to the top: walk forward
    B.send(now_s() + 0.0005, [0xC4, 64]); yield from wait_frames(3)        # back to the middle: stand
    out['mus2'] = mus_state(); out['nz'] = sum(1 for w in B.xbuf4[-2000:] if w)
    print('  audio: %d slots, %d late, %d non-zero; by tenth: %s; stuck %r, fifo %d' % (len(B.samples), B.late, sum(1 for w in B.xbuf4 if w),
          [sum(1 for w in B.xbuf4[i * len(B.xbuf4) // 10:(i + 1) * len(B.xbuf4) // 10] if w) for i in range(10)], B.tx_stuck, len(B.fifo)))
    note('after walking, music %r' % (out['mus2'],)); png('7-walked'); out['lcd_walked'] = bytes(B.lcd)
    yield from wait_frames(3); out['lcd_still'] = bytes(B.lcd)
    for _ in range(4): B.send(now_s() + 0.0005, [0xD0, 1]); yield from wait_frames(2)   # the wheel: turn right
    yield from wait_frames(3)
    note('after turning'); png('8-turned'); out['lcd_turned'] = bytes(B.lcd)
G = flow()
class Stop(Exception): pass
n = [0]
def tr(s, pc, pk):
    n[0] += 1
    if n[0] & 255 == 0:
        try: next(G)
        except StopIteration: raise Stop
    if n[0] % 20_000_000 == 0: note('running')
sim.trace = tr
played = [0]
if 'snd_play' in syms:
    real = syms['snd_play']                     # count calls without replacing the function
for r in range(64): sim.R[r] = 0
sim.R[S.ridx(1, 3)] = 0xcafe0000
err = None
try: sim.run(syms['r8_boot'], 0xcafe0000, max_cycles=10 ** 13)
except Stop: pass
except Quit: err = 'restarted (engine error or quit)'
except Exception as e: err = repr(e)
if err:
    print('  stopped:', err)
    print('  LCD text rows:'); png('error')
check('ran to the end of the script' + (f' ({err})' if err else ''), not err)
check('title frame is a dithered picture (dark share %.2f)' % out.get('title_dark', -1), 0.05 < out.get('title_dark', 0) < 0.95)
check('the level view shows health +100 (%r) and ammo 50 (%r)' % (out.get('health'), out.get('ammo')), out.get('health') == '+100' and out.get('ammo') == '50')
check('the level view is a dithered picture (dark share %.2f)' % out.get('level_dark', -1), 0.05 < out.get('level_dark', 0) < 0.95)
check('ENTER fires: ammo %r -> %r' % (out.get('ammo'), out.get('ammo2')), out.get('ammo2') not in (None, out.get('ammo')))
check('fader 2 up walks: the view changes', out.get('lcd_walked') and out.get('lcd_walked') != out.get('lcd_fired'))
check('the wheel turns: the view changes', out.get('lcd_turned') and out.get('lcd_turned') != out.get('lcd_still'))
check('the level music plays: playing, instruments found, voices sounding (%r then %r), output not silent (%d of the last 2000 samples)' % (out.get('mus'), out.get('mus2'), out.get('nz', 0)),
      all(m and m[0] == 1 and m[1] and m[2] > 0 for m in (out.get('mus'), out.get('mus2'))) and out.get('nz', 0) > 1000)
check('the Controls row in the main menu toggles the control set (%r then %r)' % (out.get('ctl1'), out.get('ctl2')), out.get('ctl1') == 1 and out.get('ctl2') == 0)
def halves(lcd):                                # share of LCD bytes equal between the left and right halves (rows 0-6)
    return sum(lcd[b * 128 + x] == lcd[b * 128 + x + 64] for b in range(7) for x in range(64)) / 448
check('the right half is not a copy of the left (%.2f equal)' % halves(out.get('lcd_level', bytes(1024))), halves(out.get('lcd_level', bytes(1024))) < 0.5)
print(f'  {sim.cycle / 1e6:.0f} M cycles, {frames()} frames, {time.time() - T0:.0f} s; pictures in {os.path.relpath(OUT)}')
print('FAILURES:', fails if fails else 'none')
sys.exit(1 if fails else 0)
