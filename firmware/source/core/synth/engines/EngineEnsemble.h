#pragma once
// Snake Leg: string-machine ensemble (three modulated delay taps) and phaser, run once per
// instrument on the mixdown (InstrumentVoice::renderPostProcessAudio). Used by STRG.
#include "PolySynth/config.h"
#include <array>

namespace polysynth::engines
{
constexpr std::array<const char*, 4> kEnsembleNames = { "Off", "Classic", "Wide", "Deep" };
constexpr std::array<const char*, 3> kPhaserNames = { "Off", "4-Stage", "8-Stage" };

struct EnsembleSettings
{
    int mode = 1;          // kEnsembleNames
    float depth = 1.f;     // 0..2, 1 = the mode's own depth
    float speed = 1.f;     // 0.25..2, 1 = the mode's own rates
    float mix = 0.7f;      // 0..1
    float tone = 0.45f;     // 0..1, wet low-pass (dark .. open)
    int phaser = 0;        // kPhaserNames
    float phRate = 0.25f;  // Hz
    float phDepth = 0.7f;  // 0..1
    float phFeedback = 0.4f; // 0..0.9
    float phMix = 0.6f;    // 0..1
};

// owner: any pointer that is the same for every voice of one instrument (its Patch).
// The input may be mono (L == R) or stereo; the ensemble is fed with (L + R) / 2.
void ensembleProcess(const void* owner, const EnsembleSettings& s, AudioBufferStereoRef buf);

// Seconds of audio this instrument has played through ensembleProcess (runs even with both
// effects off). Voices use it to start their oscillators in phase with one free-running
// clock, so octaves lock together like a divide-down organ.
double ensembleClock(const void* owner);
} // namespace polysynth::engines
