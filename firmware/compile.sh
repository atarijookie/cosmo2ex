#!/bin/sh
# Compiles the Pico firmwares with arduino-cli - runs inside the ce-pico-builder image (see build.sh),
# but works also on any machine with arduino-cli and the arduino-pico core installed.
#
# Each project is compiled from a copy, with the *.pio.h regenerated from the *.pio (pio_gen.sh) - so the build always
# matches the .pio files. When the committed .pio.h differ, there's a warning: run firmware/pioasm.sh and commit them,
# the Arduino IDE builds use those.
#
# usage: compile.sh <repo root> <output dir> <project ...>     project: ce_pico_hdd ce_pico_fdd ce_pico_display ce_pico_cart
#                                                               third_party_hardware/ce_bluescsi (path from the repo root)
#
# The results are named <project>_<DEVICE TYPE>.uf2 (e.g. ce_pico_hdd_W6100-EVB-PICO.uf2) - the device type is taken from
# the identity string in the firmware (fw_update.h: FW_DEVICE_TYPE), the web UI tells the user which file their device needs.
# ce_bluescsi and ce_pico_cart are HDDs of another type for the web UI, so their files are ce_pico_hdd_<DEVICE TYPE>.uf2 too.
#
# CE_BUILD_ID env var - the build id stored in the firmware identity (default: git describe, 'unknown' without git)

set -eu

SRC=$1
OUT=$2
shift 2

# The file system (FS) of HDD and FDD holds the new firmware during the update from the web UI (fw_update.cpp). Changing
# the flash / FS size changes the flash layout - the update from the web UI refuses such firmware, it must go via USB.

# Raspberry Pi Pico, with the Arduino IDE settings from ce_pico_hdd/readme.md and the top of ce_pico_hdd.ino
FQBN_HDD="rp2040:rp2040:rpipico:flash=2097152_524288,freq=133,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=nousb,ipbtstack=ipv4only,uploadmethod=picoprobe_cmsis_dap"
# the same on the W6100-EVB-Pico2 (Raspberry Pi Pico 2 board, RP2350) - tested on HW with the SCSI variant only (TT,
# 2026-12-06), the ACSI variant NOT tested on HW yet
FQBN_HDD2="rp2040:rp2040:rpipico2:arch=arm,flash=4194304_2097152,freq=150,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=nousb,ipbtstack=ipv4only,uploadmethod=picoprobe_cmsis_dap"

# Raspberry Pi Pico 2 W, with the Arduino IDE settings from ce_pico_fdd/readme.md and the top of ce_pico_fdd.ino
FQBN_FDD="rp2040:rp2040:rpipico2w:arch=arm,flash=4194304_2097152,freq=150,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=picosdk,ipbtstack=ipv4only,wificountry=worldwide,uploadmethod=picoprobe_cmsis_dap"

# BlueSCSI v2 board with a W6100-EVB-Pico / -Pico2 on the adapter, with the Arduino IDE settings from the top of
# third_party_hardware/ce_bluescsi/ce_bluescsi.ino - 2 builds
FQBN_BLUESCSI_EVB="rp2040:rp2040:rpipico:flash=2097152_524288,freq=133,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=nousb,ipbtstack=ipv4only,uploadmethod=picoprobe_cmsis_dap"
FQBN_BLUESCSI_EVB2="rp2040:rp2040:rpipico2:arch=arm,flash=4194304_2097152,freq=150,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=nousb,ipbtstack=ipv4only,uploadmethod=picoprobe_cmsis_dap"

# Cartridge port board (devices/v40_pico_cart) with a W6100-EVB-Pico / -Pico2, with the Arduino IDE settings from the
# top of ce_pico_cart/ce_pico_cart.ino - 225 MHz for the bus timing, USB stack for the debug output - 2 builds
# ce_scsi_tester (third_party_hardware/ce_scsi_tester): plain Pico / Pico 2 on a BlueSCSI v2 as SCSI initiator, USB serial -
# a test tool, not in the default build list / releases
FQBN_SCSI_TESTER="rp2040:rp2040:rpipico:flash=2097152_0,freq=133,opt=Optimize2,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=picosdk,ipbtstack=ipv4only,uploadmethod=default"
FQBN_SCSI_TESTER2="rp2040:rp2040:rpipico2:arch=arm,flash=4194304_0,freq=150,opt=Optimize2,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=picosdk,ipbtstack=ipv4only,uploadmethod=default"

