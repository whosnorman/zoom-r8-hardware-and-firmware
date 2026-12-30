# FREEDOOM app: working notes (state on 2026-12-30)

Handoff notes for picking this work up in a new session. The design is in `README.md`; this file is the state,
what was learned, and what is next.

## State

- Nothing of this work is committed. Untracked: `cbuild/doom/`, `tools/test_freedoom.py`. Modified:
  `tools/sim674.py` (the `ADDSUB` instruction was added; `test_sim674`, `test_audio`, `test_padtest` still pass).
- The R8 runs the launcher (flashed by the owner from stock 1.17, reported working). The stock image is in
  `fw/R8SYS.BIN`.
- On the card (`ZOOMDOOM`, 128 GB FAT32): `R8APPS/FREEDOOM.BIN` is the build with music, the text menu, sharpening
  and the fader/wheel controls (SHA-256 starts `eea310e779e4`); `DOOM/FREEDOOM.WAD` is Freedoom 0.13.0 phase 1
  (starts `7323bcc168c5`). Loading from the 128 GB card works (confirmed on hardware: the game ran).
- **Not yet on the card:** the newer build in `cbuild/doom/out/FREEDOOM.BIN` (512,496 bytes), which adds the
  **Controls** row to the main menu. It passes `tools/test_freedoom.py`. Copying it needs the card in the Mac and
  the owner's go; replace only `R8APPS/FREEDOOM.BIN`, compare checksums, eject, confirm the eject.
- The build of 2026-12-29 with music/text menu/sharpening has not been reported on by the owner yet. Open questions
  for them: is the text menu readable; is the repeated strip on the right gone; which fader 7 setting reads best;
  does the music play, at what level against the effects, any crackling; is it still smooth with music; do fader 2,
  the wheel and UP (doors) behave.

## How to build and test

```sh
CGT=/Applications/ti/ti-cgt-c6000_8.5.1.LTS ./cbuild/doom/build.sh      # the compiler here is 8.5.1, not the 8.5.0 the writeup names
cd tools && python3 test_freedoom.py > out/test-logs/test_freedoom.log 2>&1   # about 11 minutes; pictures in tools/out/freedoom/
```

- Pass `CGT=...` to every build **and** to `tools/run_tests.py` (`test_sim674` looks for `dis6x` there).
- The engine source is in the repository (`cbuild/doom/engine/`, see `engine/ORIGIN.md`). `./cbuild/doom/fetch.sh`
  downloads only the data file, into `vendor/` (git-ignored); the build runs it when the file is missing.
- Look at the PNGs after a run: the checks cannot judge legibility.

## What was learned

Hardware and platform:
- **MAR194 must be set by the app** (`REG(0x01848308) = 1` in `r8/boot.c`): stock sets MAR192, 193 and 195 only, and
  the data file occupies 0xC1000000–0xC2FFFFFF. The game runs on hardware with it set; it was never tried without
  (inferred that it is needed).
- The 128 GB card (32 K clusters) reads correctly with the project's `fat.c`/`sd.c` (confirmed on hardware, read only).
- The panel reports every fader's position at start-up, and the board model reports them all as 0. A test that
  uses faders must send positions first (`C3`–`CB`), or MASTER = 0 silences the output and fader 2 = 0 walks
  backwards. This cost two test runs.
