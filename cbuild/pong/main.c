/* PONG.BIN: Pong for two, sitting at the R8's left and right ends and facing each other. Started from the app chooser.
   Left player: fader 1. Right player: fader 8 or the jog wheel, whichever moved last. First to 11.
   Every 10 s a mystery box appears somewhere between the paddles. The player whose ball hits it gets a freeze bullet (their pad, and
   ON/OFF 1 for the left player, light up): the left player fires with ON/OFF 1 or KICK, the right with TOM2, ENTER
   or EFFECT.
   A paddle it hits blinks and cannot move for 2 s, but still returns the ball.
   Any key or pad starts a game, MARK/CLEAR goes back to the start screen; EXIT restarts into the stock firmware; the power switch turns the R8 off.
   The LCD blurs what moves, so the ball is large, and light on a dark screen, which reads better. The keys under the
   screen switch between a light ball on a dark screen and the reverse, at any time.
   (The GAIN knobs are analog: the panel processor sends nothing for them, so they cannot steer a paddle.) */
#include "hw.h"
#include "lcd.h"
#include "panel.h"
#include "battery.h"
#include "font.h"

#define K_EXIT  0x93
#define K_FIRE0 0x80                                       /* ON/OFF 1 */
#define K_FIRE1 0x98                                       /* ENTER */
#define K_FIRE2 0x81                                       /* EFFECT */
#define K_CLEAR 0x8E                                       /* MARK/CLEAR */
#define K_SOFT1 0xA3                                       /* the four keys under the screen: A3..A6 */
#define K_SOFT4 0xA6
#define TICK    (CPU_HZ / 60)
#define WIN     11
#define PAD_H   14
#define PAD_MAX (64 - PAD_H)
#define BALL    6
#define FACE0   4                                          /* the ball's x where it touches the left, right paddle */
#define FACE1   (124 - BALL)
#define V_SERVE 1.3f                                       /* the ball's speed at a serve, pixels per step */
#define V_MAX   2.1f                                       /* and its limit */
#define BOX     13                                         /* the mystery box's size */
#define BOX_T   600                                        /* steps between boxes, 10 s */
#define FREEZE  120                                        /* 2 s */
#define SHOT_W  8
#define SHOT_H  4
#define CLICK   4                                          /* paddle pixels per wheel click */

void audio_pump(void) {}                                   /* lcd.c calls it; no audio here */
extern u8 __r8_bss_start[], __r8_bss_end[];

static enum { WAIT, SERVE, PLAY } state;
static int score[2], pad[2], serve_to, serve_ticks;        /* pad: top row; player 0 = left, 1 = right */
static float bx, by, vx, vy;
static int box_on, box_x, box_y, box_ticks, last_hit;                    /* last_hit: who hit the ball last, -1 since a serve */
static int armed[2], frozen[2];                            /* has a bullet; steps left frozen */
static struct { int on, y; float x, v; } shot[2];
static int dark = 1;                                       /* light ball on a dark screen */
static int anchor;                                         /* fader 8 when the wheel took over; -1: fader 8 steers */

