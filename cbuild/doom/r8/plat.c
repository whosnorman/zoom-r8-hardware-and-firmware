/* FREEDOOM app, the engine's platform layer (DDR): what the engine's i_system, i_video, i_input and sound driver
   files provide on other systems, on the R8's drivers (boot.c, snd.c, blit.c). The engine source itself is used
   unchanged (cbuild/doom/engine; GPL-2). */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include "doomtype.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "d_event.h"
#include "d_main.h"
#include "d_player.h"
#include "i_system.h"
#include "i_video.h"
#include "i_sound.h"
#include "i_timer.h"
#include "m_argv.h"
#include "m_controls.h"
#include "v_video.h"
#include "w_wad.h"
#include "w_file.h"
#include "z_zone.h"
#include "doomgeneric.h"
#include "lcd.h"
#include "panel.h"
#include "r8doom.h"

void M_FindResponseFile(void);
void D_DoomMain(void);
extern int screenblocks, detailLevel, showMessages;
extern boolean automapactive, menuactive;

/* ================= start */
volatile u32 dm_frames;                     /* frames drawn; start-up text goes to the LCD until the first */
void doom_run(void)
{
    static char *argv[] = { "freedoom", "-iwad", "freedoom1.wad", 0 };
    myargc = 3; myargv = argv;
    M_FindResponseFile();
    screenblocks = 11;                      /* the view fills the frame; our own small status line replaces the bar */
    detailLevel = 1;                        /* half the columns: the LCD shows 128 anyway */
    key_up = 0;                             /* UP opens doors here; fader 2 walks (see set_controls) */
    key_nextweapon = KEY_PGDN; key_prevweapon = KEY_PGUP;   /* the wheel, with the first set of controls */
    D_DoomMain();
    for (;;) doomgeneric_Tick();
}

/* ================= doomgeneric's hooks */
pixel_t *DG_ScreenBuffer;
void DG_Init(void) {}
void DG_DrawFrame(void) {}
void DG_SetWindowTitle(const char *t) { (void)t; }
int  DG_GetKey(int *pressed, unsigned char *key) { (void)pressed; (void)key; return 0; }
uint32_t DG_GetTicksMs(void) { return dm_ms; }
void DG_SleepMs(uint32_t ms)
{
    uint32_t t0 = dm_ms;
    while (dm_ms - t0 < ms) dm_power_check();
}

/* ================= i_system */
void I_Init(void) {}
void I_BindVariables(void) {}
void I_AtExit(atexit_func_t func, boolean run_on_error) { (void)func; (void)run_on_error; }
void I_Tactile(int on, int off, int total) { (void)on; (void)off; (void)total; }
byte *I_ZoneBase(int *size) { *size = (int)ZONE_SIZE; return ZONE_BASE; }
boolean I_ConsoleStdout(void) { return false; }
void I_PrintBanner(char *msg) { puts(msg); }
void I_PrintDivider(void) {}
void I_PrintStartupBanner(char *gamedescription) { puts(gamedescription); }
boolean I_GetMemoryValue(unsigned int offset, void *value, int size) { (void)offset; (void)value; (void)size; return false; }
void I_Quit(void)
{
    snd_stop();
    for (int r = 0; r < 8; r++) con_row(r, "", 0);
    con_row(3, "   back to the R8...", 0); dm_flush();
    delay_us(300000);
    r8_restart();
}
void I_Error(char *error, ...)
{
    static char msg[160];
    va_list ap; va_start(ap, error); vsnprintf(msg, sizeof msg, error, ap); va_end(ap);
    con_fatal("ENGINE ERROR", msg);
}

/* ================= i_video */
byte *I_VideoBuffer;
boolean screenvisible = true, screensaver_mode = false;
int usegamma = 0, usemouse = 0, mouse_threshold = 10, vanilla_keyboard_mapping = 1;
float mouse_acceleration = 2.0f;
static byte vbuf[SCREENWIDTH * SCREENHEIGHT];
byte dm_pal[768];                          /* the current palette (r, g, b), after the engine's gamma */
#define pal dm_pal

static int pal_curve = -1, pal_dirty;

