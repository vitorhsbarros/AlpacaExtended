#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: STRG, a string machine engine (original design in the 70s divide-down string machine style).
static constexpr int kStrgSynthTypeId = 13;
static constexpr InstrumentTypeId kStrgSynth = static_cast<InstrumentTypeId>(kStrgSynthTypeId);

std::unique_ptr<InstrumentType> createStrgSynth();

// STRG factory presets (values not listed keep their defaults).
std::span<const EnginePreset> strgPresets();
} // namespace polysynth