/* ---- drawing */
static void dot(int x, int y) { if ((u32)x < 128 && (u32)y < 64) fb[(y >> 3) * 128 + x] |= (u8)(1 << (y & 7)); }
static void box(int x, int y, int w, int h) { for (int i = 0; i < w; i++) for (int j = 0; j < h; j++) dot(x + i, y + j); }
static void text(int x, int y, const char *s)              /* centred on x */
{
    int n = 0; while (s[n]) n++;
    x -= 3 * n;
    for (int i = 0; i < 6 * n; i++) for (int j = 0; j < 8; j++) if (FONT6[s[i / 6] - 32][i % 6] >> j & 1) dot(x + i, y + j);
}
static void draw(void)
{
    for (int i = 0; i < 1024; i++) fb[i] = 0;
    for (int y = 2; y < 64; y += 8) box(63, y, 2, 4);
    for (int p = 0; p < 2; p++) {
        int x = p ? 96 : 32;
        char t[3] = { (char)('0' + score[p]), 0, 0 };
        if (score[p] > 9) { t[0] = '1'; t[1] = (char)('0' + score[p] - 10); }
        text(x, 0, t);
        if (armed[p]) box(x + (p ? -20 : 12), 2, SHOT_W, SHOT_H);
        if (!(frozen[p] / 15 & 1)) box(p ? 124 : 2, pad[p], 2, PAD_H);
        if (shot[p].on) box((int)shot[p].x, shot[p].y, SHOT_W, SHOT_H);
        if (state == WAIT && score[p] == WIN) { text(x, 16, "WIN"); text(128 - x, 16, "LOSE"); }
    }
    if (box_on) {
        for (int y = 0; y < BOX; y++) for (int x = 0; x < BOX; x++) {
            int edge = x < 2 || y < 2 || x >= BOX - 2 || y >= BOX - 2, X = box_x + x, Y = box_y + y;
            if (edge) dot(X, Y); else fb[(Y >> 3) * 128 + X] &= (u8)~(1 << (Y & 7));
        }
        text(box_x + 8, box_y + 3, "?");
    }
    if (state == WAIT) {
        for (int y = 32; y < 64; y++) for (int x = 6; x < 122; x++) fb[(y >> 3) * 128 + x] &= (u8)~(1 << (y & 7));   /* no net behind it */
        text(64, 40, "any key starts");
    }
    if (state != WAIT) box((int)(bx + 0.5f), (int)(by + 0.5f), BALL, BALL);
    if (dark) for (int i = 0; i < 1024; i++) fb[i] ^= 0xFF;
    for (int b = 0; b < 8; b++) lcd_mark(b);
}

