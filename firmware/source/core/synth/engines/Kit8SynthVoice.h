#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: KIT8, an analog-style drum kit engine. Original DSP modelled on the classic
// early-80s analog drum machine circuits (resonator kick/toms, noise snare, six-square metal
// voice for hats and cymbal). The whole kit lives on one instrument: the note's pitch class
// picks the drum (C kick, C# rim, D snare, D# clap, E cowbell, F low tom, F# closed hat,
// G mid tom, G# maracas, A high tom, A# open hat, B cymbal), in any octave.
static constexpr int kKit8SynthTypeId = 16;
static constexpr InstrumentTypeId kKit8Synth = static_cast<InstrumentTypeId>(kKit8SynthTypeId);

std::unique_ptr<InstrumentType> createKit8Synth();

// KIT8 factory presets (values not listed keep their defaults).
std::span<const EnginePreset> kit8Presets();
} // namespace polysynth
