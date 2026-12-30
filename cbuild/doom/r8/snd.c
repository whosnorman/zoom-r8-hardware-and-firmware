/* FREEDOOM app, the interrupt (L2): timer 1 at 8 kHz raises INT15. Each interrupt reads the panel, keeps the
   millisecond clock and tops up the McASP0 write FIFO (64 words = 16 stereo frames for serializers 2, headphones,
   and 4, line out) from a 16-voice mixer of 8-bit samples, resampled to 44.1 kHz with linear interpolation, plus the music (mus.c).
   McASP set-up as cbuild/blippoo (transmit only). */
#include "hw.h"
#include "panel.h"
#include "stockstate.h"
#include "r8doom.h"
extern cregister volatile unsigned int ISTP;
extern void dm_vectors(void);

#define M(o) REG(MCASP0 + (o))
#define GBLCTL 0x44
#define RGBLCTL 0x60
#define XGBLCTL 0xA0
#define XMASK 0xA4
#define XFMT 0xA8
#define AFSXCTL 0xAC
#define ACLKXCTL 0xB0
#define AHCLKXCTL 0xB4
#define XTDM 0xB8
#define XINTCTL 0xBC
#define XSTAT 0xC0
#define XCLKCHK 0xC8
#define XEVTCTL 0xCC
#define SRCTL(n) (0x180 + 4 * (n))
#define PFUNC 0x10
#define PDIR 0x14
#define AMUTE 0x48
#define DLBCTL 0x4C
#define DITCTL 0x50
#define WFIFOCTL 0x1010
#define WFIFOSTS 0x1014
#define RFIFOCTL 0x1018
#define REVTCTL 0x8C
#define X_HCLKRST (1u << 9)
#define X_CLKRST  (1u << 8)
#define X_SRCLR   (1u << 10)
#define X_SMRST   (1u << 11)
#define X_FRST    (1u << 12)
#define DATAPORT 0x01D02000u
#define TIMER1 0x01C21000u
#define INTC   0x01800000u
#define ISR_HZ 8000u
#define FIFO_WORDS 64
#define OUT_HZ 44100u

volatile u32 dm_ms, dm_underruns;
int dm_audio_ok;
static volatile int tx_align_due;
static u32 clk_last, clk_acc;
static int master = 160;

typedef struct { const u8 *p; u32 pos, end, step; s32 vl, vr; } voice;    /* pos, end, step: 20.12 fixed point */
static voice vo[SND_CH];

static int xgbl(u32 bits)
{
    M(XGBLCTL) = (M(GBLCTL) & 0x1F00u) | bits;
    u32 t0 = TSCL;
    while ((M(GBLCTL) & bits) != bits) if (TSCL - t0 > CPU_HZ / 200) return 0;
    return 1;
}
static int tx_start(void)
{
    M(WFIFOCTL) = 0x1002;
    M(WFIFOCTL) = 0x11002;
    int ok = xgbl(X_HCLKRST) && xgbl(X_CLKRST);
    M(XSTAT) = 0xFFFF;
    ok = ok && xgbl(X_SRCLR);
    for (int i = 0; i < 32; i++) REG(DATAPORT) = 0;
    ok = ok && xgbl(X_SMRST) && xgbl(X_FRST);
    tx_align_due = 1;
    return ok;
}
static void tx_restart(void)
{
    M(XGBLCTL) = X_HCLKRST | X_CLKRST;
    u32 t0 = TSCL;
    while (M(GBLCTL) & (X_SRCLR | X_SMRST | X_FRST)) if (TSCL - t0 > CPU_HZ / 200) break;
    tx_start();
}
static int mcasp_init(void)
{
    psc_enable(PSC1, 7);
    M(GBLCTL) = 0; M(RGBLCTL) = 0; M(XGBLCTL) = 0;
    M(WFIFOCTL) = 0; M(RFIFOCTL) = 0;
    M(XMASK) = STOCK_XMASK; M(XFMT) = STOCK_XFMT & ~(1u << 3);
    M(AFSXCTL) = STOCK_AFSXCTL; M(ACLKXCTL) = STOCK_ACLKXCTL; M(AHCLKXCTL) = STOCK_AHCLKXCTL;
    M(XTDM) = STOCK_XTDM; M(XINTCTL) = 0; M(XCLKCHK) = STOCK_XCLKCHK;
    M(XEVTCTL) = 0; M(REVTCTL) = 0;
    for (int n = 0; n < 16; n++) M(SRCTL(n)) = 0;
    M(SRCTL(2)) = STOCK_SRCTL2; M(SRCTL(4)) = STOCK_SRCTL4;
    M(PFUNC) = STOCK_PFUNC; M(PDIR) = STOCK_PDIR;
    M(DITCTL) = 0; M(DLBCTL) = 0; M(AMUTE) = 0;
    return tx_start();
}
static void mcasp_off(void) { M(XGBLCTL) = 0; M(WFIFOCTL) = 0x1002; }
static void tx_align(void)                  /* left and right are not fixed at start-up: ask the McASP (quirks) */
{
    for (int t = 0; t < 4; t++) {
        u32 x1 = M(XSTAT), w = M(WFIFOSTS) & 0xFF, x2 = M(XSTAT);
        if ((x1 ^ x2) & 8) continue;
        u32 s_odd = !(x1 & 8), next = (s_odd + w / 2) & 1;
        if (next) { REG(DATAPORT) = 0; REG(DATAPORT) = 0; }
        tx_align_due = 0;
        return;
    }
}

