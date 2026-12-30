/* The rules, for every cell and step (about 10 steps a second):
     food     seeps in everywhere, diffuses, and is eaten; a cell with nothing left to burn dies
     growth   an empty place next to living cells may be colonised, more likely where there is food
     company  a cell with fewer than four neighbours soon dies
     crowding cells up to 7 pixels apart inhibit each other: weakly on wet agar (solid lawns), strongly on dry (lace).
              Wet agar also lets them spread and crawl faster
     drug     lies in bands, strongest across the middle; it kills cells whose resistance is lower. Resistance is
              inherited with small changes and costs growth
     phage    one kind per strain: infects, bursts the cell after a while and spreads, so it hunts the commonest strain
     war      each strain poisons one other (A > B > C > A)
   A strain that has been missing for a while comes back as a spore, so no plate stays dead. */
#include "life.h"
#include <string.h>
#define HW (LW / 2)
#define HH (LH / 2)
#define SPINE0 31.5f                                       /* the dish: every point within 32 of a segment */
#define SPINE1 95.5f
#define NRING 32
#define ENERGY 240
#define FUSE   20                                          /* steps from infection to bursting */

life_stats life;
float life_p[NPARAM];
static life_stats now;

static u8_t kind[LH][LW], energy[LH][LW], resist[LH][LW], fuse[LH][LW];    /* kind: 0 empty, 1-3 strain, 255 outside */
static float food[HH][HW], drug[HH][HW], phage[3][HH][HW];
static u8_t in[HH][HW], crowd[HH][HW], count[HH][HW];
static u16_t ring[LW * LH], ring_at[NRING + 1];            /* the places of each ring of the dish, in order round it */
static u8_t old0[LW + 2], old1[LW + 2], old2[LW + 2], re0[LW + 2], re1[LW + 2], re2[LW + 2];   /* rows as they were */
static u8_t still[LH][LW / 8];                             /* a cell that has already moved in this step */
static int row, absent[3];
static float spin, turn, spin_acc[NRING];

static u32_t rs = 1;
void life_stir(u32_t v) { rs ^= v; if (!rs) rs = 1; }
static u32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static int chance(float p) { return (float)(rnd() >> 8) < p * 16777216.0f; }
static int below(int n) { return (int)((rnd() >> 16) * (u32_t)n >> 16); }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

int life_in_dish(int x, int y) { return (u32_t)x < LW && (u32_t)y < LH && kind[y][x] != 255; }
void life_spot(int *x, int *y) { do { *x = 8 + below(LW - 16); *y = 8 + below(LH - 16); } while (!life_in_dish(*x, *y)); }

/* distance from the spine, and the position along the ring through (x, y) as a growing number */
static float ring_pos(int x, int y, float *rho)
{
    float dy = y - 31.5f, cx = clampf((float)x, SPINE0, SPINE1), dx = x - cx, r2 = dx * dx + dy * dy, r = 16;
    for (int i = 0; i < 12; i++) r = 0.5f * (r + r2 / r);   /* square root */
    *rho = r;
    float up = dy < 0, t;
    if (dx == 0) t = up ? (x - SPINE0) : 200 + (SPINE1 - x);                  /* top going right, bottom going left */
    else { float s = r > 0 ? dy / r : 0; t = dx > 0 ? 100 + (s + 1) * 25 : 300 + (1 - s) * 25; }     /* the round ends */
    return t;
}
void life_init(u32_t seed)
{
    static float key[LW * LH / 8];
    rs = seed | 1;
    int n = 0;
    for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) { float r; ring_pos(x, y, &r); kind[y][x] = r < 31.6f ? 0 : 255; }
    for (int k = 0; k < NRING; k++) {
        ring_at[k] = (u16_t)n; int m = 0;
        for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) {
            float r, t = ring_pos(x, y, &r); if (kind[y][x] == 255 || (int)r != k) continue;
            int i = m++; while (i && key[i - 1] > t) { key[i] = key[i - 1]; ring[n + i] = ring[n + i - 1]; i--; }
            key[i] = t; ring[n + i] = (u16_t)(y * LW + x);
        }
        n += m;
    }
    ring_at[NRING] = (u16_t)n;
    for (int y = 0; y < HH; y++) for (int x = 0; x < HW; x++) in[y][x] = (kind[2 * y][2 * x] & kind[2 * y][2 * x + 1] & kind[2 * y + 1][2 * x] & kind[2 * y + 1][2 * x + 1]) != 255;
}
void life_plate(void)
{
    for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) if (kind[y][x] != 255) kind[y][x] = fuse[y][x] = 0;
    for (int y = 0; y < HH; y++) for (int x = 0; x < HW; x++) { food[y][x] = 0.8f; drug[y][x] = phage[0][y][x] = phage[1][y][x] = phage[2][y][x] = 0; count[y][x] = crowd[y][x] = 0; }
    row = 0; spin = 0; for (int s = 0; s < 3; s++) absent[s] = 0;
    for (int i = 0; i < 6; i++) { int x, y; life_spot(&x, &y); life_drop(D_SEED_A + i % 3, x, y, 0.3f); }
}

