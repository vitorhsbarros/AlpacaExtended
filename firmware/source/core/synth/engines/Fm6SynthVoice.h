#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: FM6, a 6-operator FM engine (original design in the classic FM keyboard style).
static constexpr int kFm6SynthTypeId = 10;
static constexpr InstrumentTypeId kFm6Synth = static_cast<InstrumentTypeId>(kFm6SynthTypeId);

std::unique_ptr<InstrumentType> createFm6Synth();

// FM6 factory presets (values not listed keep their defaults).
std::span<const EnginePreset> fm6Presets();
} // namespace polysynth
