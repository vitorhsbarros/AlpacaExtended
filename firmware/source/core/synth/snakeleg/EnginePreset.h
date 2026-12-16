#pragma once
// Snake Leg: factory preset tables for the open-source synth engines.
#include <span>

namespace polysynth
{
struct EnginePresetValue
{
    int paramId;
    float value;
};
struct EnginePreset
{
    const char* name;
    const EnginePresetValue* values;
    int count; // values not listed keep their defaults
};
} // namespace polysynth