/* ---- things that happen to the dish */
static void put(int x, int y, int s) { kind[y][x] = (u8_t)s; energy[y][x] = ENERGY; resist[y][x] = 0; fuse[y][x] = 0; }
void life_drop(int what, int cx, int cy, float v)
{
    int r = what <= D_SEED_C ? 3 + (int)(6 * v) : 4 + (int)(14 * v);
    for (int y = cy - r; y <= cy + r; y++) for (int x = cx - r; x <= cx + r; x++) {
        int d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
        if (d > r * r || !life_in_dish(x, y)) continue;
        float *f = &food[y / 2][x / 2];
        switch (what) {
        case D_FOOD:   *f = 2.0f; break;
        case D_DRUG:   drug[y / 2][x / 2] = 1.2f; break;
        case D_PHAGE:  phage[0][y / 2][x / 2] = phage[1][y / 2][x / 2] = phage[2][y / 2][x / 2] = 0.5f; if (kind[y][x] && !fuse[y][x]) fuse[y][x] = (u8_t)(1 + below(FUSE)); break;
        case D_UV:     if (kind[y][x]) { if (chance(0.55f)) kind[y][x] = 0; else { kind[y][x] = (u8_t)(1 + below(3)); resist[y][x] = (u8_t)below(256); } } break;
        case D_SCRAPE: kind[y][x] = 0; break;
        default:       put(x, y, what + 1); if (*f < 1) *f = 1; drug[y / 2][x / 2] = 0; break;               /* on a plug of fresh agar */
        }
    }
}
void life_spin(int clicks) { spin = clampf(spin + 4.0f * clicks, -80, 80); }
static void swirl(int k)                                   /* one ring; the middle turns faster, so arms wind up */
{
    static u8_t t[4][400];
    spin_acc[k] += turn * (1.25f - k * (1.0f / NRING));
    int s = (int)spin_acc[k]; if (!s) return;
    spin_acc[k] -= s;
    const u16_t *p = ring + ring_at[k]; int n = ring_at[k + 1] - ring_at[k];
    s %= n; if (s < 0) s += n;
    u8_t *g[4] = { kind[0], energy[0], resist[0], fuse[0] };
    for (int a = 0; a < 4; a++) {
        for (int i = 0; i < n; i++) t[a][i] = g[a][p[i]];
        for (int i = 0, j = s; i < n; i++) { g[a][p[j]] = t[a][i]; if (++j == n) j = 0; }
    }
}

