/* AGAR.BIN: a petri dish of three competing bacteria, for the R8. Started from the app chooser. The rules are in life.c.
     faders 1-8   FEED food seeping in, AGAR wet to dry, WARM metabolism, DRUG antibiotic dose, MUTATE, PHAGE virulence,
                  WAR poisoning between strains, SWARM crawling;  MASTER: tempo;  jog wheel: swirls the dish
     pads         at the brush, harder = larger: strain A, B, C, food, antibiotic, phage, UV, scrape
     cursor keys  move the brush; ENTER repeats the last pad there
     PLAY / STOP  run, pause;  REW: a fresh plate
     F1-F5        look at the cells, food, antibiotic, phage, resistance
     soft keys    contrast down, contrast up, reverse the screen, load of the processor
     status keys  show the fader's name and value without moving it
   The light of a status key shows how busy its fader's process is: off, green, orange, red. Pads 1-3 are lit while
   their strain lives, the others for a moment after a hit. EXIT restarts into the stock firmware; the power switch
   turns the R8 off.
   The bacteria are light on a dark dish, as in a dark-field microscope: on the R8's LCD that is easier to see. */
#include "hw.h"
#include "lcd.h"
#include "panel.h"
#include "battery.h"
#include "font.h"
#include "life.h"

#define K_F1    0x8A
#define K_F5    0x8E
#define K_EXIT  0x93
#define K_UP    0x94
#define K_DOWN  0x95
#define K_RIGHT 0x96
#define K_LEFT  0x97
#define K_ENTER 0x98
#define K_MASTER 0x9D
#define K_REW   0x9E
#define K_STOP  0xA0
#define K_PLAY  0xA1
#define K_SOFT1 0xA3                                       /* the four keys under the screen: A3..A6 */
#define PICTURE (CPU_HZ / 10)
#define HOP     8                                          /* pixels per cursor key press */
#define SHOW    20                                         /* pictures a message stays: 2 s */

void audio_pump(void) {}                                   /* lcd.c calls it; no audio here */
extern u8 __r8_bss_start[], __r8_bss_end[];

static const char *const FADER[NFADERS] = { "FEED", "AGAR", "WARM", "DRUG", "MUTATE", "PHAGE", "WAR", "SWARM", "TEMPO" };
static const char *const PAD[8] = { "STRAIN A", "STRAIN B", "STRAIN C", "FOOD", "DRUG", "PHAGE", "UV", "SCRAPE" };
static const char *const VIEW[5] = { "CELLS", "FOOD", "DRUG", "PHAGE", "RESISTANCE" };

