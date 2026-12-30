# FREEDOOM on the R8

An app (way 4 in the writeup, section 7) that runs the open-source Doom engine with the Freedoom game data on the
R8's 128 × 64 LCD, with sound effects on the headphones and line out.

- **Engine:** [doomgeneric](https://github.com/ozkl/doomgeneric), GPL-2, compiled unchanged. `fetch.sh` downloads it
  into `vendor/`; it is not part of this repository.
- **Game data:** [Freedoom](https://freedoom.github.io) 0.13.0, phase 1 (`freedoom1.wad`), a free data set with its
  own art, levels and sounds, under a BSD-style licence. Also fetched, not included.
- **Our part:** `r8/` (the platform layer and a small C library), `l2.cmd`, `entry.asm`, `vectors.asm`,
  `strasg.asm`. Because they are linked with the GPL engine, a built `FREEDOOM.BIN` is covered by the GPL-2.

## Build and install

```sh
./cbuild/doom/build.sh                 # fetches on the first run; writes cbuild/doom/out/FREEDOOM.BIN
```

On the card: `R8APPS/FREEDOOM.BIN`, and the data as `DOOM/FREEDOOM.WAD` (a copy of `vendor/freedoom1.wad`).
Start it from TOOL → SD CARD → RUN APP. The data file (28 MB) is read into memory first, which takes a few seconds.

## Controls

| Control | Does |
| --- | --- |
| Fader 2 | walk: the middle stands still, up is forward, down is back |
| Wheel | turn left / right (menu: move) |
| ENTER, REC, or any pad | fire (menu: ENTER selects) |
| UP, or PLAY | open doors, use switches (menu: UP moves) |
| DOWN | menu: move |
| LEFT / RIGHT | turn (menu: change a setting) |
| REW / FF | step left / right |
| STOP (held) | run |
| EXIT | menu / back |
| Track status keys 1–7 | weapons 1–7 |
| Keys under the screen | yes · map · no · gamma |
| Fader 7 | edge emphasis of the picture |
| Fader 8 | picture brightness |
| MASTER fader | volume |

The main menu has an added row, **Controls**: ENTER on it switches between this set (`fader+wheel`) and the first
set (`keys`: UP / DOWN walk, the wheel changes weapon, ENTER and UP do nothing in a level, fader 2 is ignored).
The choice is not kept after power-off.

Leave through the menu (EXIT, Quit Game, then the first key under the screen for "yes"), or with the power switch.

## How it fits

- The engine draws 320 × 200 in 256 colours. `r8/blit.c` averages blocks of 2–3 × 3–4 pixels to brightness and
  dithers to one bit. The game's status bar is unreadable at that size, so the view fills the frame and
  `r8/plat.c` draws health (bottom left) and ammunition (bottom right) in 3 × 5 digits.
- Sound effects are mixed in an 8 kHz timer interrupt (`r8/snd.c`), 16 voices, resampled to 44.1 kHz.
- Music (`r8/mus.c`): the data file's music lumps are standard MIDI files. A small player reads them in the same
  interrupt and drives a 12-voice two-operator FM synthesizer whose instruments come from the data file's `GENMIDI`
  lump. It follows the instruments' envelopes, levels, multipliers, waveforms and feedback, but it is not an OPL
  emulation: no tremolo, vibrato or key scaling, and only the first voice of two-voice instruments.
- The menu is drawn as text in the R8's font from the engine's menu state (`text_menu` in `r8/plat.c`): the engine's
  own menu lettering is three LCD rows high after scaling and cannot be read. The help pictures are still scaled.
- The picture is sharpened before dithering (fader 7 sets how much), so edges survive on a 1-bit panel.
- Saved games are kept in memory until power-off. Nothing is written to the card.
- Memory: drivers, the interrupt and the column and span drawing loops in L2; the rest of the engine in the app DDR
  window; the data file at 0xC1000000; the engine's zone (12 MB) at 0xC3000000.
