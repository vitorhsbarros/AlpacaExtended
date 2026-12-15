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
// The same engine also models a 909-style kit (analog kick/snare/toms/rim/clap, synthesized
// hats, crash and ride: C BD, C# Rim, D SD, D# Clap, E Ride, F/G/A toms, F#/A# hats, B Crash)
// and a 606-style kit (C BD, D SD, F LT, A HT, F#/A# hats, B Cymbal).
static constexpr int kKit9SynthTypeId = 17;
static constexpr int kKit6SynthTypeId = 18;
static constexpr InstrumentTypeId kKit9Synth = static_cast<InstrumentTypeId>(kKit9SynthTypeId);
static constexpr InstrumentTypeId kKit6Synth = static_cast<InstrumentTypeId>(kKit6SynthTypeId);

// Model names in the Tracker: "808", "909" and "606".
std::unique_ptr<InstrumentType> createKit8Synth();
std::unique_ptr<InstrumentType> createKit9Synth();
std::unique_ptr<InstrumentType> createKit6Synth();

// Factory presets (values not listed keep that model's defaults).
std::span<const EnginePreset> kit8Presets();
std::span<const EnginePreset> kit9Presets();
std::span<const EnginePreset> kit6Presets();
} // namespace polysynth
