#pragma once
#include "PolySynth/sdk/InstrumentType.h"
#include "PolySynth/config.h"
#include <memory>
#include <span>

namespace polysynth
{
// Snake Leg: SWRM, a swarm (stacked saw) virtual analog engine.
// Polyend's InstrumentTypeId enum lives in the closed library's header and ends at
// kChiptuneSynth (8), so SWRM uses the next free id.
static constexpr int kSwarmSynthTypeId = 9;
static constexpr InstrumentTypeId kSwarmSynth = static_cast<InstrumentTypeId>(kSwarmSynthTypeId);

std::unique_ptr<InstrumentType> createSwarmSynth();

struct SwarmPresetValue
{
    int paramId;
    float value;
};
struct SwarmPreset
{
    const char* name;
    const SwarmPresetValue* values;
    int count;
};
// SWRM factory presets (values not listed keep their defaults).
std::span<const SwarmPreset> swarmPresets();
} // namespace polysynth
