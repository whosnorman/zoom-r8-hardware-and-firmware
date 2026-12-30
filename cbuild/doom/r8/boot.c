/* FREEDOOM app, start-up (L2): hardware, the LCD text console, the game data file from the card into DDR, the panel,
   then the engine. The engine and its platform layer are in DDR (plat.c). */
#include "hw.h"
#include "lcd.h"
#include "panel.h"
#include "battery.h"
#include "fat.h"
#include "font.h"
#include "r8doom.h"

void audio_pump(void) {}                    /* lcd.c calls it; audio runs in the interrupt here */
extern u8 __r8_bss_start[], __r8_bss_end[], __r8_ddrbss_start[], __r8_ddrbss_end[];
u32 dm_wad_size;
volatile u16 dm_keyq[64];
volatile u32 dm_keyq_w;

/* ---- text on the LCD */
void con_row(int r, const char *s, int inverse)
{
    for (int c = 0; c < 21; c++) {
        int ch = *s ? (u8)*s++ : ' ';
        if (ch < 32 || ch > 126) ch = '?';
        for (int k = 0; k < 6; k++) fb[r * 128 + c * 6 + k] = (u8)(FONT6[ch - 32][k] ^ (inverse ? 0xFF : 0));
    }
    fb[r * 128 + 126] = fb[r * 128 + 127] = inverse ? 0xFF : 0;
    lcd_mark(r);
}
static char lines[7][22];
void con_line(const char *s)
{
    for (int i = 0; i < 6; i++) for (int c = 0; c < 22; c++) lines[i][c] = lines[i + 1][c];
    int c = 0;
    while (s[c] && s[c] != '\n' && c < 21) { lines[6][c] = s[c]; c++; }
    lines[6][c] = 0;
    for (int i = 0; i < 7; i++) con_row(1 + i, lines[i], 0);
    dm_flush();
}

/* ---- the power switch (as in every app): GP8[12] = on, GP7[0] holds the power */
#define PWR_SWITCH (1u << 12)
#define PWR_HOLD   (1u << 16)
static u32 sw_off_at;
void dm_power_check(void)
{
    if (battery_poll() != BATT_EMPTY) {
        if (REG(GPIO_B8 + G_IN) & PWR_SWITCH) { sw_off_at = 0; return; }
        if (!sw_off_at) { sw_off_at = TSCL | 1; return; }
        if (TSCL - sw_off_at < CPU_HZ / 50) return;
    }
    snd_stop();
    for (int i = 0; i < 1024; i++) fb[i] = 0;
    for (int r = 0; r < 8; r++) lcd_mark(r);
    lcd_flush();
    REG(GPIO_B67 + G_CLR) = PWR_HOLD;
    for (;;) ;
}

/* ---- key events: every byte from the panel passes here (panel_raw), in the interrupt once it runs */
static u8 k_status, k_nd;
static void raw(u8 b)
{
    if (b & 0x80) { k_status = b; k_nd = 0; return; }
    if (k_status >= 0x80 && k_status <= 0xA7 && k_nd++ == 0 && (b == 3 || b == 4))
        dm_keyq[dm_keyq_w++ & 63] = (u16)(k_status << 8 | b);
}

void con_fatal(const char *title, const char *msg)
{
    snd_stop();
    for (int r = 0; r < 8; r++) con_row(r, "", 0);
    con_row(0, title, 1);
    for (int r = 1; r < 7 && *msg; r++) {           /* wrap at 21 characters */
        char l[22]; int c = 0;
        while (*msg && *msg != '\n' && c < 21) l[c++] = *msg++;
        if (*msg == '\n') msg++;
        l[c] = 0; con_row(r, l, 0);
    }
    con_row(7, "EXIT: back to the R8", 0);
    dm_flush();
    u32 rd = dm_keyq_w;
    for (;;) {
        panel_poll(); dm_power_check();
        while (rd != dm_keyq_w) if (dm_keyq[rd++ & 63] == (0x93 << 8 | 3)) { delay_us(200000); r8_restart(); }
    }
}

/* ---- the game data file: DOOM/FREEDOOM.WAD, read whole to WAD_BASE */
#define EXT_MAX 4096
static fat_ext *const ext = (fat_ext *)0xC0F00000u;     /* 48 KB at the top of the app DDR window */
static void bar(u32 done, u32 total)
{
    u32 w = (u32)((unsigned long long)done * 120 / total);
    for (u32 x = 0; x < 128; x++) fb[4 * 128 + x] = x < 4 || x >= 124 ? 0 : x - 4 < w ? 0x7E : x == 4 || x == 123 ? 0x7E : 0x42;
    lcd_mark(4); dm_flush();
}
void dm_load_wad(void)                 /* (not static: the simulator test replaces it) */
{
    fat_ent e; fat_map_t m;
    int r = fat_mount();
    if (r) con_fatal("NO CARD", r == FAT_SD ? "The SD card did not answer." : "No FAT32 file system on the card.");
    if (fat_find("DOOM/FREEDOOM.WAD", &e)) con_fatal("NO GAME DATA", "DOOM/FREEDOOM.WAD is not on the card.");
    if (e.size < 12 || e.size > WAD_MAX) con_fatal("GAME DATA", "FREEDOOM.WAD has an impossible size.");
    r = fat_map(&e, &m, ext, EXT_MAX);
    if (r) con_fatal("GAME DATA", r == FAT_TOOBIG ? "FREEDOOM.WAD is too fragmented: copy it to the card again."
                                                 : "FREEDOOM.WAD: the card's file table is damaged.");
    con_row(3, "loading game data", 0);
    for (u32 off = 0; off < e.size; ) {
        u32 n = e.size - off; if (n > 0x40000) n = 0x40000;
        bar(off, e.size);
        if (fat_read_at(&m, off, WAD_BASE + off, n)) con_fatal("CARD ERROR", "Reading FREEDOOM.WAD failed.");
        off += n;
        dm_power_check();
    }
    bar(1, 1);
    if (WAD_BASE[0] != 'I' || WAD_BASE[1] != 'W' || WAD_BASE[2] != 'A' || WAD_BASE[3] != 'D')
        con_fatal("GAME DATA", "FREEDOOM.WAD is not a game data file.");
    dm_wad_size = e.size;
}

int main(void)
{
    for (u8 *p = __r8_bss_start; p < __r8_bss_end; p++) *p = 0;
    for (u8 *p = __r8_ddrbss_start; p < __r8_ddrbss_end; p++) *p = 0;
    TSCL = 0;
    REG(0x01848308u) = 1;                   /* MAR194: cache 0xC2000000-0xC2FFFFFF too (stock sets 192, 193, 195 only),
                                               since the data file reaches into it */
    battery_init();
    psc_enable(PSC1, 3); psc_enable(PSC1, 10); psc_enable(PSC1, 13);
    pinmux_stock();
    lcd_init(); lcd_contrast(LCD_CONTRAST_STOCK[4]);        /* stock's default setting, 5 */
    for (int r = 0; r < 8; r++) con_row(r, "", 0);
    con_row(0, "FREEDOOM", 1); dm_flush();
    dm_load_wad();
    for (int r = 1; r < 8; r++) con_row(r, "", 0);
    panel_raw = raw;
    panel_init();
    snd_start();
    doom_run();
    return 0;
}
