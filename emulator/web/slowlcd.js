// The R8's LCD is slow: each pixel approaches its new state exponentially.
// These two numbers are an estimate, fitted to the trail of Pong's ball on one real R8 (README.md, "The slow LCD").
// tools/panel.py reads them from this file.
export const DARKEN_MS = 45, CLEAR_MS = 50;

/** level[y * 128 + x] is a pixel's darkness, 0 to 1. Times are in ms, and any spacing between calls gives the same result. */
export function slowLcd() {
  const level = new Float32Array(8192), goal = new Uint8Array(8192); let t = 0;
  function advance(now) {                                            // returns whether any pixel is still changing
    const darken = Math.exp((t - now) / DARKEN_MS), clear = Math.exp((t - now) / CLEAR_MS); let changing = false; t = now;
    for (let i = 0; i < 8192; i++) {
      const left = (goal[i] - level[i]) * (goal[i] ? darken : clear);
      if (Math.abs(left) < .004) level[i] = goal[i]; else { level[i] = goal[i] - left; changing = true; }      // under one grey level: done
    }
    return changing;
  }
  return { level, advance,
    show(bytes, now, instant) {                                      // a new picture, 1024 bytes in the ST7565's page format
      advance(now);
      for (let i = 0; i < 8192; i++) goal[i] = bytes[(i >> 10) * 128 + (i & 127)] >> (i >> 7 & 7) & 1;
      if (instant) level.set(goal);
    } };
}