- App size limit is 524,288 bytes for the whole file (the chooser's loader). The app is at 512,496: about 11 KB
  left. The engine's `.text` and `.const` in the app DDR window are the bulk.

Compiler and simulator:
- No SPLOOP and no compact instructions (neither the loader's checks nor `sim674` accept them). TI's
  `__c6xabi_strasgi_64plus` uses SPLOOP, hence our own `strasg.asm`.
- `r8rts.lib` has no `__c6xabi_fixdu` (double to unsigned). Convert through `s32` instead.
- TI's `<string.h>` defines inline functions that clash with `r8/libc.c`; that file declares its own prototypes.
- `sim674` lacked `ADDSUB` (.L unit, opcode field 0001100); added. Other C64x+ instructions the engine uses
  (`MPY32*`, `ROTL`, `MVD`, `PACK*`) were already there.
- In the simulator the first frame comes after about 107 M cycles; a level frame costs about 3 M cycles.

Picture:
- The scaler's column table was `u8` and wrapped after source column 255, so the right fifth of the LCD repeated
  the left. Fixed (`u16`); `test_freedoom.py` checks the halves differ. The owner's photo showed the seam.
- Without automatic exposure the picture is almost all dark. `dm_blit` stretches between the 3rd and 97th
  percentile of each frame, smoothed over frames.
- The engine's menu lettering is three LCD rows high after scaling and cannot be read at any contrast. The menus
  are drawn as text from the engine's globals (`currentMenu`, `itemOn`, `messageToPrint`, `messageString`,
  `savegamestrings`, the `*Def` menus), which are not `static` in `m_menu.c`, so the engine stays unmodified.
  `plat.c` mirrors `menu_t`/`menuitem_t`; if the pinned engine commit changes, check those layouts.
- Sharpening before the dither (fader 7) makes outlines clearer and the picture grainier in the simulator. Whether
  it helps on the real LCD is not yet known.

Sound:
- The music lumps in Freedoom are standard MIDI files (`MThd`), all 41 of them, so no MUS conversion is needed.
  `GENMIDI` (OPL instrument data) is present; `r8/mus.c` uses it for a simplified two-operator FM synthesizer.
- Music level: one FM voice peaks near 2^18 before the master gain against 2^20 for a full effect voice, at the
  engine's default music volume. Untuned by ear.
- The synthesizer runs in the audio interrupt at 22.05 kHz, 12 voices. If the owner reports crackling or slowdown,
  reduce `NV` first.

Controls:
- Fader 2 and the wheel reach the engine as mouse events (`ev_mouse`: data2 turns, data3 walks; 50 is full walking
  speed). They are only posted in a level, because the engine's menu also reads mouse movement.
- `key_up = 0` frees UP for "use" in the fader/wheel set; the Controls row restores it for the keys set.
- The Controls row is not an engine menu item: `menu_key` in `plat.c` holds its own cursor flag and swallows keys
  while the cursor is on it. The choice is not stored (the in-memory files are lost at power-off).

Working with the owner:
- They do not want the R8 bricked: every card write needs their go, each time, and they do all hardware steps.
- The guard hook blocks any command that even names the forbidden boot files; do not put those names in commands.
- They prefer a progress note about every five minutes during long runs, not per-event output.
- They supply no files: everything comes from `fetch.sh`. R8 build only; no desktop build.

## Next

1. With the owner's go, put the Controls build on the card and collect their report on the questions above.
2. Possible follow-ups: tune the music level and sharpening default from their report; keep settings across power-off
   (would need a file write on the card, which this app does not do today); writeup and tool docs for the port;
   commit when asked.
3. **Orange instead of green on the status keys (built, simulated, not yet flashed).** `tools/orangeleds.py`
   patches one call in the stock LED sender so the message to the panel has a key's red bit set wherever its green
   bit is set; `tools/test_orangeleds.py` passes on the stock and the launcher image. The image to flash is
   `out/orange/R8SYS.BIN` (the launcher plus this patch; `out/` is git-ignored). Correction to an earlier note: the
   LEDs are the `88` message from 0xC0603208; the `89` message from 0xC0603210 is something else. Only the inserted
   code was simulated (the stock function around it uses compact instructions, which `sim674` does not run), so
   the first run on the R8 is the real test. Whether stock ever shows orange itself was not established; if it
   does, that state now looks the same as green. Flashing is the owner's step, with the AC adapter; the way back
   is the launcher image (`out/R8SYS.BIN`) or Zoom's file (`fw/R8SYS.BIN`).

## Stock-firmware features the owner wants next

- Status-key lights orange where they are green today (item 3): built, waiting for the card and a flash.
- (Tap to tempo was asked for and dropped: the owner confirmed on hardware that tapping TEMPO already sets the tempo in stock 1.17.)
- **Stem splitter** (asked for 2026-12-30, not started). Feasibility, not measured: splitting a mix into vocals,
  drums, bass and the rest with today's neural models is far beyond a 360 MHz DSP with 64 MB of RAM, so a
  quality splitter is not realistic on the R8 itself. What could work is a utility that does a crude offline
  split of a stereo file into new tracks (centre against sides, plus low / high bands), or doing the real split on
  a computer and writing the stems into the project's track files on the card.