static int contrast = 5, dark = 1, view, running = 1;
static int bx = 24, by = 32, last_pad = D_FOOD;            /* the brush; at first where no drug is */
static u32 pic;                                            /* pictures since the start */
static u32 msg_until, brush_until, pad_until[8];
static char msg[22];
static u8 shown[NFADERS];                                  /* fader values as last told */
static u32 busy_cycles, worst, load, worst_shown;          /* over the last second */

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- the message line */
static char *put(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *num(char *p, u32 v)
{
    char d[10]; int n = 0;
    do d[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) *p++ = d[--n];
    *p = 0; return p;
}
static void say(const char *s) { put(msg, s); msg_until = pic + SHOW; }
static void say_num(const char *s, u32 v) { num(put(put(msg, s), " "), v); msg_until = pic + SHOW; }

/* ---- drawing over the picture */
static void dot(int x, int y, int on)
{
    if ((u32)x >= 128 || (u32)y >= 64) return;
    u8 *p = &fb[(y >> 3) * 128 + x], m = (u8)(1 << (y & 7));
    if (on) *p |= m; else *p &= (u8)~m;
}
static void box(int x, int y, int w, int h, int on) { for (int i = 0; i < w; i++) for (int j = 0; j < h; j++) dot(x + i, y + j, on); }
static void overlay(void)
{
    if (pic < brush_until) for (int c = 0; c < 4; c++) {                        /* four corners with a clear edge */
        int sx = c & 1 ? 1 : -1, sy = c & 2 ? 1 : -1, x = bx + 8 * sx, y = by + 8 * sy;
        for (int k = 1; k >= 0; k--) {
            int g = k, w = 6 + 2 * g, t = 2 + 2 * g;                            /* k = 1: the clear edge, then the mark */
            box(sx > 0 ? x - 5 - g : x - g, sy > 0 ? y - 1 - g : y - g, w, t, !k);
            box(sx > 0 ? x - 1 - g : x - g, sy > 0 ? y - 5 - g : y - g, t, w, !k);
        }
    }
    if (pic < msg_until) {
        int n = 0; while (msg[n]) n++;
        int x = 64 - 3 * n;
        box(x - 4, 0, 6 * n + 7, 11, 1); box(x - 3, 0, 6 * n + 5, 10, 0);
        for (int i = 0; i < 6 * n; i++) for (int j = 0; j < 8; j++) if (FONT6[msg[i / 6] - 32][i % 6] >> j & 1) dot(x + i, 1 + j, 1);
    }
    if (dark) for (int i = 0; i < 1024; i++) fb[i] ^= 0xFF;
}

/* ---- lights, once a second */
static void lights(void)
{
    static u8 level[8], sent[12]; static u32 pads_sent = ~0u;
    const int much[8] = { life.starved, life.thinned, life.born, life.drugged, life.mutants, life.lysed, life.warred, life.moved };
    static const u8 full[8] = { 24, 8, 90, 16, 12, 16, 24, 60 };               /* per step, for red */
    u8 m[12] = { 0x88, 0x01, 0x08, 0, 0, 0, 0, 0, 0, 0, 0, 0xF7 };
    for (int k = 0; k < 8; k++) {
        int v = much[k] * 8 / full[k], l = level[k];                            /* green from 1, orange from 4, red from 8 */
        static const u8 from[5] = { 0, 1, 4, 8, 255 };
        while (v >= from[l + 1]) l++;
        while (l && v < from[l] - (from[l] + 3) / 4) l--;                       /* and a little less to go back */
        level[k] = (u8)l;
        int c = l == 0 ? 0 : l == 1 ? 2 : l == 2 ? 3 : 1;                       /* bit 0 red, bit 1 green */
        for (int j = 0; j < 2; j++) if (c >> j & 1) m[3 + 2 * (k & 3) + j] |= (u8)(1 << (k >> 2));
    }
    m[3 + (running ? 2 : 3)] |= 4;                                              /* PLAY or STOP */
    int same = 1; for (int i = 0; i < 12; i++) { same &= m[i] == sent[i]; sent[i] = m[i]; }
    if (!same) panel_send(m, 12);
    u32 p = 0;
    for (int k = 0; k < 8; k++) if (k < 3 ? life.strain[k] > 12 : pic < pad_until[k]) p |= 1u << k;
    if (p != pads_sent) { pads_sent = p; pad_lights(p); }
}

/* power switch (as in every app): GP8[12] = on, GP7[0] holds the power */
#define PWR_SWITCH (1u << 12)
#define PWR_HOLD   (1u << 16)
static u32 sw_off_at;
static void blank(void) { for (int i = 0; i < 1024; i++) fb[i] = 0; for (int b = 0; b < 8; b++) lcd_mark(b); lcd_flush(); }
static void power_check(void)
{
    if (battery_poll() != BATT_EMPTY) {
        if (REG(GPIO_B8 + G_IN) & PWR_SWITCH) { sw_off_at = 0; return; }
        if (!sw_off_at) { sw_off_at = TSCL | 1; return; }
        if (TSCL - sw_off_at < CPU_HZ / 50) return;
    }
    blank();
    REG(GPIO_B67 + G_CLR) = PWR_HOLD;
    for (;;) ;
}

/* ---- controls */
static void drop(int k, int vel)
{
    life_drop(k, bx, by, clamp(vel - 8, 0, 80) / 80.0f);
    last_pad = k; pad_until[k] = pic + 15; brush_until = pic + 30; say(PAD[k]);
}
static void key(u8 k)
{
    life_stir(TSCL);
    if (k == K_EXIT) { blank(); delay_us(200000); r8_restart(); }
    int hx = (k == K_RIGHT) - (k == K_LEFT), hy = (k == K_DOWN) - (k == K_UP);
    if (hx || hy) {
        if (life_in_dish(bx + HOP * hx, by + HOP * hy)) { bx += HOP * hx; by += HOP * hy; }
        brush_until = pic + 30;
    }
    int f = k >= 0x8F && k <= 0x92 ? k - 0x8F : k >= 0x99 && k <= 0x9C ? k - 0x99 + 4 : k == K_MASTER ? 8 : -1;
    if (f >= 0) say_num(FADER[f], fader[f]);
    if (k >= K_F1 && k <= K_F5) { view = k - K_F1; say(VIEW[view]); }
    if (k == K_ENTER) drop(last_pad, 48);
    if (k == K_PLAY) { running = 1; say("RUN"); }
    if (k == K_STOP) { running = 0; say("PAUSE"); }
    if (k == K_REW) { life_plate(); say("FRESH PLATE"); }
    if (k == K_SOFT1 || k == K_SOFT1 + 1) {
        contrast = clamp(contrast + (k == K_SOFT1 ? -1 : 1), 1, 8); lcd_contrast(LCD_CONTRAST_STOCK[contrast - 1]); say_num("CONTRAST", contrast);
    }
    if (k == K_SOFT1 + 2) dark = !dark;
    if (k == K_SOFT1 + 3) { num(put(num(put(msg, "CPU "), clamp((int)load, 0, 100)), "% MAX us "), clamp((int)worst_shown, 0, 9999)); msg_until = pic + SHOW; }
}
static void faders(void)
{
    for (int f = 0; f < NFADERS; f++) {
        int v = fader_known >> f & 1 ? fader[f] : 64, d = v - shown[f];
        if (f < NPARAM) life_p[f] = v / 127.0f;
        if (pic < 10) shown[f] = (u8)v;                                         /* the positions at the start are not news */
        else if (d > 1 || d < -1) { shown[f] = (u8)v; life_stir(TSCL); say_num(FADER[f], v); }
    }
}
int main(void)
{
    for (u8 *p = __r8_bss_start; p < __r8_bss_end; p++) *p = 0;
    TSCL = 0;
    battery_init();
    psc_enable(PSC1, 3); psc_enable(PSC1, 10); psc_enable(PSC1, 13);
    pinmux_stock();
    lcd_init(); lcd_contrast(LCD_CONTRAST_STOCK[contrast - 1]);
    panel_init();
    life_init(TSCL); life_plate();
    u32 keys = panel_keyq_w, pads = pad_q_w, step_at = TSCL, pic_at = TSCL;
    int stepping = 0, job = -1;                            /* job: the picture's next slice, -1 = none */
    for (;;) {
        panel_poll();
        power_check();
        while (keys != panel_keyq_w) key(panel_keyq[keys++ & 15]);
        while (pads != pad_q_w) { u16 m = pad_q[pads++ & 31]; int n = m >> 8; life_stir(TSCL); if ((m & 0xFF) && n >= 1 && n <= 8) drop(n - 1, m & 0xFF); }
        if (wheel_delta) { life_spin(wheel_delta); wheel_delta = 0; }
        int sending = 0; for (int i = 0; i < 8 && (sending = lcd_step()) != 0; i++) ;

        u32 t = TSCL;
        if (job >= 0) {                                    /* 64 rows, 8 pages, the overlay */
            if (job < LH) life_look(job++);
            else if (job < LH + 8) {
                if (view != V_CELLS && pic % 10 && pic >= msg_until && pic >= brush_until) job = -1;    /* fields: once a second */
                else if (!sending) { life_render(fb, view, job - LH); job++; }
            } else { overlay(); for (int b = 0; b < 8; b++) lcd_mark(b); job = -1; }
        } else if (t - pic_at >= PICTURE) {
            pic_at += PICTURE; if (t - pic_at > PICTURE) pic_at = t;
            pic++; job = 0; faders();
            if (pic % 10 == 0) { load = busy_cycles / (CPU_HZ / 100); worst_shown = worst / (CPU_HZ / 1000000); busy_cycles = worst = 0; lights(); }
        } else if (stepping) stepping = !life_slice();
        else if (running && t - step_at >= CPU_HZ / (u32)(2 + shown[8] / 8)) { step_at = t; stepping = 1; }   /* 2..17 steps a second */
        else continue;
        t = TSCL - t; busy_cycles += t; if (t > worst) worst = t;
    }
}
