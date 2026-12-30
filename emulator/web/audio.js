// Sound out of the emulator (and optionally in), through AudioWorklets with a small jitter buffer.
const WORKLET = `
class Player extends AudioWorkletProcessor {
  constructor() {
    super(); this.N = 1 << 16; this.b = new Float32Array(this.N * 2); this.w = 0; this.r = 0; this.fs = 44100; this.on = false;
    this.port.onmessage = ({ data }) => {
      this.fs = data.fs; const s = data.pcm, n = s.length >> 1;
      for (let i = 0; i < n; i++) { const k = (this.w++ % this.N) * 2; this.b[k] = s[2 * i] / 32768; this.b[k + 1] = s[2 * i + 1] / 32768; }
      if (this.w - this.r > this.fs * 0.2) this.r = this.w - this.fs * 0.06;        // too far behind: catch up
    };
  }
  process(_, [out]) {
    const L = out[0], R = out[1] || out[0];
    if (!this.on && this.w - this.r > this.fs * 0.05) this.on = true;               // (re)start with 50 ms in hand
    if (!this.on) return true;
    const have = this.w - this.r, step = this.fs / sampleRate * (1 + Math.max(-0.004, Math.min(0.004, (have / this.fs - 0.06) * 0.1)));
    for (let i = 0; i < L.length; i++) {
      if (this.w - this.r < 2) { this.on = false; break; }
      const f = Math.floor(this.r), t = this.r - f, a = (f % this.N) * 2, c = ((f + 1) % this.N) * 2;
      L[i] = this.b[a] + (this.b[c] - this.b[a]) * t; R[i] = this.b[a + 1] + (this.b[c + 1] - this.b[a + 1]) * t; this.r += step;
    }
    return true;
  }
}
class Recorder extends AudioWorkletProcessor {
  constructor() { super(); this.t = 0; this.p = [0, 0]; this.o = []; }
  process([inp]) {
    if (!inp.length) return true;
    const l = inp[0], r = inp[1] || inp[0], step = sampleRate / 44100;
    for (let i = 0; i < l.length; i++) {
      while (this.t < 1) { for (const [k, x] of [l[i], r[i]].entries()) this.o.push(Math.max(-1, Math.min(1, this.p[k] + (x - this.p[k]) * this.t)) * 32767); this.t += step; }
      this.t -= 1; this.p = [l[i], r[i]];
    }
    if (this.o.length >= 1024) { this.port.postMessage(Int16Array.from(this.o)); this.o = []; }
    return true;
  }
}
registerProcessor('r8-player', Player); registerProcessor('r8-recorder', Recorder);`;

let ctx, player, gain, ready, mic;
export const available = () => window.isSecureContext && 'audioWorklet' in AudioContext.prototype;
function start() {
  return ready ??= (async () => {
    ctx = new AudioContext({ latencyHint: 'interactive' });
    ctx.resume(); const url = URL.createObjectURL(new Blob([WORKLET], { type: 'text/javascript' }));
    await ctx.audioWorklet.addModule(url); URL.revokeObjectURL(url);
    player = new AudioWorkletNode(ctx, 'r8-player', { numberOfInputs: 0, outputChannelCount: [2] });
    gain = ctx.createGain(); gain.gain.value = 0; player.connect(gain).connect(ctx.destination);
  })();
}
export const resume = () => ctx?.resume();
export async function setVolume(v) { await start(); resume(); gain.gain.setTargetAtTime(v * v, ctx.currentTime, 0.015); }
export function play(fs, pcm) { player?.port.postMessage({ fs, pcm }, [pcm.buffer]); }
export async function setMic(on, send) {
  if (!on) { mic?.stream.getTracks().forEach(t => t.stop()); mic?.src.disconnect(); mic = null; return; }
  const stream = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: false, noiseSuppression: false, autoGainControl: false } });
  await start();
  const src = ctx.createMediaStreamSource(stream), rec = new AudioWorkletNode(ctx, 'r8-recorder', { numberOfOutputs: 0 });
  rec.port.onmessage = e => { const b = new Uint8Array(2 + e.data.byteLength); b[0] = 5; b.set(new Uint8Array(e.data.buffer), 2); send(b); };
  src.connect(rec); mic = { stream, src };
}
