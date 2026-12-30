/* A petri dish: three strains of bacteria on agar, one cell per LCD pixel, over chemical fields at half resolution.
   No hardware access, so it also compiles on a computer (life_host.c). */
#ifndef LIFE_H
#define LIFE_H
typedef unsigned char u8_t; typedef unsigned short u16_t; typedef unsigned int u32_t;
#define LW 128
#define LH 64
enum { P_FEED, P_AGAR, P_WARM, P_DRUG, P_MUTATE, P_PHAGE, P_WAR, P_SWARM, NPARAM };   /* faders 1-8, each 0..1 */
enum { D_SEED_A, D_SEED_B, D_SEED_C, D_FOOD, D_DRUG, D_PHAGE, D_UV, D_SCRAPE };        /* pads 1-8 */
enum { V_CELLS, V_FOOD, V_DRUG, V_PHAGE, V_RESIST };

typedef struct {                      /* counted over the last whole step */
    int cells, strain[3], infected;
    int born, starved, thinned, drugged, lysed, warred, moved, mutants;
    float food, resist;               /* means over the dish, over the living */
} life_stats;
extern life_stats life;
extern float life_p[NPARAM];

void life_init(u32_t seed);           /* once: also builds the dish */
void life_plate(void);                /* a fresh plate with a few colonies */
int  life_slice(void);                /* a small part of a step; returns 1 when the step is complete */
void life_spin(int clicks);           /* swirl the dish: the cells move, the food in the agar stays */
void life_drop(int kind, int x, int y, float strength);   /* strength 0..1 */
void life_spot(int *x, int *y);       /* a random place in the dish */
int  life_in_dish(int x, int y);
void life_look(int y);                /* once per picture, every row: brings the shown picture up to date with the cells */
void life_render(u8_t *fb, int view, int band);   /* one ST7565 page of fb[], as in lcd.h */
void life_stir(u32_t v);              /* makes the chances differ from run to run */
#endif
