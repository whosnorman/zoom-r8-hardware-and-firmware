#!/usr/bin/env python3
"""orangeleds.py: the patched image differs from its input only at the call site, the cave end and the checksum;
the site still is a CALLP, now to the cave; and the cave code, run in sim674 on LED messages, sets red where green
is set for the status keys only, leaves every other byte alone and continues into the panel send routine with the
same arguments and return address. Run on the stock image and on the launcher image when they exist."""
import os, sys, struct, itertools
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import sim674 as S, r8fw, orangeleds as O
from faderbar import file_map
W = os.path.join(HERE, '..')
fails = []
def check(n, c):
    print(('PASS ' if c else 'FAIL ') + n)
    if not c: fails.append(n)

def want(leds):                         # the documented bit layout: even bytes red, odd bytes green
    b = list(leds)
    for red, green, mask in ((0, 1, 7), (2, 3, 3), (4, 5, 3), (6, 7, 3)): b[red] |= b[green] & mask
    return bytes(b)

def run(name, path):
    image = open(path, 'rb').read()
    out, (co, cl), so = O.patch(image)
    diff = [i for i in range(len(out)) if out[i] != image[i]]
    check(f'{name}: only the site, the cave end and the checksum change ({len(diff)} bytes)',
          all(co <= i < co + cl or so <= i < so + 4 or 0x34 <= i < 0x38 for i in diff))
    check(f'{name}: the checksum field is right', struct.unpack_from('<I', out, 0x34)[0] == r8fw.checksum(bytearray(out)))
    off = file_map(bytearray(out))
    ins = S.decode(struct.unpack_from('<I', out, off(O.SITE, 4))[0], O.SITE)
    check(f'{name}: the site is a CALLP to the cave ({ins.text()})', ins.mn == 'CALLP' and O.ORANGE in [x for x in ins.ops if isinstance(x, int)] or f'{O.ORANGE:x}' in ins.text().lower())
    try: O.patch(out); twice = False
    except AssertionError: twice = True
    check(f'{name}: patching an already patched image is refused', twice)
    sim = S.Sim()
    sim.write(O.ORANGE, out[off(O.ORANGE, cl):off(O.ORANGE, cl) + cl])
    BUF, RET = 0xC2000000, 0xcafe0000
    got = {}
    def send(s): got['msg'] = bytes(s.read(s.R[4], 12)); got['a4'] = s.R[4]; got['b4'] = s.R[S.ridx(1, 4)]; got['b3'] = s.R[S.ridx(1, 3)]
    sim.mocks[O.PANEL_SEND] = send
    cases = [bytes(8), bytes([0xFF] * 8), bytes([0, 7, 0, 3, 0, 3, 0, 3]), bytes([7, 0, 7, 0, 7, 0, 7, 0]),
             bytes([0, 0, 0, 4, 0, 4, 0, 4]),                    # STOP, ON/OFF 1, the unused bit: no red, PLAY, REC, ON/OFF 2 stay off
             bytes([1, 2, 4, 1, 0, 2, 2, 1])]
    cases += [bytes(c) for c in itertools.islice(itertools.product((0, 1, 2, 5, 7), repeat=8), 0, None, 997)]
    bad = None
    for leds in cases:
        msg = b'\x88\x01\x08' + leds + b'\xF7'
        sim.write(BUF - 4, b'\xAA' * 4 + msg + b'\x55' * 4)
        for r in range(64): sim.R[r] = 0x1000 + r
        sim.R[4] = BUF; sim.R[S.ridx(1, 4)] = 12; sim.R[S.ridx(1, 3)] = RET
        got.clear()
        sim.run(O.ORANGE, RET, max_cycles=sim.cycle + 1000)
        ok = (got.get('msg') == b'\x88\x01\x08' + want(leds) + b'\xF7' and got['a4'] == BUF and got['b4'] == 12 and got['b3'] == RET
              and bytes(sim.read(BUF - 4, 4)) == b'\xAA' * 4 and bytes(sim.read(BUF + 12, 4)) == b'\x55' * 4)
        if not ok and bad is None: bad = (leds.hex(), got.get('msg', b'').hex())
    check(f'{name}: {len(cases)} LED states: green keys gain red, nothing else changes, send gets the same arguments' + (f' (first bad: {bad})' if bad else ''), bad is None)

ran = 0
for name, rel in (('stock', 'fw/R8SYS.BIN'), ('launcher', 'out/R8SYS.BIN')):
    p = os.path.join(W, rel)
    if os.path.exists(p): run(name, p); ran += 1
if not ran: print('SKIP no firmware image (fw/R8SYS.BIN)'); sys.exit(0)
print('FAILURES:', fails if fails else 'none'); sys.exit(1 if fails else 0)
