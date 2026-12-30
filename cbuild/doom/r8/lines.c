/* FREEDOOM app, the line picture (L2): the level as light lines on a dark screen. Few pixels change as the player
   moves, so the slow LCD keeps the picture sharp. Nothing is taken from the drawn frame. The wall list the renderer
   leaves behind (drawsegs, front to back) is projected again at 128 x 64, every pixel gets the number of the surface
   it shows, and a line two pixels wide is drawn wherever two different surfaces meet. The renderer's sprite list
   becomes solid shapes. Low steps get no line (fader 7 sets how low), and the eye height is taken without the walking
   bob, so that the picture holds still while it can. A set bit in fb is a dark pixel: dm_flush inverts the LCD. */
#include <stdlib.h>
#include <string.h>
#include "doomstat.h"
#include "i_swap.h"
#include "info.h"
#include "p_local.h"
#include "r_local.h"
#include "w_wad.h"
#include "z_zone.h"
#include "lcd.h"
#include "r8doom.h"

typedef unsigned long long u64;
#define W 128
#define H 64
enum { FLOOR, CEIL, WALL, STEP = 128 };     /* surface numbers; WALL + n is the n-th wall plane, + STEP for the face of
                                               a height change rather than a full wall */
int dm_detail = 64;                         /* 0..127, fader 7 */

static u8 surf[W][H];
static fixed_t occ[W][H];                   /* the scale of what can hide a sprite at this pixel (0: nothing) */
static u64 pic[W], body[W], lie[W], stand[W];
static u8 open_top[W], open_end[W];     /* the rows still open in each column: open_top .. open_end - 1 */
#define FAR (FRACUNIT * 2 / 5)              /* the scale at 400 units: a 128-unit wall is 16 rows high */
static int joint[W];                        /* the 16 or 32 unit piece of the last wall in each column */
static fixed_t eye, shrink;                 /* the eye's height; LCD rows for a row of the renderer's view */

static u64 rows(int a, int b)               /* bits a .. b - 1 */
{
    if (a < 0) a = 0;
    if (b > H) b = H;
    return a >= b ? 0 : (~0ull >> (H - (b - a))) << a;
}
static int row(fixed_t h, fixed_t scale)    /* the first LCD row below height h (above the eye) at this scale */
{
    long long y = ((long long)h * scale >> 16) * shrink >> 16;
    y = (H / 2 * FRACUNIT + FRACUNIT / 2 - y) >> 16;
    return y < 0 ? 0 : y > H ? H : (int)y;
}
static int tall(fixed_t h, fixed_t scale)   /* a height change that is worth a line at this distance: 3 rows */
{
    return ((long long)h * scale >> 16) * shrink >> 16 >= 3 * FRACUNIT;
}
static int column(int c) { return (2 * c + 1) * viewwidth / (2 * W); }     /* the renderer's column at LCD column c */

static void fill(int c, int a, int b, int s, fixed_t hide)
{
    for (; a < b; a++) { surf[c][a] = (u8)s; occ[c][a] = hide; }
}
/* a line along a wall between two rows of one surface; prev joins it to the column before */
static void mark(int c, int r, int *prev)
{
    int a = r, b = r;
    if (*prev >= 0) { if (*prev < a) a = *prev; if (*prev > b) b = *prev; }
    *prev = r;
    pic[c] |= rows(a - 1, b + 1) & rows(open_top[c], open_end[c]);
}

static int is_door(const line_t *l)
{
    switch (l->special) { case 1: case 26: case 27: case 28: case 31: case 32: case 33: case 34: case 117: case 118: return 1; }
    return 0;
}

/* walls in one plane share a number, so a wall split into pieces has no line at the joints */
static struct { angle_t a; fixed_t d; } plane[STEP - WALL];
static int planes;
static int wall_plane(const seg_t *s)
{
    angle_t a = s->angle;
    int f = a >> ANGLETOFINESHIFT, n;
    fixed_t d = FixedMul(s->v1->x - viewx, finesine[f]) - FixedMul(s->v1->y - viewy, finecosine[f]);
    for (n = 0; n < planes; n++)
        if (abs((int)(plane[n].a - a)) < (int)(ANG45 / 16) && abs(plane[n].d - d) < 3 * FRACUNIT) return WALL + n;
    if (planes == STEP - WALL) return STEP - 1;
    plane[planes].a = a; plane[planes].d = d; planes++;
    return WALL + n;
}

