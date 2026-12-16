#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: LAYR, a layered partial engine (original design in the late-80s "synth partial + short attack" style).
static constexpr int kLayrSynthTypeId = 14;
static constexpr InstrumentTypeId kLayrSynth = static_cast<InstrumentTypeId>(kLayrSynthTypeId);

std::unique_ptr<InstrumentType> createLayrSynth();

// LAYR factory presets (values not listed keep their defaults).
std::span<const EnginePreset> layrPresets();
} // namespace polysynth