/* ---- one row of cells */
static float grow, inhibit, thin, vir, war, mut, move, eat;
static int cost;
static void step_params(void)
{
    float wet = 1.5f - 0.8f * life_p[P_AGAR];                                  /* cells spread and crawl faster on wet agar */
    grow = (0.07f + 0.18f * life_p[P_WARM]) * wet;
    eat = 0.005f + 0.010f * life_p[P_WARM];
    cost = 2 + (int)(4.99f * life_p[P_WARM]);
    inhibit = 0.86f - 0.46f * life_p[P_AGAR];
    thin = 0.35f * life_p[P_AGAR];
    vir = life_p[P_PHAGE] * (0.6f + 1.6f * life_p[P_PHAGE] * life_p[P_PHAGE]);
    war = 0.40f * life_p[P_WAR] * life_p[P_WAR];
    mut = life_p[P_MUTATE] * life_p[P_MUTATE];
    move = life_p[P_SWARM] * wet;
}
static void cell_row(int y)
{
    u8_t *k = kind[y];
    for (int x = 0; x < LW; x++) {
        int me = k[x];
        if (me == 255) continue;
        float *f = &food[y >> 1][x >> 1], dr = drug[y >> 1][x >> 1];
        const u8_t *a = old0 + x, *b = old1 + x, *c = old2 + x;                /* a[1] is above, b[1] is this cell */
        if (!me) {
            if (*f < 0.34f) continue;                                         /* spent agar must recover first: hence travelling fronts */
            const u8_t n[8] = { a[0], a[1], a[2], b[0], b[2], c[0], c[1], c[2] };
            int live = 0; for (int i = 0; i < 8; i++) live += n[i] - 1u < 3u;
            if (live < 2) continue;
            float d = crowd[y >> 1][x >> 1] * (1 / 196.0f);
            if (d > inhibit) continue;
            float p = grow * (live > 3 ? 1.0f : live * 0.28f) * (*f > 0.6f ? 1.0f : *f * 1.6f);
            if (!chance(p)) continue;
            int i = below(8); while (n[i] - 1u >= 3u) i = (i + 1) & 7;
            const u8_t rn[8] = { re0[x], re0[x + 1], re0[x + 2], re1[x], re1[x + 2], re2[x], re2[x + 1], re2[x + 2] };
            int s = n[i], r = rn[i];
            if (dr * 200 > r + 24) continue;                                  /* no foothold in the drug */
            if (r && chance(r * (0.45f / 255))) continue;                     /* resistance costs growth */
            if (chance(0.02f + 0.5f * mut)) { r += below(81) - 40; r = r < 0 ? 0 : r > 255 ? 255 : r; now.mutants++; }
            if (chance(0.15f * mut)) s = 1 + below(3);                         /* a sector of another strain */
            k[x] = (u8_t)s; energy[y][x] = ENERGY / 2; resist[y][x] = (u8_t)r; fuse[y][x] = 0; now.born++;
            continue;
        }
        int s = me - 1, dead = 0;
        if (fuse[y][x]) {
            if (--fuse[y][x] == 0) { phage[s][y >> 1][x >> 1] += 0.5f + 1.5f * vir; now.lysed++; dead = 1; } else now.infected++;
        } else if (chance(phage[s][y >> 1][x >> 1] * vir + 0.0008f * vir * vir)) fuse[y][x] = FUSE;    /* some carry it asleep */
        int e = energy[y][x] - cost;
        if (*f > eat) { *f -= eat; e += cost + 1 + cost / 3; }
        if (e > ENERGY) e = ENERGY;
        if (e <= 0) { e = 0; if (chance(0.25f)) { dead = 1; now.starved++; } }
        energy[y][x] = (u8_t)e;
        float over = dr * 200 - resist[y][x];
        if (over > 0 && chance(over * (0.12f / 100))) { dead = 1; now.drugged++; }
        float d = crowd[y >> 1][x >> 1] * (1 / 196.0f) - inhibit;
        if (d > 0.08f && chance(thin * d)) { dead = 1; now.thinned++; }
        int kin = (a[0] - 1u < 3u) + (a[1] - 1u < 3u) + (a[2] - 1u < 3u) + (b[0] - 1u < 3u) + (b[2] - 1u < 3u) + (c[0] - 1u < 3u) + (c[1] - 1u < 3u) + (c[2] - 1u < 3u);
        if ((kin < 4 && chance(0.20f - 0.06f * kin)) || chance(0.002f)) dead = 1;   /* crumbs do not last, nor does anyone for ever */
        if (war > 0) {
            u8_t foe = (u8_t)(s == 0 ? 3 : s);                                 /* A > B > C > A */
            int n = (a[1] == foe) + (b[0] == foe) + (b[2] == foe) + (c[1] == foe);
            if (n && chance(war * n)) {
                now.warred++;
                k[x] = foe; energy[y][x] = ENERGY / 2; fuse[y][x] = 0; now.cells++; now.strain[foe - 1]++; now.resist += resist[y][x];
                continue;
            }
        }
        if (dead) { k[x] = 0; continue; }
        now.cells++; now.strain[s]++; now.resist += resist[y][x];
    }
}
/* hungry cells crawl towards food */
static void swarm_row(int y)
{
    static const signed char dx[8] = { 1, 1, 0, -1, -1, -1, 0, 1 }, dy[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
    for (int x = 0; x < LW; x++) {
        int s = kind[y][x];
        if (s - 1u >= 3u || still[y][x >> 3] >> (x & 7) & 1) continue;
        u32_t q = rnd();
        if ((q & 0xFFFF) > move * 26000.0f) continue;
        int i = q >> 16 & 7, nx = x + dx[i], ny = y + dy[i];
        int fx = x + 4 * dx[i], fy = y + 4 * dy[i];
        if (!life_in_dish(nx, ny) || kind[ny][nx] || !life_in_dish(fx, fy)) continue;
        int kin = 0; for (int j = 0; j < 8; j++) { int ax = nx + dx[j], ay = ny + dy[j]; kin += (u32_t)ax < LW && (u32_t)ay < LH && kind[ay][ax] == s; }
        if (kin < 3) continue;                                                /* they keep together */
        if (food[fy >> 1][fx >> 1] < food[y >> 1][x >> 1] + 0.02f) continue;
        kind[ny][nx] = (u8_t)s; energy[ny][nx] = energy[y][x]; resist[ny][nx] = resist[y][x]; fuse[ny][nx] = fuse[y][x];
        kind[y][x] = 0; still[ny][nx >> 3] |= (u8_t)(1 << (nx & 7)); now.moved++;
    }
}

/* ---- the fields */
static void diffuse(float (*g)[HW], int y, float d, float keep)
{
    static float up[5][HW];                                                   /* the row above as it was, per field */
    float *u = up[g == food ? 0 : g == drug ? 1 : g == phage[0] ? 2 : g == phage[1] ? 3 : 4];
    float left = g[y][0];
    for (int x = 0; x < HW; x++) {
        float v = g[y][x];
        if (in[y][x]) {
            float l = x && in[y][x - 1] ? left : v, r = x < HW - 1 && in[y][x + 1] ? g[y][x + 1] : v;
            float a = y && in[y - 1][x] ? u[x] : v, b = y < HH - 1 && in[y + 1][x] ? g[y + 1][x] : v;
            float w = (v + d * (l + r + a + b - 4 * v)) * keep;
            g[y][x] = w < 1e-6f ? 0 : w;
        }
        left = v; u[x] = v;
    }
}
static void field_row(int y)
{
    float in_flow = 0.0020f + 0.0095f * life_p[P_FEED], dose = 1.15f * life_p[P_DRUG];
    diffuse(food, y, 0.09f - 0.07f * life_p[P_AGAR], 1.0f); diffuse(drug, y, 0.04f, 1.0f);
    for (int s = 0; s < 3; s++) diffuse(phage[s], y, 0.15f, 0.90f);
    for (int x = 0; x < HW; x++) if (in[y][x]) {
        float *f = &food[y][x]; if (*f < 1) *f += in_flow; else *f *= 0.998f;
        int m = x < HW / 2 ? HW / 2 - x : x - HW / 2;                          /* bands: full in the middle, then half, then none */
        float want = dose * (m < 9 ? 1.0f : m < 19 ? 0.5f : 0.0f);
        drug[y][x] += 0.06f * (want - drug[y][x]);
        now.food += *f;
    }
    for (int x = 0; x < HW; x++) count[y][x] = 0;
    for (int x = 0; x < 2 * LW; x++) count[y][x % LW >> 1] += kind[2 * y + x / LW][x % LW] - 1u < 3u;
}
static void crowd_row(int y)                                                  /* living cells in the 7 x 7 blocks around, 0..196 */
{
    int col[HW];
    int y0 = y < 3 ? 0 : y - 3, y1 = y > HH - 4 ? HH - 1 : y + 3;
    for (int x = 0; x < HW; x++) { int c = 0; for (int j = y0; j <= y1; j++) c += count[j][x]; col[x] = c; }
    for (int x = 0; x < HW; x++) {
        int c = 0; for (int i = x < 3 ? 0 : x - 3; i <= x + 3 && i < HW; i++) c += col[i];
        crowd[y][x] = (u8_t)c;
    }
}

/* ---- a step in slices: NRING rings, LH cell rows, LH swarm rows, HH field rows, HH crowd rows, the end */
static void save_row(u8_t *o, u8_t *r, int y)
{
    for (int x = 0; x < LW; x++) { o[x + 1] = y < LH ? kind[y][x] : 0; r[x + 1] = y < LH ? resist[y][x] : 0; }
}
int life_slice(void)
{
    int r = row++;
    if (r == 0) {
        memset(&now, 0, sizeof now); step_params();
        turn = clampf(0.15f * spin, -1.2f, 1.2f);                              /* slow enough for the LCD to follow */
        if (spin < 0.5f && spin > -0.5f) spin = turn = 0;
        spin -= turn;
    }
    if (r < NRING) { if (turn != 0) swirl(r); return 0; }
    r -= NRING;
    if (r == 0) {
        for (int x = 0; x < LW + 2; x++) old0[x] = old1[x] = old2[x] = 0;
        save_row(old2, re2, 0);
    }
    if (r < LH) {
        for (int x = 0; x < LW + 2; x++) { old0[x] = old1[x]; old1[x] = old2[x]; re0[x] = re1[x]; re1[x] = re2[x]; }
        save_row(old2, re2, r + 1);
        cell_row(r); for (int i = 0; i < LW / 8; i++) still[r][i] = 0;
        return 0;
    }
    r -= LH; if (r < LH) { if (move > 0.02f) swarm_row(r); return 0; }
    r -= LH; if (r < HH) { field_row(r); return 0; }
    r -= HH; if (r < HH) { crowd_row(r); return 0; }
    row = 0;
    if (now.cells) now.resist /= 255.0f * now.cells;
    now.food /= HW * HH * 0.9f;
    for (int s = 0; s < 3; s++) {                                             /* spores */
        absent[s] = now.strain[s] > 12 ? 0 : absent[s] + 1;
        if (absent[s] > (now.cells < 150 ? 25 : 150)) { int x, y; life_spot(&x, &y); life_drop(D_SEED_A + s, x, y, 0.2f); absent[s] = 0; }
    }
    memcpy(&life, &now, sizeof life);                                          /* the runtime has no struct copy */
    return 1;
}

/* ---- the picture. The picture is calmer than the cells, so that shapes can be followed on the LCD:
   a pixel shows the strain that holds most of the 3 x 3 around it, and keeps its state for at least HOLD pictures.
   The textures are fixed to the glass: A solid, B diagonal stripes, C dots */
#define HOLD 3                                             /* at 10 pictures a second */
static u8_t shown[LH][LW], held[LH][LW];                   /* shown: 0 or the strain */
static int pixel(int k, int x, int y) { return k == 1 || (k == 2 && ((x + y) & 3) < 2) || (k == 3 && (x & 3) < 2 && (y & 3) < 2); }
void life_look(int y)
{
    for (int x = 0; x < LW; x++) {
        if (held[y][x]) { held[y][x]--; continue; }
        if (kind[y][x] == 255) continue;
        int n[4] = { 0, 0, 0, 0 };
        for (int j = y ? y - 1 : 0; j <= y + 1 && j < LH; j++) for (int i = x ? x - 1 : 0; i <= x + 1 && i < LW; i++) if (kind[j][i] != 255) n[kind[j][i]]++;
        int was = shown[y][x], best = n[2] > n[1] ? 2 : 1; if (n[3] > n[best]) best = 3;
        int live = n[1] + n[2] + n[3], to = live >= (was ? 3 : 5) ? best : 0;
        if (to && was && n[best] < n[was] + 3) to = was;                       /* borders do not flicker */
        if (to != was) { shown[y][x] = (u8_t)to; if (pixel(to, x, y) != pixel(was, x, y)) held[y][x] = HOLD; }
    }
}
void life_render(u8_t *fb, int view, int band)
{
    static const u8_t bayer[4][4] = { { 1, 9, 3, 11 }, { 13, 5, 15, 7 }, { 4, 12, 2, 10 }, { 16, 8, 14, 6 } };
    for (int i = 0; i < LW; i++) fb[band * LW + i] = 0;
    for (int y = 8 * band; y < 8 * band + 8; y++) for (int x = 0; x < LW; x++) {
        int k = kind[y][x], on;
        if (k == 255) on = life_in_dish(x, y - 1) || life_in_dish(x, y + 1) || life_in_dish(x - 1, y) || life_in_dish(x + 1, y);
        else if (view == V_CELLS) on = pixel(shown[y][x], x, y);
        else {
            float v = view == V_FOOD ? food[y / 2][x / 2] : view == V_DRUG ? drug[y / 2][x / 2]
                    : view == V_PHAGE ? 2 * (phage[0][y / 2][x / 2] + phage[1][y / 2][x / 2] + phage[2][y / 2][x / 2]) : k ? resist[y][x] / 200.0f : 0;
            on = v * 16 >= bayer[y & 3][x & 3];
        }
        if (on) fb[(y >> 3) * LW + x] |= (u8_t)(1 << (y & 7));
    }
}