static fixed_t along(int n, int x)          /* where on wall plane n renderer column x looks, from a fixed point in the level */
{
    int f = plane[n].a >> ANGLETOFINESHIFT;
    angle_t t = viewangle + xtoviewangle[x] - plane[n].a;  /* 0..180 degrees: the look direction against the wall */
    t >>= ANGLETOFINESHIFT;
    if (t >= FINEANGLES / 2) t = FINEANGLES / 2 - 1;
    return FixedMul(viewx, finecosine[f]) + FixedMul(viewy, finesine[f]) + FixedMul(plane[n].d, finetangent[t]);
}
static int differ(int a, int b) { return a != b && (a < WALL || b < WALL || (a ^ b) != STEP); }
static int far_corner(int p, int q, fixed_t a, fixed_t b)   /* two full walls meeting far away, neither in front of the other */
{
    return p >= WALL && p < STEP && q >= WALL && q < STEP && a < FAR && b < FAR && abs(a - b) < a / 8;
}

static void walls(void)
{
    fixed_t step = dm_detail >= 96 ? 0 : dm_detail >= 32 ? 8 * FRACUNIT : 24 * FRACUNIT;   /* height changes up to this are not
                                                   drawn; 24 is the highest step the player can walk up */
    planes = 0;
    for (drawseg_t *ds = drawsegs; ds < ds_p; ds++) {
        const seg_t *s = ds->curline;
        const sector_t *f = s->frontsector, *b = s->backsector;
        fixed_t fc = f->ceilingheight, ff = f->floorheight, bc = 0, bf = 0;
        int id = wall_plane(s), door = 0, pc = -1, pf = -1, slat[4] = { -1, -1, -1, -1 };
        if (b) {
            bc = b->ceilingheight; bf = b->floorheight;
            if (f->ceilingpic == skyflatnum && b->ceilingpic == skyflatnum) fc = bc;
            door = is_door(s->linedef) || bc <= bf;
        }
        for (int c = ds->x1 * W / viewwidth; c < W; c++) {
            int x = column(c);
            if (x < ds->x1) continue;
            if (x > ds->x2) break;
            int t = open_top[c], e = open_end[c];
            if (t >= e) continue;
            joint[c] = along(id - WALL, x) >> (FRACBITS + (abs(plane[id - WALL].d) < 48 * FRACUNIT ? 4 : 5));
            fixed_t sc = ds->scale1 + (x - ds->x1) * ds->scalestep;
#define ROW(h) (r = row((h) - eye, sc), r < t ? t : r > e ? e : r)
            int r, y0 = ROW(fc), y1 = ROW(ff);
            if (!b) {
                fill(c, t, y0, CEIL, sc); fill(c, y0, y1, id, sc); fill(c, y1, e, FLOOR, sc);
                open_top[c] = open_end[c] = 0;
                continue;
            }
            int u = ROW(bc), l = ROW(bf);           /* the opening */
            if (u < y0) u = y0;
            if (l > y1) l = y1;
            if (l < u) l = u;
            fill(c, t, y0, CEIL, bc > fc ? sc : 0);
            fill(c, y0, u, door || (fc - bc > step && tall(fc - bc, sc)) ? id | STEP : CEIL, sc);
            fill(c, l, y1, bf - ff > step && tall(bf - ff, sc) ? id | STEP : FLOOR, sc);
            fill(c, y1, e, FLOOR, ff > bf ? sc : 0);
            if (door && fc > bc)                    /* slats, where there is room for them */
                for (int k = 0; k < 4; k++) {
                    fixed_t h = bc + (k + 1) * 24 * FRACUNIT;
                    int q = row(h - eye, sc);
                    if (h + 12 * FRACUNIT > fc || row(bc - eye, sc) - row(bc + 24 * FRACUNIT - eye, sc) < 5) break;
                    mark(c, q, &slat[k]);
                }
            if (bc - fc > step && tall(bc - fc, sc)) mark(c, y0, &pc);   /* an edge with nothing visible behind it */
            if (ff - bf > step && tall(ff - bf, sc)) mark(c, y1, &pf);
            open_top[c] = (u8)u; open_end[c] = (u8)l;
        }
    }
    int blank = 0;
    for (int c = 0; c < W; c++) {
        u64 v = pic[c], h = 0;
        const u8 *p = surf[c], *q = surf[c < W - 1 ? c + 1 : c];
        for (int y = 0; y < H; y++) {
            if (y < H - 1 && differ(p[y], p[y + 1])) v |= 3ull << y;
            if (differ(p[y], q[y]) && !far_corner(p[y], q[y], occ[c][y], occ[c < W - 1 ? c + 1 : c][y])) h |= 1ull << y;
        }
        lie[c] = v; stand[c] = h;
        blank += !v;
    }
    if (blank > W * 3 / 4)                      /* facing a wall so close that its edges are outside the view: its joints */
        for (int c = 0; c < W - 1; c++) if (!lie[c] && !lie[c + 1] && joint[c] != joint[c + 1]) stand[c] = ~0ull;
    for (int c = 0; c < W; c++) pic[c] = lie[c] | stand[c] | (c ? stand[c - 1] : 0);
}