FQBN_CART="rp2040:rp2040:rpipico:flash=2097152_524288,freq=225,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=picosdk,ipbtstack=ipv4only,uploadmethod=picoprobe_cmsis_dap"
FQBN_CART2="rp2040:rp2040:rpipico2:arch=arm,flash=4194304_2097152,freq=225,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=picosdk,ipbtstack=ipv4only,uploadmethod=picoprobe_cmsis_dap"

# RP2040-Zero (Waveshare and its clones), with the Arduino IDE settings from ce_pico_display/readme.md - Generic RP2040
# with the slow generic flash access (boot2), as the clones come with various flash chips
FQBN_DISPLAY="rp2040:rp2040:generic:flash=2097152_0,freq=133,boot2=boot2_generic_03h_4_padded_checksum,opt=Small,os=none,profile=Disabled,rtti=Disabled,stackprotect=Disabled,exceptions=Disabled,dbgport=Disabled,dbglvl=None,usbstack=picosdk,ipbtstack=ipv4only,uploadmethod=default"

BUILD_ID=${CE_BUILD_ID:-$(git -C "$SRC" describe --tags --always --dirty 2>/dev/null || echo unknown)}
echo "Build id: $BUILD_ID"

BUILD=$(mktemp -d)
trap 'rm -rf "$BUILD"' EXIT

mkdir -p "$OUT"

for projectPath in "$@"; do
    project=$(basename "$projectPath")      # the sketch name - e.g. ce_bluescsi for third_party_hardware/ce_bluescsi
    echo "Compiling $projectPath"

    case "$project" in
        ce_pico_fdd)     FQBNS=$FQBN_FDD ;;
        ce_pico_display) FQBNS=$FQBN_DISPLAY ;;
        ce_bluescsi)     FQBNS="$FQBN_BLUESCSI_EVB $FQBN_BLUESCSI_EVB2" ;;   # one firmware per board
        ce_pico_cart)    FQBNS="$FQBN_CART $FQBN_CART2" ;;                   # one firmware per board
        ce_scsi_tester)  FQBNS="$FQBN_SCSI_TESTER $FQBN_SCSI_TESTER2" ;;     # test tool, one per pico module
        ce_pico_hdd)     FQBNS="$FQBN_HDD $FQBN_HDD2" ;;                     # W6100-EVB-Pico + -Pico2
        *)               FQBNS=$FQBN_HDD ;;
    esac

    # copy of the sketch with freshly generated PIO headers (the repo might be read-only, as in build.sh)
    SKETCH="$BUILD/src/$project"
    mkdir -p "$SKETCH"
    cp -R "$SRC/$projectPath/." "$SKETCH"
    "$(dirname "$0")/pio_gen.sh" "$SKETCH"
    printf '#define CE_BUILD_ID "%s"\n' "$BUILD_ID" > "$SKETCH/build_id.h"     # used by fw_update.cpp, Arduino IDE builds don't have it

    for header in "$SKETCH"/*.pio.h; do
        [ -e "$header" ] || continue
        name=$(basename "$header")
        if ! cmp -s "$header" "$SRC/$projectPath/$name"; then
            echo "WARNING: $projectPath/$name is not up to date with its .pio - run firmware/pioasm.sh $projectPath and commit it"
        fi
    done

    variant=0
    for FQBN in $FQBNS; do
        variant=$((variant + 1))
        # the (slightly patched) Ethernet library shared by all the projects, must win over any other one
        arduino-cli compile \
            --fqbn "$FQBN" \
            --library "$SRC/third_party/Ethernet" \
            --build-path "$BUILD/$project-$variant" \
            --warnings default \
            "$SKETCH"

        # device type from the firmware identity ("CEFWID:dev=HDD;type=W6100-EVB-PICO;..."), the display has none
        TYPE=$(LC_ALL=C grep -aoE 'CEFWID:dev=[A-Z]+;type=[A-Z0-9-]+' "$BUILD/$project-$variant/$project.ino.bin" | head -n 1 | sed 's/.*type=//')
        if [ -z "$TYPE" ]; then
            case "$project" in
                ce_pico_display) TYPE=RP2040-ZERO ;;
                *) echo "ERROR: no firmware identity found in $project"; exit 1 ;;
            esac
        fi

        case "$project" in
            ce_bluescsi|ce_pico_cart) NAME="ce_pico_hdd_${TYPE}" ;;     # the web UI makes the name from dev (HDD) + type
            *)           NAME="${project}_${TYPE}" ;;
        esac
        cp "$BUILD/$project-$variant/$project.ino.uf2" "$OUT/$NAME.uf2"
        cp "$BUILD/$project-$variant/$project.ino.elf" "$OUT/$NAME.elf"
        echo "Created $OUT/$NAME.uf2"
    done
done
