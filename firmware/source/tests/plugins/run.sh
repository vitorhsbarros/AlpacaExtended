#!/bin/sh
# Host check of the Snake Leg Sample Editor effects: renders each one to WAV.
# usage: run.sh [outdir]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
P="$HERE/../../plugins"
OUT=${1:-/tmp/ptfx_out}
mkdir -p "$OUT" /tmp/ptfx_host
render() { # plugin.c name params...
    src=$1; name=$2; shift 2
    n=$(grep -c 'PTFX_PARAM_' "$P/$src")
    gcc -std=c11 -O2 -Wall -Wdouble-promotion -Wno-unused-function -DNPARAMS=$n -I"$P" "$HERE/host.c" "$P/$src" -lm -o /tmp/ptfx_host/$name
    /tmp/ptfx_host/$name "$OUT/$name.wav" "$@"
}
render delay_plus.c delay_default
render delay_plus.c delay_sync_tape - 1 7 60 40 300 6000 2 60 40 1
render delay_plus.c delay_analog_hot - 0 - 90 50 - - 1 100 0 0
render saturator.c sat_tape
render saturator.c sat_analog_hot 0 90 -30 0 0 0
render lofi.c lofi_default
render lofi.c lofi_crush 4000 6 60 50 4000 30
render transient.c trans_punch 80 -50
render transient.c trans_soft -80 60
render pitch_shift.c pitch_up12
render pitch_shift.c pitch_harm -5 0 8 70
render granular.c gran_default
render granular.c gran_wide 200 40 0 12 1 50 600 100
render reverse_swell.c swell_default
render reverse_swell.c swell_long 4 90 30 90 100 90 60
render chorus_plus.c chorus_default
render chorus_plus.c chorus_ensemble_sync 1 - 6 60 3
render flanger_plus.c flanger_default
render flanger_plus.c flanger_neg_sync - 5 80 1 -80
render phaser.c phaser_default
render phaser.c phaser_12_sync 4 - 6 90 500 70
