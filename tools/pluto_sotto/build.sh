#!/bin/sh
# pluto_sotto for the host (tests) and the Pluto (armhf, static). Needs the sotto submodule (the
# fixed-point sotto 1200 decoder, the one the K6 plays with, at 8 kHz) and nothing else.
#   build.sh [host|pluto]    default: both, the Pluto's when its compiler is installed
#                            (Ubuntu: gcc-arm-linux-gnueabihf)
set -e
cd "$(dirname "$0")"
O=${OUT:-build}
F=../../sotto/c/fixed
SRC="pluto_sotto.c $F/sotto_fx_lr.c $F/sotto_fx_dec.c $F/fx_math.c $F/fx_tables.c"
FLAGS="-std=gnu11 -O3 -ffast-math -ffunction-sections -fdata-sections -Wl,--gc-sections -pthread
  -DSOTTO_V36 -DSOTTO_PITCH_THIRD"
[ -f "$F/sotto_fx_lr.c" ] || { echo "build.sh: git submodule update --init sotto" >&2; exit 1; }
mkdir -p "$O"
W="-Wall -Wextra"
if [ "$1" != pluto ]; then
  ${CC:-cc} $FLAGS $W $CFLAGS_EXTRA -o "$O/pluto_sotto" $SRC -lm
fi
A=arm-linux-gnueabihf
if [ "$1" = pluto ] || { [ -z "$1" ] && command -v $A-gcc >/dev/null; }; then
  $A-gcc $FLAGS $W -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -static -o "$O/pluto_sotto.armhf" $SRC -lm
  $A-strip "$O/pluto_sotto.armhf"
  sha256sum "$O/pluto_sotto.armhf"
fi