/* ---- sprites: the shape of one picture into body[], x in renderer columns, top edge at height h above the eye */
static int c0, c1;
static void shape(int lump, int x1, int x2, fixed_t frac, fixed_t step, fixed_t h, fixed_t scale, int hidden)
{
    const patch_t *p = W_CacheLumpNum(firstspritelump + lump, PU_CACHE);
    c0 = W; c1 = -1;
    for (int c = x1 * W / viewwidth; c < W; c++) {
        int x = column(c);
        if (x < x1) continue;
        if (x > x2) break;
        int i = (frac + (x - x1) * step) >> FRACBITS;
        body[c] = 0;
        if (c < c0) c0 = c;
        c1 = c;
        if (i < 0 || i >= SHORT(p->width)) continue;
        for (const column_t *o = (const column_t *)((const byte *)p + LONG(p->columnofs[i])); o->topdelta != 0xff;
             o = (const column_t *)((const byte *)o + o->length + 4))
            body[c] |= rows(row(h - o->topdelta * FRACUNIT, scale), row(h - (o->topdelta + o->length) * FRACUNIT, scale));
        if (hidden) for (int y = 0; y < H; y++) if (occ[c][y] > scale) body[c] &= ~(1ull << y);
    }
}
static u64 at(int c) { return c < c0 || c > c1 ? 0 : body[c]; }
static void paint(int solid)                /* solid, or a one-pixel outline; either way with a dark gap around it */
{
    for (int c = c0 - 1; c <= c1 + 1; c++) {
        if (c < 0 || c >= W) continue;
        u64 m = at(c), l = at(c - 1), r = at(c + 1);
        pic[c] &= ~(m | m << 1 | m >> 1 | l | r);
        pic[c] |= solid ? m : m & ~(m << 1 & m >> 1 & l & r);
    }
}
static void things(void)
{
    if (vissprite_p == vissprites) return;
    for (vissprite_t *v = vsprsortedhead.next; v != &vsprsortedhead; v = v->next) {
        int fl = v->mobjflags;
        if (fl & MF_CORPSE) continue;
        if ((fl & MF_NOBLOCKMAP) && !(fl & MF_MISSILE) && v->scale > FRACUNIT) continue;    /* blood and smoke in the face */
        shape(v->patch, v->x1, v->x2, v->startfrac, v->xiscale, v->gzt - eye, v->scale, 1);
        /* enemies, barrels, pickups, shots and explosions are solid; scenery and half-invisible enemies are outlines */
        paint((fl & (MF_SHOOTABLE | MF_SPECIAL | MF_MISSILE | MF_NOBLOCKMAP)) && !(fl & MF_SHADOW));
    }
}
static void weapon(player_t *p)             /* an outline, solid while it fires */
{
    const state_t *st = p->psprites[ps_weapon].state;
    int fire = p->mo->state == &states[S_PLAY_ATK1] || p->mo->state == &states[S_PLAY_ATK2];
    fixed_t sy = p->psprites[ps_weapon].sy;
    if (sy < 48 * FRACUNIT) sy = 32 * FRACUNIT;                         /* without the walking bob */
    if (!st) return;
    const spriteframe_t *f = &sprites[st->sprite].spriteframes[st->frame & FF_FRAMEMASK];
    int lump = f->lump[0], flip = f->flip[0];
    fixed_t left = -159 * FRACUNIT - spriteoffset[lump], step = flip ? -pspriteiscale : pspriteiscale;
    int x1 = (centerxfrac + FixedMul(left, pspritescale)) >> FRACBITS, from = x1 < 0 ? 0 : x1;
    int x2 = ((centerxfrac + FixedMul(left + spritewidth[lump], pspritescale)) >> FRACBITS) - 1;
    shape(lump, from, x2 >= viewwidth ? viewwidth - 1 : x2, (flip ? spritewidth[lump] - 1 : 0) + (from - x1) * step, step,
          100 * FRACUNIT - sy + spritetopoffset[lump], pspritescale << detailshift, 0);
    paint(fire);
}

void dm_lines(void)
{
    player_t *p = &players[displayplayer];
    eye = p->mo->z + p->viewheight;
    shrink = H * FRACUNIT / viewheight;
    memset(pic, 0, sizeof pic); memset(occ, 0, sizeof occ);
    for (int c = 0; c < W; c++) {
        open_top[c] = 0; open_end[c] = H; joint[c] = 0;
        memset(surf[c], CEIL, H / 2); memset(surf[c] + H / 2, FLOOR, H / 2);
    }
    walls();
    things();
    weapon(p);
    for (int k = 0; k < 8; k++) {
        for (int c = 0; c < W; c++) fb[k * W + c] = (u8)(pic[c] >> (8 * k));
        lcd_mark(k);
    }
}
