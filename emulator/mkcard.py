#!/usr/bin/env python3
"""Build card.img, the SD card the emulator uses: the chooser, every app that has been built, and a few short loops
for the sampler. Usage: python3 mkcard.py [--force] [OUT.img]   (keeps an existing image, and what apps saved on it,
unless --force)"""
import math, os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
import fat32img
CB = os.path.join(HERE, '..', 'cbuild')
APPS = {                                               # name in R8APPS: build output in cbuild/ (skipped when not built)
    'AGAR': 'agar/out/AGAR.BIN',
    'BLIPPOO': 'blippoo/out/BLIPPOO.BIN',
    'FORTH': 'forth/out/APP.BIN',
    'FREEDOOM': 'doom/out/FREEDOOM.BIN',
    'PADTEST': 'padtest/out/PADTEST.BIN',
    'PONG': 'pong/out/PONG.BIN',
    'POWERLOG': 'powerlog/out/POWERLOG.BIN',
    'SAMPLER': 'sampler/out/SAMPLER.BIN',
    'TESTAPP': 'testapp/out/TESTAPP.BIN',
}
LOOPS = {                                              # name in ZOOM_R8/LOOP: eight or fewer notes in Hz (0 = rest), decay per second
    'BASS': ([55, 55, 82.4, 55, 65.4, 55, 73.4, 82.4], 6),
    'BELL': ([880, 0, 659.3, 0, 987.8, 0, 587.3, 0], 5),
    'CHORD': ([220, 261.6, 329.6, 392], 3),
    'TICK': ([2000, 0, 1000, 1000], 60),
}

def loop(notes, decay):                                # a WAV: two seconds, 16-bit mono, a note every quarter second
    fs, out = 44100, bytearray()
    for n in range(2 * fs):
        k, t = divmod(n, fs // 4); t /= fs; w = 2 * math.pi * notes[k % len(notes)] * t
        out += struct.pack('<h', int(12000 * math.exp(-decay * t) * min(1, t * 400) * (math.sin(w) + 0.3 * math.sin(2 * w))))
    return b'RIFF' + struct.pack('<I', 36 + len(out)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, fs, 2 * fs, 2, 16) + b'data' + struct.pack('<I', len(out)) + bytes(out)

def read(path):                                        # None if there is no such file in cbuild/
    path = os.path.join(CB, path)
    return open(path, 'rb').read() if os.path.exists(path) else None

def main():
    args = [a for a in sys.argv[1:] if a != '--force']; path = args[0] if args else os.path.join(HERE, 'card.img')
    if os.path.exists(path) and '--force' not in sys.argv: print(f'{path} exists (use --force to rebuild it)'); return
    chooser = read('chooser/out/APP.BIN')
    if not chooser: sys.exit('the chooser is not built: run cbuild/chooser/build.sh')
    F = fat32img.Fat32(); F.add('APP.BIN', chooser)
    for d in ('R8APPS', 'ZOOM_R8', 'ZOOM_R8/LOOP'): F.mkdir(d)
    for name, build in APPS.items():
        app = read(build)
        if app: F.add(f'R8APPS/{name}.BIN', app); print(f'  R8APPS/{name}.BIN')
    for name, (notes, decay) in LOOPS.items(): F.add(f'ZOOM_R8/LOOP/{name}.WAV', loop(notes, decay))
    wad = read('doom/vendor/freedoom1.wad')
    if wad: F.mkdir('DOOM'); F.add('DOOM/FREEDOOM.WAD', wad)
    blocks, total = F.image()
    info = bytearray(blocks[F.part + 1]); struct.pack_into('<I', info, 488, F.fat.count(0)); blocks[F.part + 1] = bytes(info)   # free clusters
    with open(path, 'wb') as f:
        f.truncate((total + 1024) // 1024 * 1024 * 512)                 # sparse, in whole units of the card's size register
        for b, d in blocks.items():
            if any(d): f.seek(b * 512); f.write(d)
    print(path)
if __name__ == '__main__': main()
