# R8 emulator

Runs this repository's apps on the computer, with a 3D R8 in the browser to play them on. The emulation is a headless
Rust program; the page only draws the LCD and LEDs it is sent, plays the sound, and sends back what you press.

## Running it

You need [Rust](https://rustup.rs) and Python 3, and at least one app: build the chooser (`cbuild/chooser/build.sh`) and
the apps you want as in [Getting started](../writeup/getting-started.md). Zoom's firmware file is not needed to run them.

```sh
cd emulator
python3 mkcard.py                  # card.img: the chooser, every app built so far, a few loops for the sampler
cargo run --release -- serve       # then open http://localhost:8088 (only this computer can reach it)
```

- `--app ../cbuild/forth/out/APP.BIN` starts one app directly; without it the chooser starts, as from RUN APP.
- After rebuilding an app, run `mkcard.py --force`. It replaces the card, and with it anything apps saved there.
- To add an app of your own, add its line to `APPS` in `mkcard.py`.
- Dragging the background turns the view, "Keys" lists the keyboard shortcuts, and "Console" is the USB serial port
  (the Forth prompt).

## What is emulated

The C674x at 360 MHz, both memories, the LCD, the panel (keys, pads, faders, wheel, LEDs), the SD card with writes, audio
out and line in, timer 1, the audio clock chip, the watchdog reset, the power switch, and USB with a computer that opens
the serial port. The models follow `tools/r8board.py`, `r8sd.py` and `r8usb.py`.

Not emulated: Zoom's firmware (leaving an app restarts the chooser instead), USB mass storage, cache and memory delays,
the battery, and the input section's knobs and switches.

The status line shows how much of the DSP's 360 MHz the program gets. When the computer cannot supply all of it, the
program runs slower while timers and sound stay on time. Freedoom gets about half on an M1 Max, at 30 pictures a second
or more.

### The slow LCD

The real screen blurs what moves. The page shows this by default; "Slow LCD on" in the control bar turns it off. Each pixel
approaches its new state exponentially, with 45 ms for darkening and 50 ms for clearing (`web/slowlcd.js`).

Nobody has measured these. On a real R8, Pong's light 6-pixel ball at 72 to 115 pixels/s leaves at most a fuzzy trail 1 to
1.5 balls long; with 45 ms the trail fades below 10% after 1.1 to 1.6. The clearing time is a guess. The model does not
explain why a dark ball on a light screen looked quite faded on the R8 even at 24 pixels/s: it predicts nearly full contrast.
So prefer light on dark for things that move, and check on the hardware.

In the page, `r8.lcd` holds the exact pixels the program wrote and `r8.panel` what the eye sees (darkness 0 to 255, at
`y * 128 + x`). Without a browser, `tools/panel.py` records a running emulator and writes PNGs of the slow screen:

```sh
python3 tools/panel.py record 8088 3 pong.lcd    # 3 seconds; messages to send first, such as key presses, can follow
python3 tools/panel.py show pong.lcd out         # out/sheet.png and single pictures; times in seconds can follow
```

## Tests

The browser tests need [Bun](https://bun.sh) and Google Chrome.

```sh
cargo build --release
python3 test/lockstep.py blippoo/BLIPPOO   # registers compared with tools/sim674.py every 500 cycles, 45 s
bun test/e2e.ts                            # every built app, through the page; screenshots in test/out
bun test/viewer-check.ts test/out          # the page alone, against viewer-mock.ts
```