/* ---- the game, 60 steps a second */
static int clamp(int v, int max) { return v < 0 ? 0 : v > max ? max : v; }
static int fader_pad(int f) { return PAD_MAX - fader[f] * PAD_MAX / 127; }      /* fader up = paddle up */
static void controls(void)
{
    if (!frozen[0]) pad[0] = fader_pad(0);
    if (frozen[1]) { wheel_delta = 0; return; }
    if (wheel_delta) {                                     /* clockwise = to the right player's right = up the screen */
        pad[1] = clamp(pad[1] - CLICK * wheel_delta, PAD_MAX); wheel_delta = 0; anchor = fader[7];
    }
    int d = fader[7] - anchor;
    if (anchor < 0 || d > 1 || d < -1) { anchor = -1; pad[1] = fader_pad(7); }
}
static void lights(void)                                   /* what can fire: pads 1 and 8, and the ON/OFF 1 LED */
{
    u8 m[12] = { 0x88, 1, 8, 0, 0, 0, 0, 0, (u8)(armed[0] ? 4 : 0), 0, 0, 0xF7 };
    panel_send(m, 12);
    pad_lights((armed[0] ? 1 : 0) | (armed[1] ? 0x80 : 0));
}
static void clear_powers(void)
{
    box_on = box_ticks = 0;
    for (int p = 0; p < 2; p++) armed[p] = frozen[p] = shot[p].on = 0;
    lights();
}
static void fire(int p)
{
    if (!armed[p] || shot[p].on) return;
    float v = 2 * (state == PLAY ? (vx < 0 ? -vx : vx) : V_SERVE);              /* twice as fast as the ball */
    armed[p] = 0; lights();
    shot[p].on = 1; shot[p].v = p ? -v : v; shot[p].x = p ? 124 - SHOT_W : 4; shot[p].y = pad[p] + (PAD_H - SHOT_H) / 2;
}
static void powers(void)
{
    if (++box_ticks >= BOX_T) {
        u32 r = (TSCL >> 4) * 2654435761u;                 /* the cycle counter, scrambled */
        int x = 24 + (r >> 24) * 68 / 256, y = 10 + (r >> 16 & 0xFF) * 41 / 256, d = x + BOX / 2 - (int)bx - BALL / 2;     /* clear of scores and paddles */
        if (box_on) box_ticks = 0;
        else if (d > 30 || d < -30) { box_ticks = 0; box_on = 1; box_x = x; box_y = y; }                    /* too near the ball: try again next step */
    }
    if (box_on && last_hit >= 0 && bx + BALL > box_x && bx < box_x + BOX && by + BALL > box_y && by < box_y + BOX) {
        box_on = 0; box_ticks = 0; armed[last_hit] = 1; lights();
    }
    for (int p = 0; p < 2; p++) {
        if (frozen[p]) frozen[p]--;
        if (!shot[p].on) continue;
        shot[p].x += shot[p].v;
        if (p ? shot[p].x > 4 : shot[p].x + SHOT_W < 124) continue;             /* not there yet */
        shot[p].on = 0;
        if (shot[p].y + SHOT_H > pad[!p] && shot[p].y < pad[!p] + PAD_H) frozen[!p] = FREEZE;
    }
}
static void serve(int to)
{
    last_hit = -1;
    state = SERVE; serve_to = to; serve_ticks = 60;
    bx = 64 - BALL / 2.0f; by = (64 - BALL) / 2.0f;
}
static void hit(int p, float face)
{
    float off = by + BALL / 2.0f - (pad[p] + PAD_H / 2.0f);                     /* -10 .. 10 along the paddle */
    if (off > PAD_H / 2.0f + BALL / 2.0f || off < -(PAD_H / 2.0f + BALL / 2.0f)) return;
    bx = face; last_hit = p;
    vx = -vx * 1.04f; if (vx > V_MAX) vx = V_MAX; if (vx < -V_MAX) vx = -V_MAX;
    vy = off * 0.08f * (vx < 0 ? -vx : vx);
}
static void step(void)
{
    controls();
    if (state != WAIT) powers();
    if (state == SERVE && --serve_ticks == 0) {
        state = PLAY; vx = serve_to ? V_SERVE : -V_SERVE; vy = vx * ((int)(TSCL >> 8 & 127) - 64) / 100.0f;
    }
    if (state != PLAY) return;
    float was = bx;
    bx += vx; by += vy;
    if (by < 0) { by = -by; vy = -vy; }
    if (by > 64 - BALL) { by = 2 * (64 - BALL) - by; vy = -vy; }
    if (was > FACE0 && bx <= FACE0) hit(0, FACE0);
    if (was < FACE1 && bx >= FACE1) hit(1, FACE1);
    int out = bx < -BALL ? 0 : bx > 128 ? 1 : -1;          /* who missed */
    if (out < 0) return;
    if (++score[!out] == WIN) { state = WAIT; clear_powers(); } else serve(out);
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
int main(void)
{
    for (u8 *p = __r8_bss_start; p < __r8_bss_end; p++) *p = 0;
    TSCL = 0;
    battery_init();
    psc_enable(PSC1, 3); psc_enable(PSC1, 10); psc_enable(PSC1, 13);
    pinmux_stock();
    lcd_init(); lcd_contrast(LCD_CONTRAST_STOCK[4]);
    panel_init();
    anchor = -1;
    u32 keys = panel_keyq_w, pads = pad_q_w, last = TSCL;
    for (;;) {
        panel_poll();
        power_check();
        int start = 0;
        while (keys != panel_keyq_w) {
            u8 k = panel_keyq[keys++ & 15];
            if (k == K_EXIT) { blank(); delay_us(200000); r8_restart(); }
            if (k >= K_SOFT1 && k <= K_SOFT4) dark = !dark;
            else if (k == K_CLEAR) { state = WAIT; score[0] = score[1] = 0; clear_powers(); }
            else if (state != WAIT) { if (k == K_FIRE0) fire(0); else if (k == K_FIRE1 || k == K_FIRE2) fire(1); }
            else start = 1;
        }
        while (pads != pad_q_w) {
            u32 m = pad_q[pads++ & 31];
            if (!(m & 0xFF)) continue;
            if (state == WAIT) start = 1; else if (m >> 8 == 1) fire(0); else if (m >> 8 == 8) fire(1);
        }
        if (start && state == WAIT) { score[0] = score[1] = 0; serve(TSCL >> 8 & 1); }
        int busy = lcd_step();
        if (!busy && TSCL - last >= TICK) {
            last += TICK; if (TSCL - last > TICK) last = TSCL;                  /* late: don't try to catch up */
            step(); draw();
        }
    }
}
