#!/bin/sh
# Host check for the SWRM and FM6 engines: renders every factory preset to a WAV file and prints the
# per-voice render cost on this machine. Needs a Tracker CE v1.0.0 checkout (for the PolySynth
# SDK headers). Usage: run.sh /path/to/tracker-ce [output dir]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
TCE=${1:?path to tracker-ce v1.0.0}
OUT=${2:-/tmp/engine_wav}
CORE="$HERE/../../core"
STUB=/tmp/swarmSynthStub
mkdir -p "$STUB" "$OUT"
printf '#pragma once\n#define FEATURE_SYNTH 1\n#define WAVE 1\n#define PRODUCT WAVE\n' > "$STUB/config.h"
g++ -std=c++20 -O2 -I"$STUB" -I"$CORE/synth/engines" -I"$TCE/synth/include" -I"$TCE/util/include" \
    -I"$TCE/util/3rdparty" -I"$TCE/util/3rdparty/fmt/include" -DFMT_HEADER_ONLY -include "$STUB/config.h" \
    "$HERE/render_presets.cpp" "$CORE/synth/engines/SwarmSynthVoice.cpp" "$CORE/synth/engines/Fm6SynthVoice.cpp" "$CORE/synth/engines/EngineChorus.cpp" "$CORE/synth/engines/ScanSynthVoice.cpp" "$CORE/synth/engines/Pd8SynthVoice.cpp" -o /tmp/engines_render
/tmp/engines_render "$OUT"
# STRG (string machine): its own render, with the ensemble/phaser cost per instrument.
g++ -std=c++20 -O2 -I"$STUB" -I"$CORE/synth/engines" -I"$TCE/synth/include" -I"$TCE/util/include" \
    -I"$TCE/util/3rdparty" -I"$TCE/util/3rdparty/fmt/include" -DFMT_HEADER_ONLY -include "$STUB/config.h" \
    "$HERE/render_strg.cpp" "$CORE/synth/engines/StrgSynthVoice.cpp" "$CORE/synth/engines/EngineEnsemble.cpp" -o /tmp/strg_render
/tmp/strg_render "$OUT"
# LAYR (layered partials): presets, Crystal Halo and pizz demos, cost per voice.
g++ -std=c++20 -O2 -I"$STUB" -I"$CORE/synth/engines" -I"$TCE/synth/include" -I"$TCE/util/include" \
    -I"$TCE/util/3rdparty" -I"$TCE/util/3rdparty/fmt/include" -DFMT_HEADER_ONLY -include "$STUB/config.h" \
    "$HERE/render_layr.cpp" "$CORE/synth/engines/LayrSynthVoice.cpp" "$CORE/synth/engines/EngineChorus.cpp" -o /tmp/layr_render
/tmp/layr_render "$OUT"
# MONO (single-oscillator monosynth): presets, a five-part groove, cost per voice.
g++ -std=c++20 -O2 -I"$STUB" -I"$CORE/synth/engines" -I"$TCE/synth/include" -I"$TCE/util/include" \
    -I"$TCE/util/3rdparty" -I"$TCE/util/3rdparty/fmt/include" -DFMT_HEADER_ONLY -include "$STUB/config.h" \
    "$HERE/render_mono.cpp" "$CORE/synth/engines/MonoSynthVoice.cpp" -o /tmp/mono_render
/tmp/mono_render "$OUT"
# KIT8 (analog-style drum kit): drum tour, grooves, every preset, cost per sounding voice.
g++ -std=c++20 -O2 -include cstring -I"$STUB" -I"$CORE/synth/engines" -I"$TCE/synth/include" -I"$TCE/util/include" \
    -I"$TCE/util/3rdparty" -I"$TCE/util/3rdparty/fmt/include" -DFMT_HEADER_ONLY -include "$STUB/config.h" \
    "$HERE/render_kit8.cpp" "$CORE/synth/engines/Kit8SynthVoice.cpp" -o /tmp/kit8_render
/tmp/kit8_render "$OUT"
