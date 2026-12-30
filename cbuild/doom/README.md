# FREEDOOM on the R8

An app (way 4 in the writeup, section 7) that runs the open-source Doom engine with the Freedoom game data on the
R8's 128 × 64 LCD, with sound effects on the headphones and line out.

- **Engine:** [doomgeneric](https://github.com/ozkl/doomgeneric), GPL-2, compiled unchanged. Its source is in
  `engine/` with its licence (`engine/ORIGIN.md` says which version).
- **Game data:** [Freedoom](https://freedoom.github.io) 0.13.0, phase 1 (`freedoom1.wad`), a free data set with its
  own art, levels and sounds, under a BSD-style licence. It is 28 MB and not stored in this repository: `fetch.sh`
  downloads it into `vendor/` (see "Getting the game data" below).
- **Our part:** `r8/` (the platform layer and a small C library), `l2.cmd`, `entry.asm`, `vectors.asm`,
  `strasg.asm`. Because they are linked with the GPL engine, a built `FREEDOOM.BIN` is covered by the GPL-2.

## Build and install

```sh
./cbuild/doom/build.sh                 # downloads the game data on the first run; writes cbuild/doom/out/FREEDOOM.BIN
```

### Getting the game data

`build.sh` runs `fetch.sh` when `vendor/freedoom1.wad` is missing. To get it by hand instead:

1. Download `freedoom-0.13.0.zip` from the Freedoom project's release page:
   <https://github.com/freedoom/freedoom/releases/tag/v0.13.0> (the project's site is <https://freedoom.github.io>).
2. Take `freedoom1.wad` out of the archive and put it at `cbuild/doom/vendor/freedoom1.wad` (keep `COPYING.txt`
   next to it).
3. Check it: `shasum -a 256 cbuild/doom/vendor/freedoom1.wad` must print
   `7323bcc168c5a45ff10749b339960e98314740a734c30d4b9f3337001f9e703d`.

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
| F1 (AUTO PUNCH I/O) | next picture: lines (at start), inverted dither, normal dither |
| Fader 7 | lines: detail, in three steps (which height changes get a line). Dither: edge emphasis |
| Fader 8 | dither: brightness. No effect on the lines |
| MASTER fader | volume |

The main menu has an added row, **Controls**: ENTER on it switches between this set (`fader+wheel`) and the first
set (`keys`: UP / DOWN walk, the wheel changes weapon, ENTER and UP do nothing in a level, fader 2 is ignored).
The choice is not kept after power-off.

Leave through the menu (EXIT, Quit Game, then the first key under the screen for "yes"), or with the power switch.

## How it fits

- The engine draws 320 × 200 in 256 colours. For the dithered pictures `r8/blit.c` averages blocks of 2–3 × 3–4 pixels to brightness and
  dithers to one bit. The game's status bar is unreadable at that size, so the view fills the frame and
  `r8/plat.c` draws health (bottom left) and ammunition (bottom right) in 3 × 5 digits.
- Sound effects are mixed in an 8 kHz timer interrupt (`r8/snd.c`), 16 voices, resampled to 44.1 kHz.
- Music (`r8/mus.c`): the data file's music lumps are standard MIDI files. A small player reads them in the same
  interrupt and drives a 12-voice two-operator FM synthesizer whose instruments come from the data file's `GENMIDI`
  lump. It follows the instruments' envelopes, levels, multipliers, waveforms and feedback, but it is not an OPL
  emulation: no tremolo, vibrato or key scaling, and only the first voice of two-voice instruments.
- The menu is drawn as text in the R8's font from the engine's menu state (`text_menu` in `r8/plat.c`): the engine's
  own menu lettering is three LCD rows high after scaling and cannot be read. The help pictures are still scaled.
- In a level the default picture is a line drawing (`r8/lines.c`), light on dark. It is not made from the engine's
  frame: after each frame the engine's list of visible walls (`drawsegs`) is projected again at 128 × 64 and a
  2-pixel line is drawn wherever two surfaces meet. Enemies, barrels, pickups and shots are solid light shapes with
  a dark gap around them; scenery and half-invisible enemies are outlines; corpses are left out. Doors have slats. The weapon
  is an outline that turns solid while it fires. The walking bob is left out, and when a wall fills the view its
  joints are drawn so that turning still shows. On average 7–12 % of the pixels change from one frame to the next in
  the game's own demos, against 18–22 % for the dithered picture.
- The title, the map, the intermission and the help pictures are always dithered; F1 switches a level to the
  dithered picture too. In the first two pictures the whole screen is sent inverted (`dm_flush` in `r8/blit.c`), so
  text is light on dark and dithered pictures are negatives.
- The dithered picture is sharpened before dithering (fader 7 sets how much), so edges survive on a 1-bit panel.
- Saved games are kept in memory until power-off. Nothing is written to the card.
- Memory: drivers, the interrupt, the line picture and the column and span drawing loops in L2; the rest of the engine in the app DDR
  window; the data file at 0xC1000000; the engine's zone (12 MB) at 0xC3000000.
