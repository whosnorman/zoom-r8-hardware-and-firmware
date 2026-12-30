/* FREEDOOM app, music (L2, runs in the interrupt): a standard MIDI file player and a small two-operator FM
   synthesizer that takes its instruments from the data file's GENMIDI lump (the OPL register values the game's
   music was written for). It is not an OPL emulation: envelopes, levels, multipliers, waveforms, feedback and the
   FM/additive connection are followed; tremolo, vibrato, key scaling and the second voice of two-voice instruments
   are left out. 12 voices at 22.05 kHz, interpolated to the 44.1 kHz output by snd.c. */
#include "hw.h"
#include "r8doom.h"

#define FSYN 22050
#define NV 12
#define ATT_MAX (511 << 16)                 /* attenuation in units of 0.1875 dB, 16 fraction bits */
enum { OFF, ATTACK, DECAY, SUSTAIN, RELEASE };
typedef struct { u32 ph, inc; u32 lvl, ak, dr, rr, sl; s32 tl; u8 state, wave, hold; } oper;
typedef struct { oper m, c; u8 on, key, chan, note, fb, add; u8 amp, pl, pr; u32 age; s32 o1, o2; u32 base, m2m, m2c; } voice;
static voice vv[NV];
static s16 stab[1024];
static u16 gtab[512];
static u32 finc[128];                       /* phase step of each MIDI note at FSYN */
static const u8 *genmidi;
static u32 age;

typedef struct { const u8 *p, *end; u32 wait; u8 run, done; } track;
#define NT 32
static track tr[NT];
static const u8 *song; static u32 song_len;
static u32 ntr, division, tpf, acc;         /* tpf: ticks per output frame, 24 fraction bits */
static volatile int playing, paused, looping;
static int musvol = 100;
static u8 prog[16], cvol[16], cexp[16], cpan[16]; static s16 bend[16];
static s32 prev_l, prev_r, cur_l, cur_r; static u32 half;

void mus_init(const u8 *gm)
{
    double s = 0.0, c = 1.0, g = 32767.0, f = 8.1757989156 * 4294967296.0 / FSYN;
    for (int i = 0; i < 1024; i++) {
        stab[i] = (s16)(s * 32767.0);
        double n = s * 0.9999811752826011 + c * 0.006135884649154475;
        c = c * 0.9999811752826011 - s * 0.006135884649154475; s = n;
    }
    for (int i = 0; i < 512; i++) { gtab[i] = (u16)(s32)g; g *= 0.978644646; }
    for (int i = 0; i < 128; i++) { finc[i] = f < 2147483647.0 ? (u32)(s32)f : 0x7FFFFFFFu; f *= 1.0594630943592953; }
    genmidi = gm && gm[0] == '#' && gm[1] == 'O' && gm[2] == 'P' && gm[3] == 'L' ? gm + 8 : 0;
}

