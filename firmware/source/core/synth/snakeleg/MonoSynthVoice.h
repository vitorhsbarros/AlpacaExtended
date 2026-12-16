#pragma once
#include "EnginePreset.h"
#include "PolySynth/config.h"
#include "PolySynth/sdk/InstrumentType.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: MONO, a single-oscillator monosynth engine (original design in the early-80s
// one-VCO bass/lead style: saw + pulse + sub + noise, 24 dB ladder, one envelope, arp).
static constexpr int kMonoSynthTypeId = 15;
static constexpr InstrumentTypeId kMonoSynth = static_cast<InstrumentTypeId>(kMonoSynthTypeId);

std::unique_ptr<InstrumentType> createMonoSynth();

// MONO factory presets (values not listed keep their defaults).
std::span<const EnginePreset> monoPresets();
} // namespace polysynth
