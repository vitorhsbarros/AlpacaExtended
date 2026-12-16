#pragma once
// Snake Leg: built-in synth engines compiled into the firmware (registered through
// polysynth::registerCustomEngines), and their factory preset tables.
#include "EnginePreset.h"
#include <span>

namespace snakeleg
{
// Factory presets of a built-in Snake Leg engine, empty for any other type id.
std::span<const polysynth::EnginePreset> factoryPresets(int typeId);
}