/* ---- the synthesizer */
static const u8 MULT2[16] = { 1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30 };
static void op_setup(oper *o, const u8 *r)      /* r: 20-reg, 60-reg, 80-reg, waveform, key scale, level */
{
    u32 ar = r[1] >> 4, dr = r[1] & 15, sl = r[2] >> 4, rr = r[2] & 15;
    /* attack: an exponential approach, about 2.83 s at rate 1, halving per step; decay/release: linear in dB,
       about 39.3 s for the full range at rate 1, halving per step */
    o->ak = ar == 0 ? 0 : ar >= 14 ? 16384 : (u32)84 << (ar - 1) > 16384 ? 16384 : (u32)84 << (ar - 1);
    o->dr = dr ? (u32)39 << (dr - 1) : 0;
    o->rr = rr ? (u32)39 << (rr - 1) : 0;
    o->sl = sl == 15 ? ATT_MAX : sl * 16u << 16;
    o->tl = (r[5] & 63) * 4;
    o->wave = r[3] & 3; o->hold = (r[0] >> 5) & 1;
    o->ph = 0; o->lvl = ATT_MAX; o->state = o->ak ? ATTACK : OFF;
    if (ar == 15) { o->lvl = 0; o->state = DECAY; }
}
static inline s32 op_out(oper *o, u32 index)
{
    switch (o->state) {
    case ATTACK: { u32 d = ((o->lvl >> 8) * o->ak >> 12) + 256; if (d >= o->lvl) { o->lvl = 0; o->state = DECAY; } else o->lvl -= d; break; }
    case DECAY: o->lvl += o->dr; if (o->lvl >= o->sl) { o->lvl = o->sl; o->state = o->hold ? SUSTAIN : RELEASE; } break;
    case RELEASE: o->lvl += o->rr; if (o->lvl >= ATT_MAX) { o->lvl = ATT_MAX; o->state = OFF; } break;
    case OFF: return 0;
    }
    s32 a = (s32)(o->lvl >> 16) + o->tl;
    if (a >= 511) return 0;
    index &= 1023;
    s32 w = stab[index];
    if (o->wave == 1) { if (index & 512) w = 0; }
    else if (o->wave == 2) { if (w < 0) w = -w; }
    else if (o->wave == 3) { if (index & 256) w = 0; else if (w < 0) w = -w; }
    return w * gtab[a] >> 15;
}
static void set_pitch(voice *v)
{
    s32 b = bend[v->chan];                      /* +-8192 = +-2 semitones, linear between */
    u32 f = v->base;
    if (b > 0) f += (u32)(((unsigned long long)f * (u32)(b * 8025 >> 13)) >> 16);
    else if (b < 0) f -= (u32)(((unsigned long long)f * (u32)(-b * 7150 >> 13)) >> 16);
    v->m.inc = (f >> 1) * v->m2m; v->c.inc = (f >> 1) * v->m2c;
    if (v->m.inc > 0x7FFFFFFFu) v->m.inc = 0x7FFFFFFFu;
    if (v->c.inc > 0x7FFFFFFFu) v->c.inc = 0x7FFFFFFFu;
}
static void set_amp(voice *v, int vel)
{
    u32 a = (u32)vel * cvol[v->chan] * cexp[v->chan] / (127 * 127);        /* 0..127 */
    v->amp = (u8)(a * a / 127);                                           /* amplitude follows the square */
    u32 p = cpan[v->chan];
    v->pl = (u8)(p > 64 ? 127 - (p - 64) * 2 : 127); v->pr = (u8)(p < 64 ? p * 2 : 127);
}
static void note_off(int ch, int note)
{
    for (int i = 0; i < NV; i++) if (vv[i].on && vv[i].key && vv[i].chan == ch && vv[i].note == note) {
        vv[i].key = 0;
        if (vv[i].m.state != OFF) vv[i].m.state = RELEASE;
        if (vv[i].c.state != OFF) vv[i].c.state = RELEASE;
    }
}
static void note_on(int ch, int note, int vel)
{
    if (!genmidi) return;
    const u8 *ins; int n = note;
    if (ch == 9) { if (note < 35 || note > 81) return; ins = genmidi + 36 * (128 + note - 35); }
    else ins = genmidi + 36 * prog[ch];
    const u8 *r = ins + 4;                       /* the first voice: modulator 0..5, feedback 6, carrier 7..12, offset 14 */
    if ((ins[0] & 1) || ch == 9) n = ins[3];
    else n += (s16)(r[14] | r[15] << 8);
    while (n < 0) n += 12; while (n > 127) n -= 12;
    int best = 0; u32 score = 0;
    for (int i = 0; i < NV; i++) {              /* a free voice, else the oldest released one, else the oldest */
        u32 s = !vv[i].on ? 0xFFFFFFFFu : (age - vv[i].age) / 2 + (vv[i].key ? 0 : 0x40000000u);
        if (s > score) { score = s; best = i; }
    }
    voice *v = &vv[best];
    v->on = 0;
    v->chan = (u8)ch; v->note = (u8)note; v->key = 1; v->age = age++; v->o1 = v->o2 = 0;
    v->fb = (r[6] >> 1) & 7; v->add = r[6] & 1;
    op_setup(&v->m, r); op_setup(&v->c, r + 7);
    v->base = finc[n]; v->m2m = MULT2[r[0] & 15]; v->m2c = MULT2[r[7] & 15];
    set_pitch(v); set_amp(v, vel);
    v->on = 1;
}
static void all_off(void) { for (int i = 0; i < NV; i++) vv[i].on = 0; }
static void synth(s32 *l, s32 *r)
{
    s32 sl = 0, sr = 0;
    for (int i = 0; i < NV; i++) {
        voice *v = &vv[i];
        if (!v->on) continue;
        s32 fbk = v->fb ? ((v->o1 + v->o2) >> 3) >> (9 - v->fb) : 0;
        s32 m = op_out(&v->m, (v->m.ph >> 22) + (u32)fbk);
        v->o2 = v->o1; v->o1 = m;
        s32 c = v->add ? op_out(&v->c, v->c.ph >> 22) + m : op_out(&v->c, (v->c.ph >> 22) + (u32)(m >> 3));
        v->m.ph += v->m.inc; v->c.ph += v->c.inc;
        if (v->c.state == OFF && (!v->add || v->m.state == OFF)) { v->on = 0; continue; }
        c = c * v->amp >> 7;
        sl += c * v->pl >> 7; sr += c * v->pr >> 7;
    }
    *l = sl; *r = sr;
}