static void mix(int frames)
{
    mus_advance(frames);
    while (frames-- > 0) {
        s32 l = 0, r = 0, ml, mr;
        if (mus_frame(&ml, &mr)) { l = ml; r = mr; }
        for (int c = 0; c < SND_CH; c++) {
            voice *v = &vo[c];
            if (!v->p) continue;
            u32 i = v->pos >> 12;
            s32 a = (s32)v->p[i] - 128, b = (s32)v->p[i + 1] - 128;
            s32 s = a * 4096 + (b - a) * (s32)(v->pos & 4095);        /* sample << 12 */
            l += (s >> 6) * v->vl; r += (s >> 6) * v->vr;             /* up to 2^7 * 2^6 * 2^7 = 2^20 a voice */
            v->pos += v->step;
            if (v->pos >= v->end) v->p = 0;
        }
        l = (l >> 4) * master >> 4; r = (r >> 4) * master >> 4;       /* one full voice at master 256: 2^20 */
        if (l > 8388607) l = 8388607; else if (l < -8388608) l = -8388608;
        if (r > 8388607) r = 8388607; else if (r < -8388608) r = -8388608;
        u32 wl = (u32)l << 8, wr = (u32)r << 8;
        REG(DATAPORT) = wl; REG(DATAPORT) = wl;                       /* left slot: serializers 2 and 4 */
        REG(DATAPORT) = wr; REG(DATAPORT) = wr;                       /* right slot */
    }
}
interrupt void dm_isr(void)
{
    REG(TIMER1 + 0x44) = 3;
    u32 t = TSCL; clk_acc += t - clk_last; clk_last = t;
    while (clk_acc >= CPU_HZ / 1000) { clk_acc -= CPU_HZ / 1000; dm_ms++; }
    panel_poll();
    if (!dm_audio_ok) return;
    if (M(XSTAT) & 1) { dm_underruns++; tx_restart(); }
    if (tx_align_due) tx_align();
    int room = FIFO_WORDS - (int)(M(WFIFOSTS) & 0xFF);
    mix(room / 4);
}
void snd_start(void)
{
    dm_audio_ok = mcasp_init();
    if (!dm_audio_ok) mcasp_off();
    clk_last = TSCL;
    REG(TIMER1 + 0x20) = 0;
    REG(TIMER1 + 0x24) |= 1;
    REG(TIMER1 + 0x10) = 0;
    REG(TIMER1 + 0x18) = 24000000u / ISR_HZ - 1;
    REG(TIMER1 + 0x44) = 3;
    REG(INTC + 0x10C) = (REG(INTC + 0x10C) & 0x00FFFFFFu) | (40u << 24);   /* INTMUX3: INT15 = event 40 */
    ISTP = (unsigned)dm_vectors;
    ICR = 1u << 15;
    IER |= (1u << 15) | 2;
    REG(TIMER1 + 0x20) = 0x80;
    _enable_interrupts();
}
void snd_stop(void)
{
    _disable_interrupts();
    IER &= ~(1u << 15);
    REG(TIMER1 + 0x20) = 0;
    if (dm_audio_ok) mcasp_off();
    dm_audio_ok = 0;
}
void snd_play(int ch, const u8 *data, u32 len, u32 rate, int vl, int vr)
{
    if (ch < 0 || ch >= SND_CH || len < 2) return;
    if (len > 0xFFFFE) len = 0xFFFFE;
    unsigned cs = _disable_interrupts();
    vo[ch].p = 0;
    vo[ch].pos = 0; vo[ch].end = (len - 1) << 12;
    vo[ch].step = (rate << 12) / OUT_HZ;
    vo[ch].vl = vl; vo[ch].vr = vr;
    vo[ch].p = data;
    _restore_interrupts(cs);
}
void snd_params(int ch, int vl, int vr) { if (ch >= 0 && ch < SND_CH) { vo[ch].vl = vl; vo[ch].vr = vr; } }
void snd_stop_ch(int ch) { if (ch >= 0 && ch < SND_CH) vo[ch].p = 0; }
int  snd_playing(int ch) { return ch >= 0 && ch < SND_CH && vo[ch].p != 0; }
void snd_master(int v) { master = v < 0 ? 0 : v > 256 ? 256 : v; }
