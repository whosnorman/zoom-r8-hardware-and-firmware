/* FREEDOOM app: the drivers, the audio interrupt and the hot drawing loops in L2 RAM; the engine and its data in the
   app DDR window 0xC0000000-0xC00FFFFF (an app file version 2, loaded by the chooser). Buffers outside the file:
   0xC1000000 the game data file (up to 32 MB), 0xC3000000 the engine's zone (12 MB), 0xC3C00000 malloc (2 MB),
   the stack below 0xC3FFFFF0. */
--entry_point=r8_boot
--zero_init=off
--ram_model
--diag_suppress=10063
--diag_suppress=10068
MEMORY
{
    L2  : origin = 0x11800000, length = 0x0002C000
    DDR : origin = 0xC0000000, length = 0x00100000
}
SECTIONS
{
    GROUP > L2
    {
        .text:entry
        .vecs   ALIGN(1024)
        .l2text  { hw.obj(.text) lcd.obj(.text) panel.obj(.text) battery.obj(.text) sd.obj(.text) fat.obj(.text)
                   r8lib.obj(.text) boot.obj(.text) snd.obj(.text) mus.obj(.text) blit.obj(.text) lines.obj(.text) r_draw.obj(.text) }
        .l2const { hw.obj(.const) lcd.obj(.const) panel.obj(.const) battery.obj(.const) sd.obj(.const) fat.obj(.const)
                   boot.obj(.const) snd.obj(.const) mus.obj(.const) blit.obj(.const) lines.obj(.const) }
        .l2data  { hw.obj(.fardata) lcd.obj(.fardata) panel.obj(.fardata) battery.obj(.fardata) sd.obj(.fardata)
                   fat.obj(.fardata) boot.obj(.fardata) snd.obj(.fardata) mus.obj(.fardata) blit.obj(.fardata) lines.obj(.fardata) }
        GROUP : RUN_START(__r8_bss_start), RUN_END(__r8_bss_end)
        {
            .l2bss { hw.obj(.far) lcd.obj(.far) panel.obj(.far) battery.obj(.far) sd.obj(.far) fat.obj(.far)
                     boot.obj(.far) snd.obj(.far) mus.obj(.far) blit.obj(.far) lines.obj(.far) }
        }
    }
    GROUP > DDR
    {
        .text
        .const
        .switch
        .rodata
        .fardata
        .neardata
        .data
        .cinit
        GROUP : RUN_START(__r8_ddrbss_start), RUN_END(__r8_ddrbss_end)
        {
            .bss
            .far
        }
    }
}
__r8_stack_top = 0xC3FFFFF0;
