/* FREEDOOM app, the picture (L2): the engine's 320 x 200, 256-colour frame to the 128 x 64 one-bit LCD. Each LCD
   pixel is the average brightness of a block of 2-3 x 3-4 source pixels, stretched by the automatic exposure below
   and compared with a 4 x 4 ordered-dither threshold. The palette becomes a brightness table once per palette change, through a curve that lifts the dark
   end (the game is dark and the LCD has two levels). */
#include "hw.h"
#include "lcd.h"
#include "r8doom.h"

static u8 gray[256];
static u16 xs[129]; static u8 ys[65];             /* source column / row where each LCD column / row starts */
static u16 recip[13];                   /* 65536 / n */
static const u8 bayer[4][4] = { { 8, 136, 40, 168 }, { 200, 72, 232, 104 }, { 56, 184, 24, 152 }, { 248, 120, 216, 88 } };
static int ready;

static u32 isqrt(u32 v) { u32 r = 0, b = 1u << 30; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }
void dm_palette(const u8 *rgb, int curve)
{
    if (curve < 0) curve = 0; else if (curve > 127) curve = 127;
    for (int i = 0; i < 256; i++) {
        u32 g = (rgb[3 * i] * 77u + rgb[3 * i + 1] * 150u + rgb[3 * i + 2] * 29u) >> 8;
        u32 s = isqrt(g * 255u);                            /* gamma 0.5 */
        u32 q = isqrt(s * 255u);                            /* gamma 0.25 */
        u32 v = curve < 64 ? (g * (63 - curve) + s * curve) / 63 : (s * (127 - curve) + q * (curve - 64)) / 63;
        gray[i] = (u8)(v > 255 ? 255 : v);
    }
}
/* Automatic exposure: the frame's brightness range (3rd to 97th percentile, at least 64 wide, smoothed over frames)
   is stretched to the full range before dithering, so a dark room and a bright one both use both pixel levels. */
static u8 lum[64 * 128];
static s32 lo_s, hi_s = 255 << 4;       /* smoothed limits, 4 fraction bits */
int dm_invert = 1;                          /* bright parts of the picture are dark pixels, text is light on dark */
void dm_flush(void)
{
    u32 *w = (u32 *)fb, m = dm_invert ? 0xFFFFFFFFu : 0;
    for (int i = 0; i < 256; i++) w[i] ^= m;                /* only while it is sent: fb itself is never inverted */
    lcd_flush();
    for (int i = 0; i < 256; i++) w[i] ^= m;
}
int dm_sharp = 5;                           /* edge emphasis, in eighths (0 = none) */
void dm_blit(const u8 *src)
{
    static u16 hist[64];
    if (!ready) {
        for (int x = 0; x <= 128; x++) xs[x] = (u16)(x * 320 / 128);
        for (int y = 0; y <= 64; y++) ys[y] = (u8)(y * 200 / 64);
        for (int n = 1; n <= 12; n++) recip[n] = (u16)(65536u / n + 1);
        ready = 1;
    }
    for (int i = 0; i < 64; i++) hist[i] = 0;
    for (int y = 0; y < 64; y++) {
        int y0 = ys[y], y1 = ys[y + 1];
        u8 *o = lum + y * 128;
        for (int x = 0; x < 128; x++) {
            int x0 = xs[x], x1 = xs[x + 1];
            u32 sum = 0;
            for (int yy = y0; yy < y1; yy++) {
                const u8 *p = src + yy * 320 + x0;
                sum += gray[p[0]] + gray[p[1]];
                if (x1 - x0 == 3) sum += gray[p[2]];
            }
            u32 avg = sum * recip[(x1 - x0) * (y1 - y0)] >> 16;
            if (avg > 255) avg = 255;
            o[x] = (u8)avg; hist[avg >> 2]++;
        }
    }
    int lo = 0, hi = 63; u32 n = 0;
    for (n = 0; lo < 63 && (n += hist[lo]) < 8192 * 3 / 100; lo++) ;
    for (n = 0; hi > 0 && (n += hist[hi]) < 8192 * 3 / 100; hi--) ;
    lo = lo * 4; hi = hi * 4 + 3;
    if (hi - lo < 64) { int mid = (hi + lo) / 2; lo = mid - 32; hi = mid + 32; if (lo < 0) { hi -= lo; lo = 0; } if (hi > 255) { lo -= hi - 255; hi = 255; } }
    lo_s += ((lo << 4) - lo_s) / 4; hi_s += ((hi << 4) - hi_s) / 4;
    s32 l = lo_s >> 4, scale = (255 << 8) / (((hi_s - lo_s) >> 4) > 0 ? ((hi_s - lo_s) >> 4) : 1);
    for (int band = 0; band < 8; band++) {
        u8 *out = fb + band * 128;
        for (int x = 0; x < 128; x++) out[x] = 0;
        for (int k = 0; k < 8; k++) {
            int y = band * 8 + k;
            const u8 *th = bayer[k & 3], *in = lum + y * 128;
            const u8 *up = y > 0 ? in - 128 : in, *dn = y < 63 ? in + 128 : in;
            for (int x = 0; x < 128; x++) {
                /* sharpen: add the difference from the four neighbours, so edges survive the dither */
                s32 c = in[x], nb = in[x > 0 ? x - 1 : x] + in[x < 127 ? x + 1 : x] + up[x] + dn[x];
                s32 v = (c + (c * 4 - nb) * dm_sharp / 8 - l) * scale >> 8;
                if (v < (s32)th[x & 3]) out[x] |= (u8)(1u << k);    /* a set bit is a dark pixel */
            }
        }
        lcd_mark(band);
    }
}
