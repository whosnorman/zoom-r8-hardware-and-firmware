#!/bin/sh
# Build the FREEDOOM app: the open-source engine (vendor/doomgeneric, GPL-2, fetched by fetch.sh and compiled
# unchanged) with our R8 platform layer (r8/). Output: out/FREEDOOM.BIN (R8APPS/FREEDOOM.BIN on the card).
# The game data, vendor/freedoom1.wad, goes on the card as DOOM/FREEDOOM.WAD.
set -e
cd "$(dirname "$0")"
CGT=${CGT:-/Applications/ti/ti-cgt-c6000_8.5.0.LTS}
. ../font.sh
[ -d vendor/doomgeneric/doomgeneric ] || ./fetch.sh
mkdir -p out
[ -f ../out/r8rts.lib ] || ../build_rts.sh
E=vendor/doomgeneric/doomgeneric
FLAGS="-mv6740 --abi=eabi --c99 -O2 --mem_model:data=far --mem_model:const=far --no_compress --disable:sploop --interrupt_threshold=1000 --display_error_number"
ENGINE="dummy am_map doomdef doomstat dstrings d_event d_items d_iwad d_loop d_main d_mode d_net f_finale f_wipe g_game
 hu_lib hu_stuff info i_cdmus i_endoom i_joystick i_scale i_sound i_timer memio m_argv m_bbox m_cheat m_config m_controls
 m_fixed m_menu m_misc m_random p_ceilng p_doors p_enemy p_floor p_inter p_lights p_map p_maputl p_mobj p_plats p_pspr
 p_saveg p_setup p_sight p_spec p_switch p_telept p_tick p_user r_bsp r_data r_draw r_main r_plane r_segs r_sky r_things
 sha1 sounds statdump st_lib st_stuff s_sound tables v_video wi_stuff w_checksum w_file w_main w_wad z_zone"
# the engine: its own warnings are not ours to fix
for f in $ENGINE; do
    [ out/$f.obj -nt $E/$f.c ] && continue
    "$CGT/bin/cl6x" $FLAGS --no_warnings -DCMAP256 -DFEATURE_SOUND -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
        -Icompat -I"$CGT/include" -I$E --obj_directory=out -c $E/$f.c >out/$f.log 2>&1 || { cat out/$f.log; exit 1; }
done
"$CGT/bin/cl6x" $FONTDEF $FLAGS --diag_warning=225 -DCMAP256 -DFEATURE_SOUND -Icompat -I"$CGT/include" -Ir8 -I$E -I../synth -I../forth \
    --obj_directory=out --asm_directory=out -k \
    entry.asm vectors.asm strasg.asm ../synth/hw.c ../synth/lcd.c ../synth/panel.c ../synth/battery.c ../forth/sd.c ../forth/fat.c ../r8lib.c \
    r8/boot.c r8/snd.c r8/mus.c r8/blit.c r8/plat.c r8/libc.c $(for f in $ENGINE; do printf 'out/%s.obj ' $f; done) \
    -z l2.cmd --library=../out/r8rts.lib -o out/freedoom.out -m out/freedoom.map
"$CGT/bin/dis6x" out/freedoom.out > out/freedoom.dis
if grep -qE "\.fphead|SPLOOP" out/freedoom.dis; then echo "error: compact instructions or SPLOOP" >&2; exit 1; fi
python3 -I ../../tools/mkapp.py out/freedoom.out out/FREEDOOM.BIN
