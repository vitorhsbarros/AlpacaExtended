#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: PD8, a phase distortion engine (original design in the mid-80s phase distortion style).
static constexpr int kPd8SynthTypeId = 12;
static constexpr InstrumentTypeId kPd8Synth = static_cast<InstrumentTypeId>(kPd8SynthTypeId);

std::unique_ptr<InstrumentType> createPd8Synth();

// PD8 factory presets (values not listed keep their defaults).
std::span<const EnginePreset> pd8Presets();
} // namespace polysynth
