#!/bin/sh
# Builds every Snake Leg Sample Editor effect into .ptfx files.
# usage: build.sh <toolchain prefix, e.g. /opt/gcc/bin/arm-none-eabi-> [outdir]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
TC=${1:-arm-none-eabi-}
OUT=${2:-$HERE/build}
mkdir -p "$OUT"
for src in delay_plus saturator lofi transient pitch_shift granular reverse_swell chorus_plus flanger_plus phaser; do
    name=$(sed -n 's|^// PTFX_NAME: *||p' "$HERE/$src.c")
    file=$(echo "$name" | tr -d '+' | tr ' ' '_')
    python3 "$HERE/ptfx_builder.py" --toolchain "$TC" -o "$OUT/SL_$file.ptfx" "$HERE/$src.c" | grep -E "Code Size|Scratch|Error" | tr '\n' ' '
    echo " -> SL_$file.ptfx"
done