void I_InitGraphics(void) { I_VideoBuffer = vbuf; }
void I_ShutdownGraphics(void) {}
void I_GraphicsCheckCommandLine(void) {}
void I_SetWindowTitle(char *title) { (void)title; }
void I_CheckIsScreensaver(void) {}
void I_SetGrabMouseCallback(grabmouse_callback_t func) { (void)func; }
void I_DisplayFPSDots(boolean dots_on) { (void)dots_on; }
void I_BindVideoVariables(void) {}
void I_EnableLoadingDisk(void) {}
void I_BeginRead(void) {}
void I_EndRead(void) {}
void I_StartFrame(void) {}
void I_UpdateNoBlit(void) {}
void I_ReadScreen(byte *scr) { memcpy(scr, I_VideoBuffer, SCREENWIDTH * SCREENHEIGHT); }
void I_SetPalette(byte *palette)
{
    for (int i = 0; i < 768; i++) pal[i] = gammatable[usegamma][palette[i]];
    pal_dirty = 1;
}
int I_GetPaletteIndex(int r, int g, int b)
{
    int best = 0, bd = 0x7FFFFFFF;
    for (int i = 0; i < 256; i++) {
        int dr = r - pal[3 * i], dg = g - pal[3 * i + 1], db = b - pal[3 * i + 2], d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

/* our status line: health bottom left, ammo bottom right, in 3 x 5 digits on a cleared strip */
static const u8 DIG[12][3] = {      /* column bits, bit 0 = top; 10 = '+', 11 = '-' */
    {0x1F,0x11,0x1F}, {0x12,0x1F,0x10}, {0x1D,0x15,0x17}, {0x15,0x15,0x1F}, {0x07,0x04,0x1F}, {0x17,0x15,0x1D},
    {0x1F,0x15,0x1D}, {0x01,0x01,0x1F}, {0x1F,0x15,0x1F}, {0x17,0x15,0x1F}, {0x04,0x0E,0x04}, {0x04,0x04,0x04} };
static void hud_put(int x, int glyph)     /* rows 58..62, with a clear row above and below */
{
    for (int i = 0; i < 4; i++) {
        if (x + i < 0 || x + i > 127) continue;
        u8 col = i < 3 && glyph >= 0 ? DIG[glyph][i] : 0;
        fb[7 * 128 + x + i] = (u8)((fb[7 * 128 + x + i] & 0x01) | (col << 2));
    }
}
static void hud_num(int x, int v, int lead)
{
    if (v < 0) v = 0; if (v > 999) v = 999;
    hud_put(x - 1, -1);
    if (lead >= 0) { hud_put(x, lead); x += 4; }
    if (v >= 100) { hud_put(x, v / 100); x += 4; }
    if (v >= 10) { hud_put(x, v / 10 % 10); x += 4; }
    hud_put(x, v % 10);
}
static void hud(void)
{
    if (gamestate != GS_LEVEL || automapactive || menuactive) return;
    player_t *p = &players[consoleplayer];
    hud_num(1, p->health, 10);
    ammotype_t a = weaponinfo[p->readyweapon].ammo;
    if (a != am_noammo) { int v = p->ammo[a]; hud_num(v >= 100 ? 115 : v >= 10 ? 119 : 123, v, -1); }
}

/* ---- the menu as plain text in the R8's font: the engine's own menu lettering is too small to read at 128 x 64.
   The engine's menu state is read through its globals (m_menu.c is compiled unchanged; these mirror its types). */
typedef struct { short status; char name[10]; void (*routine)(int); char alphaKey; } r8_menuitem;
typedef struct r8_menu_s { short numitems; struct r8_menu_s *prevMenu; r8_menuitem *menuitems; void (*routine)(void); short x, y, lastOn; } r8_menu;
extern r8_menu *currentMenu, MainDef, LoadDef, SaveDef, ReadDef1, ReadDef2;
static int old_controls;                    /* 1: the first set (UP/DOWN walk, the wheel changes weapon) */
static int extra_row;                       /* the cursor is on the row this file adds to the main menu */
extern short itemOn;
extern int messageToPrint, saveStringEnter;
extern char *messageString;
extern char savegamestrings[10][24];
extern int showMessages, detailLevel, screenblocks, sfxVolume, musicVolume, mouseSensitivity;
static const struct { const char *lump, *label; } LABELS[] = {
    { "M_NGAME", "New game" }, { "M_OPTION", "Options" }, { "M_LOADG", "Load game" }, { "M_SAVEG", "Save game" },
    { "M_RDTHIS", "Help" }, { "M_QUITG", "Quit" },
    { "M_EPI1", "Episode 1" }, { "M_EPI2", "Episode 2" }, { "M_EPI3", "Episode 3" }, { "M_EPI4", "Episode 4" },
    { "M_JKILL", "1 Easiest" }, { "M_ROUGH", "2 Easy" }, { "M_HURT", "3 Normal" }, { "M_ULTRA", "4 Hard" }, { "M_NMARE", "5 Hardest" },
    { "M_ENDGAM", "End game" }, { "M_MESSG", "Messages" }, { "M_DETAIL", "Detail" }, { "M_SCRNSZ", "Screen size" },
    { "M_MSENS", "Turn speed" }, { "M_SVOL", "Sound volume" }, { "M_SFXVOL", "Effects" }, { "M_MUSVOL", "Music" },
};
static int text_menu(void)                      /* 0: not a menu this can show (the help pictures) */
{
    char row[32];
    if (messageToPrint && messageString) {      /* a question or notice: wrapped at 21 characters */
        const char *m = messageString;
        con_row(0, "", 1);
        for (int r = 1; r < 8; r++) {
            int n = 0;
            while (*m == ' ' && n == 0) m++;
            while (*m && *m != '\n' && n < 21) row[n++] = *m++;
            if (n == 21 && *m && *m != '\n' && *m != ' ') {         /* break at the last space */
                int k = n; while (k > 0 && row[k - 1] != ' ') k--;
                if (k > 0) { m -= n - k; n = k; }
            }
            if (*m == '\n') m++;
            row[n] = 0; con_row(r, row, 0);
        }
        return 1;
    }
    r8_menu *mn = currentMenu;
    if (!mn || mn == &ReadDef1 || mn == &ReadDef2) return 0;
    const char *title = "MENU";
    const char *first = mn->menuitems[0].name;
    if (mn == &LoadDef) title = "LOAD GAME"; else if (mn == &SaveDef) title = "SAVE GAME";
    else if (!strcmp(first, "M_NGAME")) title = "FREEDOOM"; else if (!strcmp(first, "M_EPI1")) title = "NEW GAME";
    else if (!strcmp(first, "M_JKILL")) title = "SKILL"; else if (!strcmp(first, "M_ENDGAM")) title = "OPTIONS";
    else if (!strcmp(first, "M_SFXVOL")) title = "SOUND VOLUME";
    con_row(0, title, 1);
    int r = 1;
    for (int i = 0; i < mn->numitems && r < 8; i++) {
        r8_menuitem *it = &mn->menuitems[i];
        if (it->status < 0) continue;           /* the row a slider is drawn on */
        const char *label = it->name; int val = -1; const char *word = 0;
        for (unsigned k = 0; k < sizeof LABELS / sizeof LABELS[0]; k++) if (!strcmp(it->name, LABELS[k].lump)) label = LABELS[k].label;
        if (mn == &LoadDef || mn == &SaveDef) {
            snprintf(row, sizeof row, "%c%d %.17s%s", i == itemOn ? '>' : ' ', i + 1, savegamestrings[i],
                     saveStringEnter && i == itemOn ? "_" : "");
        } else {
            if (!strcmp(it->name, "M_MESSG")) word = showMessages ? "on" : "off";
            else if (!strcmp(it->name, "M_DETAIL")) word = detailLevel ? "low" : "high";
            else if (!strcmp(it->name, "M_SCRNSZ")) val = screenblocks - 3;
            else if (!strcmp(it->name, "M_MSENS")) val = mouseSensitivity;
            else if (!strcmp(it->name, "M_SFXVOL")) val = sfxVolume;
            else if (!strcmp(it->name, "M_MUSVOL")) val = musicVolume;
            if (word) snprintf(row, sizeof row, "%c%-14s %s", i == itemOn ? '>' : ' ', label, word);
            else if (val >= 0) snprintf(row, sizeof row, "%c%-14s %d", i == itemOn ? '>' : ' ', label, val);
            else snprintf(row, sizeof row, "%c%s", i == itemOn && !extra_row ? '>' : ' ', label);
        }
        con_row(r++, row, 0);
    }
    if (mn == &MainDef && r < 8) {              /* not the engine's: handled in menu_key */
        snprintf(row, sizeof row, "%cControls: %s", extra_row ? '>' : ' ', old_controls ? "keys" : "fader+wheel");
        con_row(r++, row, 0);
    }
    for (; r < 8; r++) con_row(r, "", 0);
    return 1;
}

static enum { LINES, INVERTED, NORMAL } view;   /* F1: the picture of the level; the first two are light on dark */
void I_FinishUpdate(void)
{
    int curve = (fader_known & (1u << 7)) ? fader[7] : 40;     /* fader 8: brightness */
    if (curve != pal_curve || pal_dirty) { pal_curve = curve; pal_dirty = 0; dm_palette(pal, curve); }
    if (fader_known & (1u << 8)) snd_master(fader[8] * 2);     /* MASTER: volume */
    if (fader_known & (1u << 6)) { dm_sharp = fader[6] / 8; dm_detail = fader[6]; }    /* fader 7: edge emphasis, or the lines' detail */
    if (menuactive && text_menu()) {
        /* drawn as text */
    } else {
        if (view == LINES && gamestate == GS_LEVEL && !automapactive && !menuactive) dm_lines();
        else dm_blit(I_VideoBuffer);
        hud();
    }
    dm_flush();
    dm_frames++;
    dm_power_check();
}

/* ================= i_input: panel keys, pads, the wheel and fader 2 become key and mouse events */
static const struct { u8 st; u8 key, key2; } KEYMAP[] = {
    { 0x94, KEY_UPARROW, KEY_USE },                             /* UP: open doors, use switches (menu: up) */
    { 0x95, KEY_DOWNARROW, 0 }, { 0x96, KEY_RIGHTARROW, 0 }, { 0x97, KEY_LEFTARROW, 0 },
    { 0x98, KEY_ENTER, KEY_FIRE },                              /* ENTER: fire (menu: select) */
    { 0x93, KEY_ESCAPE, 0 },
    { 0x9E, KEY_STRAFE_L, 0 }, { 0x9F, KEY_STRAFE_R, 0 },       /* REW, FF: step sideways */
    { 0xA0, KEY_RSHIFT, 0 }, { 0xA1, KEY_USE, 0 }, { 0xA2, KEY_FIRE, 0 },   /* STOP: run, PLAY: use, REC: fire */
    { 0xA3, 'y', 0 }, { 0xA4, KEY_TAB, 0 }, { 0xA5, 'n', 0 }, { 0xA6, KEY_F11, 0 },   /* under the screen: yes, map, no, gamma */
    { 0x8F, '1', 0 }, { 0x90, '2', 0 }, { 0x91, '3', 0 }, { 0x92, '4', 0 },  /* track status keys 1-7: weapons */
    { 0x99, '5', 0 }, { 0x9A, '6', 0 }, { 0x9B, '7', 0 },
};
static void post(int down, int key)
{
    event_t ev;
    ev.type = down ? ev_keydown : ev_keyup;
    ev.data1 = key; ev.data2 = key < 128 ? key : 0; ev.data3 = 0; ev.data4 = 0;
    D_PostEvent(&ev);
}
#define TURN_CLICK 273                      /* one wheel click: 12 degrees (273 * 8 of 65536 a turn), over 3 tics */
#define WALK_DEAD 8                         /* fader 2: this far either side of the middle stands still */
/* The main menu's extra row, "Controls". The engine's cursor (itemOn) stays where it is while the cursor is on it.
   Returns 1 when the key press was used here and must not reach the engine. */
static int menu_key(int key)
{
    if (!menuactive || currentMenu != &MainDef || messageToPrint) { extra_row = 0; return 0; }
    if (extra_row) {
        if (key == KEY_DOWNARROW) { extra_row = 0; itemOn = 0; }
        else if (key == KEY_UPARROW) { extra_row = 0; itemOn = (short)(MainDef.numitems - 1); }
        else if (key == KEY_ENTER || key == KEY_LEFTARROW || key == KEY_RIGHTARROW) {
            old_controls = !old_controls;
            key_up = old_controls ? KEY_UPARROW : 0;
        } else if (key == KEY_ESCAPE) { extra_row = 0; return 0; }
        return 1;
    }
    if ((key == KEY_DOWNARROW && itemOn == MainDef.numitems - 1) || (key == KEY_UPARROW && itemOn == 0)) { extra_row = 1; return 1; }
    return 0;
}
static u32 key_rd, pad_rd, pads_held;
static int turn_left;                       /* turning still to hand out */
void I_InitInput(void) { key_rd = dm_keyq_w; pad_rd = pad_q_w; }
void I_GetEvent(void)
{
    while (key_rd != dm_keyq_w) {
        u16 k = dm_keyq[key_rd++ & 63];
        if (k == (0x8A << 8 | 3)) { view = view == LINES ? INVERTED : view == INVERTED ? NORMAL : LINES; dm_invert = view != NORMAL; }    /* F1 */
        for (unsigned i = 0; i < sizeof KEYMAP / sizeof KEYMAP[0]; i++)
            if (KEYMAP[i].st == (k >> 8)) {
                int down = (k & 0xFF) == 3;
                if (down && menu_key(KEYMAP[i].key)) continue;
                post(down, KEYMAP[i].key);
                if (KEYMAP[i].key2 && !old_controls) post(down, KEYMAP[i].key2);     /* ENTER fires, UP opens doors */
            }
    }
    while (pad_rd != pad_q_w) {                                 /* any pad: fire while at least one is held */
        u16 m = pad_q[pad_rd++ & 31];
        u32 bit = 1u << (m >> 8), was = pads_held;
        if (m & 0xFF) pads_held |= bit; else pads_held &= ~bit;
        if (!was && pads_held) post(1, KEY_FIRE);
        if (was && !pads_held) post(0, KEY_FIRE);
    }
    unsigned cs = _disable_interrupts();
    int w = wheel_delta; wheel_delta = 0;
    _restore_interrupts(cs);
    if (menuactive || gamestate != GS_LEVEL) {                  /* menus: the wheel moves the cursor */
        for (; w > 0; w--) if (!menu_key(KEY_DOWNARROW)) { post(1, KEY_DOWNARROW); post(0, KEY_DOWNARROW); }
        for (; w < 0; w++) if (!menu_key(KEY_UPARROW)) { post(1, KEY_UPARROW); post(0, KEY_UPARROW); }
        turn_left = 0;
        return;
    }
    if (old_controls) {                                         /* the wheel changes weapon; fader 2 does nothing */
        for (; w > 0; w--) { post(1, KEY_PGDN); post(0, KEY_PGDN); }
        for (; w < 0; w++) { post(1, KEY_PGUP); post(0, KEY_PGUP); }
        turn_left = 0;
        return;
    }
    /* in the level: the wheel turns, fader 2 walks; both go to the engine as mouse movement, once per call */
    turn_left += w * TURN_CLICK;
    int turn = turn_left / 3;
    if (!turn) turn = turn_left;
    turn_left -= turn;
    int walk = 0;
    if (fader_known & (1u << 1)) {
        int v = (int)fader[1] - 64, a = v < 0 ? -v : v;
        if (a > WALK_DEAD) { a = (a - WALK_DEAD) * 50 / (63 - WALK_DEAD); if (a > 50) a = 50; walk = v < 0 ? -a : a; }
    }
    if (turn || walk) {
        event_t ev;
        ev.type = ev_mouse; ev.data1 = 0; ev.data2 = turn; ev.data3 = walk; ev.data4 = 0;
        D_PostEvent(&ev);
    }
}
void I_StartTic(void) { I_GetEvent(); }

/* ================= the data file: already in memory, so lumps are used in place */
extern wad_file_class_t stdc_wad_file;
static wad_file_t the_wad;
static wad_file_t *r8_open(char *path)
{
    (void)path;
    if (!dm_wad_size) return NULL;
    the_wad.file_class = &stdc_wad_file;
    the_wad.mapped = WAD_BASE;
    the_wad.length = dm_wad_size;
    return &the_wad;
}
static void r8_close(wad_file_t *w) { (void)w; }
static size_t r8_read(wad_file_t *w, unsigned int offset, void *buffer, size_t n)
{
    if (offset >= w->length) return 0;
    if (n > w->length - offset) n = w->length - offset;
    memcpy(buffer, w->mapped + offset, n);
    return n;
}
wad_file_class_t stdc_wad_file = { r8_open, r8_close, r8_read };

/* ================= sound effects: the lumps are 8-bit samples with an 8-byte header, mixed in the interrupt */
static boolean use_prefix;
static snddevice_t sfx_devices[] = { SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER,
                                     SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32 };
static boolean sfx_init(boolean use_sfx_prefix) { use_prefix = use_sfx_prefix; return true; }
static void sfx_shutdown(void) {}
static int sfx_lump(sfxinfo_t *sfx)
{
    char name[16];
    if (sfx->link) sfx = sfx->link;
    snprintf(name, sizeof name, use_prefix ? "ds%s" : "%s", sfx->name);
    return W_GetNumForName(name);
}
static void sfx_update(void) {}
static void vols(int vol, int sep, int *l, int *r)
{
    *l = (254 - sep) * vol / 254; *r = sep * vol / 254;
    if (*l < 0) *l = 0; if (*l > 127) *l = 127;
    if (*r < 0) *r = 0; if (*r > 127) *r = 127;
}
static void sfx_params(int channel, int vol, int sep) { int l, r; vols(vol, sep, &l, &r); snd_params(channel, l, r); }
static int sfx_start(sfxinfo_t *sfx, int channel, int vol, int sep)
{
    if (channel < 0 || channel >= SND_CH) return -1;
    int lump = sfx->lumpnum;
    unsigned len = W_LumpLength(lump);
    const byte *d = W_CacheLumpNum(lump, PU_STATIC);
    if (len < 8 + 34 || d[0] != 3 || d[1] != 0) return -1;
    unsigned rate = d[2] | d[3] << 8, n = d[4] | d[5] << 8 | d[6] << 16 | (unsigned)d[7] << 24;
    if (n > len - 8 || n <= 48 || rate < 4000 || rate > 48000) return -1;
    int l, r; vols(vol, sep, &l, &r);
    snd_play(channel, d + 8 + 16, n - 32, rate, l, r);       /* 16 padding samples at each end */
    return channel;
}
static void sfx_stop(int channel) { snd_stop_ch(channel); }
static boolean sfx_playing(int channel) { return snd_playing(channel); }
static void sfx_cache(sfxinfo_t *sounds, int num_sounds) { (void)sounds; (void)num_sounds; }
sound_module_t DG_sound_module = { sfx_devices, sizeof sfx_devices / sizeof sfx_devices[0], sfx_init, sfx_shutdown,
    sfx_lump, sfx_update, sfx_params, sfx_start, sfx_stop, sfx_playing, sfx_cache };

/* music: the lumps are standard MIDI files, played by r8/mus.c with the instruments in the GENMIDI lump */
static boolean mus_ok(void)
{
    int l = W_CheckNumForName("GENMIDI");
    mus_init(l >= 0 ? W_CacheLumpNum(l, PU_STATIC) : NULL);
    return true;
}
static void mus_shutdown(void) { mus_stop(); }
static void mus_setvol(int v) { mus_volume(v); }
static void mus_pause_on(void) { mus_pause(1); }
static void mus_pause_off(void) { mus_pause(0); }
typedef struct { const byte *data; int len; } song_t;
static song_t the_song;
static void *mus_reg(void *data, int len) { the_song.data = data; the_song.len = len; return &the_song; }
static void mus_unreg(void *h) { (void)h; mus_stop(); }
static void mus_start(void *h, boolean loop) { song_t *s = h; if (s) mus_play(s->data, (u32)s->len, loop); }
static void mus_halt(void) { mus_stop(); }
static boolean mus_is_playing(void) { return mus_playing(); }
static void mus_poll(void) {}
music_module_t DG_music_module = { NULL, 0, mus_ok, mus_shutdown, mus_setvol, mus_pause_on, mus_pause_off, mus_reg,
    mus_unreg, mus_start, mus_halt, mus_is_playing, mus_poll };

/* ================= text the engine prints: on the LCD until the first frame */
void r8_console(const char *s)
{
    static char line[22]; static int n;
    if (dm_frames) return;
    for (; *s; s++) {
        if (*s == '\n' || n == 21) { line[n] = 0; if (n) con_line(line); n = 0; if (*s == '\n') continue; }
        if (*s >= 32 && *s < 127) line[n++] = *s;
    }
}

/* settings of sound back ends we don't have (the engine's settings table points at them) */
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;
