/* The simulation on a computer, to tune it and to show that it stays alive. Build and run: python3 life_check.py
     life_host sheet OUT.pbm STEPS EVERY COLS seed p1..p8 [step:drop:x:y:v | step:spin:n | step:pK:v ...]   a contact sheet
     life_host live SEED STEPS p1..p8          one line of statistics
     life_host react SEED p1..p8 CHANGE        what the picture is like 5 s after a change
     life_host front p1..p8                    how fast a colony's edge advances */
#include "life.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static u8_t fb[1024];
static float lcd[64][128];                             /* the glass, 1 = dark; light bacteria on a dark dish as in main.c. A pixel darkens with a 45 ms time constant, clears with 50 ms */
static int px(const u8_t *f, int x, int y) { return f[(y >> 3) * 128 + x] >> (y & 7) & 1; }
static void step(void)                                 /* a step and a picture, 100 ms */
{
    while (!life_slice()) ;
    for (int y = 0; y < 64; y++) life_look(y);
    for (int b = 0; b < 8; b++) life_render(fb, 0, b);
    for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) { int on = !px(fb, x, y); lcd[y][x] += (on ? 0.89f : 0.86f) * (on - lcd[y][x]); }
}
static void act(const char *a)                         /* "drop:x:y:v", "spin:n" or "pK:v" */
{
    int k, x, y; float v;
    if (sscanf(a, "p%d:%f", &k, &v) == 2) life_p[k - 1] = v;
    else if (sscanf(a, "spin:%d", &k) == 1) life_spin(k);
    else if (sscanf(a, "%d:%d:%d:%f", &k, &x, &y, &v) == 4) life_drop(k, x, y, v);
}
static int extent(void) { int lo = 127, hi = 0; for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) if (shown[y][x] == 1) { if (x < lo) lo = x; if (x > hi) hi = x; } return hi - lo; }
int main(int c, char **v)
{
    if (!strcmp(v[1], "sheet")) {
        int n = atoi(v[3]), ev = atoi(v[4]), cols = atoi(v[5]), shots = n / ev, rows = (shots + cols - 1) / cols, W = cols * 132, H = rows * 68;
        u8_t *im = calloc(W, H); life_init(atoi(v[6])); for (int i = 0; i < 8; i++) life_p[i] = atof(v[7 + i]); life_plate();
        for (int s = 1; s <= n; s++) {
            for (int i = 15; i < c; i++) { int at; if (sscanf(v[i], "%d:", &at) == 1 && at == s) act(strchr(v[i], ':') + 1); }
            step();
            if (s % ev == 0) { int q = s / ev - 1; for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) im[(q / cols * 68 + 2 + y) * W + q % cols * 132 + 2 + x] = (u8_t)(235 - 210 * lcd[y][x]); }
        }
        FILE *f = fopen(v[2], "wb"); fprintf(f, "P5\n%d %d\n255\n", W, H); for (int i = 0; i < W * H; i++) fputc(im[i] ? im[i] : 120, f); fclose(f);
        printf("cells %d A %d B %d C %d food %.2f resist %.2f\n", life.cells, life.strain[0], life.strain[1], life.strain[2], life.food, life.resist);
    } else if (!strcmp(v[1], "live")) {
        life_init(atoi(v[2])); int n = atoi(v[3]); for (int i = 0; i < 8; i++) life_p[i] = atof(v[4 + i]); life_plate();
        double cov = 0, act2 = 0, div = 0; int lo = 9999, hi = 0, m = 0, still = 0, worst = 0, empty = 0, e_run = 0; u8_t was[1024] = { 0 };
        for (int s = 1; s <= n; s++) {
            step(); if (s % 50) continue;               /* every 5 s */
            int d = 0; for (int i = 0; i < 1024; i++) d += __builtin_popcount(fb[i] ^ was[i]); memcpy(was, fb, 1024);
            if (s < 600) continue;
            m++; cov += life.cells; act2 += d; if (life.cells < lo) lo = life.cells; if (life.cells > hi) hi = life.cells;
            for (int k = 0; k < 3; k++) div += life.strain[k] > 40;
            still = d < 40 ? still + 1 : 0; if (still > worst) worst = still; e_run = life.cells < 60 ? e_run + 1 : 0; if (e_run > empty) empty = e_run;
        }
        printf("cover %.0f%% (%.0f-%.0f) strains %.1f change/5s %.0f longest still %d s, empty %d s\n", cov / m / 73.4, lo / 73.4, hi / 73.4, div / m, act2 / m, worst * 5, empty * 5);
    } else if (!strcmp(v[1], "front")) {                /* a lone colony on a fresh plate: the speed of its edge */
        life_init(1); for (int i = 0; i < 8; i++) life_p[i] = atof(v[2 + i]); life_plate();
        for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) if (kind[y][x] != 255) kind[y][x] = 0;
        life_drop(0, 64, 32, 0.4f); int a = 0, b = 0; for (int s = 1; s <= 50; s++) { step(); if (s == 20) a = extent(); } b = extent();
        printf("%.1f px/s\n", (b - a) / 6.0);                 /* both edges, 3 s */
    } else {
        life_init(atoi(v[2])); for (int i = 0; i < 8; i++) life_p[i] = atof(v[3 + i]); life_plate();
        for (int s = 0; s < 600; s++) step();
        static u8_t was[1024]; memcpy(was, fb, 1024); int near = 0, act5 = 0, sick = 0;
        for (int s = 0; s < 50; s++) {
            if (!strncmp(v[11], "spin", 4) ? s < 12 : s == 0) act(v[11]);
            step(); sick += life.lysed;
            if (s == 9) for (int y = 20; y < 45; y++) for (int x = 52; x < 77; x++) near += shown[y][x] != 0;
            if (s == 9) memcpy(was, fb, 1024);
        }
        for (int i = 0; i < 1024; i++) act5 += __builtin_popcount(was[i] ^ fb[i]);
        int edge = 0, mix = 0, mid = 0, fd = (int)(life.food * 1000);
        for (int y = 0; y < 64; y++) for (int x = 1; x < 128; x++) { int p = shown[y][x - 1], q = shown[y][x]; edge += !p != !q; mix += p && q && p != q; mid += x > 45 && x < 83 && q; }
        printf("%d %d %d %d %d %d %d %d\n", life.cells, edge, mix, mid, near, act5, sick, fd);
    }
}
