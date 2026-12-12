#!/bin/sh
# Host test for the master send delay (Snake Leg additions). Run from anywhere.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CORE="$HERE/../../core"
W=/tmp/sendDelayTest
rm -rf $W && mkdir -p $W/utility
cp "$CORE/libs/Audio/effect_shortDelay.cpp" "$CORE/libs/Audio/effect_shortDelay.h" $W/
cat > $W/AudioStream.h <<'H'
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#define AUDIO_BLOCK_SAMPLES 128
#define AUDIO_CORE_RAM
#define AUDIO_CORE_FLASH
struct audio_block_t { int16_t data[AUDIO_BLOCK_SAMPLES]; };
inline void AudioNoInterrupts() {}
inline void AudioInterrupts() {}
class AudioStream { public:
  AudioStream(int, audio_block_t**) {}
  virtual ~AudioStream() {}
  virtual void update() = 0;
  audio_block_t* receiveReadOnly(int) { return nullptr; }
  audio_block_t* allocate() { return nullptr; }
  void transmit(audio_block_t*, int) {}
  void release(audio_block_t*) {}
};
H
printf '#pragma once\n' > $W/Audio.h
printf '#pragma once\n' > $W/utility/dspinst.h
printf '#pragma once\nstruct Seq { float getCurrentTempo(){ return 120.0f; } };\nextern Seq sequencer;\n' > $W/mtSequencer.h
g++ -std=c++17 -O2 -Wall -I$W "$HERE/test_sendDelay.cpp" $W/effect_shortDelay.cpp -o $W/test
$W/test "$@"
