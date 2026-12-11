#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: SCAN, a wavetable scanning engine (original design in the early-80s wavetable style).
static constexpr int kScanSynthTypeId = 11;
static constexpr InstrumentTypeId kScanSynth = static_cast<InstrumentTypeId>(kScanSynthTypeId);

std::unique_ptr<InstrumentType> createScanSynth();

// SCAN factory presets (values not listed keep their defaults).
std::span<const EnginePreset> scanPresets();
} // namespace polysynth
