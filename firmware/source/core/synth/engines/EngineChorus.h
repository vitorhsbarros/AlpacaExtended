#pragma once
// Snake Leg: built-in stereo chorus shared by the open-source synth engines (FM6, SCAN, PD8).
// It runs once per instrument on the mixdown (InstrumentVoice::renderPostProcessAudio).
#include "PolySynth/config.h"
#include <array>

namespace polysynth::engines
{
constexpr std::array<const char*, 4> kChorusNames = { "Off", "Light", "Deep", "Shimmer" };

// owner: any pointer that is the same for every voice of one instrument (its Patch).
// mode: 0 = off (no work), 1..3 = kChorusNames. mix: 0..1.
// The input may be mono (L == R) or stereo; the delay line is fed with (L + R) / 2.
void chorusProcess(const void* owner, int mode, float mix, AudioBufferStereoRef buf);
} // namespace polysynth::engines
