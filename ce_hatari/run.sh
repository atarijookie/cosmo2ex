#!/bin/bash
# run.sh - one headless run of Hatari with the CosmosEx device
#
#   ./run.sh <tos image> <machine> <out dir> [interface] [vbls]
#   e.g. ./run.sh /shared/tos_images/tos104uk.img st out/tos104 acsi 1500
#
# machine: st / megast / ste / megaste / tt / falcon. interface: acsi (default) / scsi (tt, falcon) / cart.
# vbls: how long (50 per second), 1500 - Falcon TOS 4.04 needs ~4000 to the desktop.
# Out dir gets:
#   conout.txt   - the Atari console text (Cconws / Bconout), from Hatari's --conout 2
#   screen.png   - screenshot 100 VBLs before the end (+ registers and memory $380-$3f0 into hatari.txt)
#   hatari.txt   - Hatari's log + the command trace ([ce-acsi] / [ce-scsi] lines; cart: in ce.txt)
#   ce.txt       - debug output of the device firmware
# Extra Hatari options: HATARI_OPTS environment variable. RESET_VBL=N: warm reset at VBL N (vbls = the whole run).
# CE_INPUT=<file>: keyboard / mouse input script (hatari/ce_input.c), its screenshots go to the out dir.
# CE_FIFO=1: Hatari reads remote commands from <out dir>/.fifo (runner.py '@until': ends the run early, see there).
set -e

HERE=$(cd "$(dirname "$0")"; pwd)
TOS=${1:?tos image}
MACHINE=${2:?machine}
OUT=${3:?out dir}
IFACE=${4:-acsi}
VBLS=${5:-1500}

mkdir -p "$OUT"
OUT=$(cd "$OUT"; pwd)
rm -f "$OUT/screen.png" "$OUT/conout.txt" "$OUT/hatari.txt" "$OUT/ce.txt"

MEM=4                                   # MiB of ST RAM - TT 14 (all of it); Falcon 4, its memory test of 14 is slow
[ "$MACHINE" = tt ] && MEM=14
MACHINE_OPTS=""
[ "$MACHINE" = falcon ] && MACHINE_OPTS="--dsp none"    # 2x faster, TOS / CE_DD don't need the DSP

# at the end: screenshot, registers, the TOS crash area ($380: $12345678 + registers when TOS showed bombs)
printf 'screenshot %s\nr\nm l $380-$3f0\n' "$OUT/screen.png" > "$OUT/.shot.ini"
echo "b VBL = $((VBLS - 100)) :once :quiet :file $OUT/.shot.ini" > "$OUT/.start.ini"

# RESET_VBL=N: a warm reset (reset soft) at VBL N. The VBL counter starts again from 0 then - the screenshot breakpoint
# is set again for the rest of the run.
if [ -n "$RESET_VBL" ]; then
    printf 'reset soft\nb VBL = %d :once :quiet :file %s\n' $((VBLS - RESET_VBL - 100)) "$OUT/.shot.ini" > "$OUT/.reset.ini"
    echo "b VBL = $RESET_VBL :once :quiet :file $OUT/.reset.ini" > "$OUT/.start.ini"
fi

FIFO_OPTS=""
if [ -n "$CE_FIFO" ]; then
    rm -f "$OUT/.fifo"
    FIFO_OPTS="--cmd-fifo $OUT/.fifo"
fi

SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy CE_SHOT_DIR="$OUT" CE_DEVICE=$IFACE CE_TRACE=1 CE_LOG="$OUT/ce.txt" \
    "$HERE/build/hatari/src/hatari" --configfile /dev/null --tos "$TOS" --machine "$MACHINE" --memsize $MEM \
    --conout 2 --sound off --fast-forward on --confirm-quit off --statusbar off --drive-led off \
    --screenshot-format png --parse "$OUT/.start.ini" --run-vbls "$VBLS" $MACHINE_OPTS $FIFO_OPTS $HATARI_OPTS \
    > "$OUT/conout.txt" 2> "$OUT/hatari.txt" < /dev/null || echo "hatari exit code $?"

rm -f "$OUT/.shot.ini" "$OUT/.start.ini" "$OUT/.reset.ini" "$OUT/.fifo"
ls "$OUT"
