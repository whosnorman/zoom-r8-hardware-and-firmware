/* The R8 side of the FREEDOOM app: what the L2 drivers (boot.c, snd.c, blit.c) give the engine's platform layer
   (plat.c, libc.c, in DDR). */
#ifndef R8DOOM_H
#define R8DOOM_H
#include "hw.h"

#define WAD_BASE   ((u8 *)0xC1000000u)      /* the game data file, read whole from the card at start */
#define WAD_MAX    0x02000000u
#define ZONE_BASE  ((u8 *)0xC3000000u)      /* the engine's zone memory */
#define ZONE_SIZE  0x00C00000u
#define HEAP_BASE  ((u8 *)0xC3C00000u)      /* malloc */
#define HEAP_SIZE  0x00200000u

/* boot.c */
extern u32 dm_wad_size;                     /* bytes of the data file at WAD_BASE */
void dm_load_wad(void);                     /* DOOM/FREEDOOM.WAD from the card to WAD_BASE */
void con_row(int r, const char *s, int inverse);    /* one 21-character text row on the LCD (not flushed) */
void con_line(const char *s);               /* add a line to the scrolling start-up text and show it */
void con_fatal(const char *title, const char *msg); /* show a message, wait for EXIT, restart; never returns */
void dm_power_check(void);                  /* the power switch and an empty battery: call often */
/* key events from the panel, filled in the interrupt: status << 8 | 3 (down) or 4 (up) */
extern volatile u16 dm_keyq[64];
extern volatile u32 dm_keyq_w;

/* snd.c */
#define SND_CH 16
extern volatile u32 dm_ms;                  /* milliseconds since the interrupt started */
extern int dm_audio_ok;                     /* the McASP started (master clock present) */
extern volatile u32 dm_underruns;
void snd_start(void);                       /* McASP transmit and the 8 kHz interrupt: audio, panel, clock */
void snd_stop(void);
void snd_play(int ch, const u8 *data, u32 len, u32 rate, int vl, int vr);   /* 8-bit unsigned samples */
void snd_params(int ch, int vl, int vr);    /* volumes 0..127 */
void snd_stop_ch(int ch);
int  snd_playing(int ch);
void snd_master(int v);                     /* 0..256 */

/* mus.c */
void mus_init(const u8 *genmidi);           /* tables; the GENMIDI lump (or 0: no instruments, silence) */
void mus_play(const u8 *midi, u32 len, int loop);
void mus_stop(void);
void mus_pause(int on);
void mus_volume(int v);                     /* 0..127 */
int  mus_playing(void);
void mus_advance(int frames);               /* (the mixer's) */
int  mus_frame(s32 *l, s32 *r);

/* blit.c */
extern int dm_invert;                      /* 1: the whole LCD inverted (the default) */
void dm_flush(void);                        /* send fb to the LCD, inverted if dm_invert */
extern int dm_sharp;                       /* edge emphasis in eighths (0 = none, default 5) */
void dm_palette(const u8 *rgb, int curve);  /* 256 x (r, g, b); curve 0 (as is) .. 127 (much brighter) */
void dm_blit(const u8 *src);                /* 320 x 200, 8-bit -> fb (128 x 64, dithered) */

/* lines.c */
extern int dm_detail;                      /* 0..127: how much of the level gets lines */
void dm_lines(void);                        /* the level the engine has just drawn, as lines -> fb */

/* plat.c (DDR) */
extern volatile u32 dm_frames;
void doom_run(void);                        /* never returns */
#endif