/* ---- the MIDI file */
static u32 be(const u8 *p, int n) { u32 v = 0; while (n--) v = v << 8 | *p++; return v; }
static u32 varlen(track *t) { u32 v = 0; while (t->p < t->end) { u8 b = *t->p++; v = v << 7 | (b & 0x7F); if (!(b & 0x80)) break; } return v; }
static void set_tempo(u32 us) { if (us) tpf = (u32)((((unsigned long long)division * 1000000u) << 24) / ((unsigned long long)us * 44100u)); }
static void step(track *t)                      /* one event, then the wait before the next */
{
    if (t->p >= t->end) { t->done = 1; return; }
    u8 st = *t->p;
    if (st & 0x80) t->p++; else st = t->run;
    if (st == 0xFF) {
        u8 type = t->p < t->end ? *t->p++ : 0x2F; u32 n = varlen(t);
        if (type == 0x51 && n >= 3) set_tempo(be(t->p, 3));
        if (type == 0x2F || t->p + n > t->end) { t->done = 1; return; }
        t->p += n;
    } else if (st == 0xF0 || st == 0xF7) { u32 n = varlen(t); t->p += n; }
    else if (st >= 0x80) {
        t->run = st;
        int ch = st & 15, a = t->p < t->end ? *t->p++ & 127 : 0, b = 0;
        if ((st & 0xE0) != 0xC0) b = t->p < t->end ? *t->p++ & 127 : 0;
        switch (st >> 4) {
        case 0x8: note_off(ch, a); break;
        case 0x9: if (b) note_on(ch, a, b); else note_off(ch, a); break;
        case 0xB:
            if (a == 7) cvol[ch] = (u8)b; else if (a == 11) cexp[ch] = (u8)b; else if (a == 10) cpan[ch] = (u8)b;
            else if (a == 120 || a == 123) { for (int i = 0; i < NV; i++) if (vv[i].on && vv[i].chan == ch) note_off(ch, vv[i].note); }
            else if (a == 121) { cexp[ch] = 127; bend[ch] = 0; }
            break;
        case 0xC: prog[ch] = (u8)a; break;
        case 0xE: bend[ch] = (s16)((b << 7 | a) - 8192); for (int i = 0; i < NV; i++) if (vv[i].on && vv[i].chan == ch) set_pitch(&vv[i]); break;
        }
    } else { t->done = 1; return; }
    if (t->p >= t->end) { t->done = 1; return; }
    t->wait = varlen(t);
}
static int rewind_song(void)
{
    const u8 *p = song, *end = song + song_len;
    if (song_len < 22 || be(p, 4) != 0x4D546864u) return 0;         /* "MThd" */
    u32 hl = be(p + 4, 4); ntr = be(p + 10, 2); division = be(p + 12, 2);
    if (!division || (division & 0x8000) || ntr > NT) return 0;
    p += 8 + hl;
    u32 n = 0;
    while (n < ntr && p + 8 <= end) {
        u32 len = be(p + 4, 4);
        if (be(p, 4) == 0x4D54726Bu) {                              /* "MTrk" */
            tr[n].p = p + 8; tr[n].end = p + 8 + len > end ? end : p + 8 + len; tr[n].run = 0; tr[n].done = 0;
            tr[n].wait = varlen(&tr[n]); n++;
        }
        p += 8 + len;
    }
    ntr = n;
    for (int c = 0; c < 16; c++) { prog[c] = 0; cvol[c] = 100; cexp[c] = 127; cpan[c] = 64; bend[c] = 0; }
    set_tempo(500000); acc = 0;
    return n > 0;
}
static void tick(void)
{
    int live = 0;
    for (u32 i = 0; i < ntr; i++) {
        track *t = &tr[i];
        int guard = 256;
        while (!t->done && t->wait == 0 && guard--) step(t);
        if (!t->done) { t->wait--; live = 1; }
    }
    if (!live) { all_off(); if (!looping || !rewind_song()) playing = 0; }
}

/* called from the mixer, in the interrupt: frames of output about to be made, then one stereo sample per frame */
void mus_advance(int frames)
{
    if (!playing || paused) return;
    acc += (u32)frames * tpf;
    int guard = 64;
    while (acc >> 24 && guard--) { acc -= 1u << 24; tick(); if (!playing) break; }
}
int mus_frame(s32 *l, s32 *r)                   /* returns 0 when there is nothing to add */
{
    if (!playing || paused) return 0;
    if (!(half++ & 1)) { prev_l = cur_l; prev_r = cur_r; synth(&cur_l, &cur_r); *l = (prev_l + cur_l) >> 1; *r = (prev_r + cur_r) >> 1; }
    else { *l = cur_l; *r = cur_r; }
    *l = *l * musvol >> 3; *r = *r * musvol >> 3;
    return 1;
}

/* ---- from the engine (main loop) */
void mus_stop(void) { unsigned cs = _disable_interrupts(); playing = 0; all_off(); cur_l = cur_r = prev_l = prev_r = 0; _restore_interrupts(cs); }
void mus_play(const u8 *data, u32 len, int loop)
{
    mus_stop();
    unsigned cs = _disable_interrupts();
    song = data; song_len = len; looping = loop; paused = 0;
    playing = rewind_song();
    _restore_interrupts(cs);
}
void mus_pause(int on) { paused = on; if (on) { unsigned cs = _disable_interrupts(); all_off(); _restore_interrupts(cs); } }
void mus_volume(int v) { musvol = v < 0 ? 0 : v > 127 ? 127 : v; }
int  mus_playing(void) { return playing; }
