#!/usr/bin/env python3
"""Orange instead of green on the track status keys and MASTER, for Zoom R8 firmware v1.17.

The stock firmware keeps the panel LED state in 8 bytes at 0xC0603208 and sends it with panel command 88
(`88 01 08 b0..b7 F7`, appendix A). Each status key has a red and a green LED; orange is both. The function at
0xC07BB858 copies the 8 bytes into a message on its stack and calls the panel send routine (0xC07F6240) at
0xC07BB8C8. This patch points that one call at a few instructions in the cave, which set a key's red bit wherever
its green bit is set (in the message only; the firmware's own state is untouched) and then continue into the send
routine. Red stays red, off stays off, green becomes orange. PLAY, STOP, REC and ON/OFF have one LED each and do
not change.

It applies to the stock image or to one already patched by utilmenu.py (the launcher): it uses the end of the
same cave, which the launcher leaves free.
Usage: python3 orangeleds.py IN/R8SYS.BIN OUT/R8SYS.BIN"""
import os, struct, sys, hashlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import r8fw, asm6x
from faderbar import file_map, asm6x_sext
from menudump import CAVE_END

SITE = 0xc07bb8c8                       # CALLP panel_send in the LED sender
PANEL_SEND = 0xc07f6240                 # (A4 = message, B4 = length)
ORANGE = 0xc06d9d60                     # the last 128 bytes of the cave (CAVE_END = 0xC06D9DE0)
# message bytes 3..10 are b0..b7: (red byte, green byte, bits that are status-key LEDs)
PAIRS = ((3, 4, 7), (5, 6, 3), (7, 8, 3), (9, 10, 3))     # tracks 1/5/MASTER, 2/6, 3/7, 4/8

def build():
    asm6x.L_OPS.setdefault('or', 0b1111111)
    a = asm6x.Asm(ORANGE)
    a.label('orange')
    for red, green, mask in PAIRS:
        a.ldst2('ldbu', 'A4', red, 'A0'); a.ldst2('ldbu', 'A4', green, 'A1'); a.mvkl(mask, 'A7'); a.nop(3)
        a.l('and', 'A7', 'A1', 'A1'); a.l('or', 'A0', 'A1', 'A0')
        a.ldst2('stb', 'A4', red, 'A0')
    a.b(PANEL_SEND); a.nop(5)           # B3 still holds the caller's return address
    code = a.assemble()
    assert ORANGE + len(code) <= CAVE_END, hex(ORANGE + len(code))
    return code, a

def patch(image):
    d = bytearray(image)
    off = file_map(d)
    code, a = build()
    o = off(ORANGE, len(code))
    assert all(b < 0x80 for b in d[o:o + len(code)]), 'the cave end is not the stock text any more'
    so = off(SITE, 4)
    w = struct.unpack_from('<I', d, so)[0]
    assert (w >> 28) == 1 and (w >> 2) & 0x1f == 0b00100, f'unexpected word at the site: {w:#x}'
    assert ((SITE & ~31) + (asm6x_sext((w >> 7) & 0x1fffff, 21) << 2)) & 0xffffffff == PANEL_SEND, 'the site calls something else'
    d[o:o + len(code)] = code
    disp = (a.labels['orange'] - (SITE & ~31)) // 4
    struct.pack_into('<I', d, so, (w & ~(0x1fffff << 7)) | ((disp & 0x1fffff) << 7))
    struct.pack_into('<I', d, 0x34, r8fw.checksum(d))
    return bytes(d), (o, len(code)), so

if __name__ == '__main__':
    src, dst = sys.argv[1:3]
    image = open(src, 'rb').read()
    out, (co, cl), so = patch(image)
    diff = [i for i in range(len(out)) if out[i] != image[i]]
    assert all(co <= i < co + cl or so <= i < so + 4 or 0x34 <= i < 0x38 for i in diff)
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    open(dst, 'wb').write(out)
    print(f'cave {cl} bytes at {ORANGE:#x}; {len(diff)} bytes changed')
    print('sha256', hashlib.sha256(out).hexdigest())
