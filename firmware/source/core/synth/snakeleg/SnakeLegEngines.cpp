#include "config.h"
#ifdef FEATURE_SYNTH

#include "SnakeLegEngines.h"
#include "PolySynth/sdk/InstrumentTypeRegistry.h"
#include "Fm6SynthVoice.h"
#include "Kit8SynthVoice.h"
#include "LayrSynthVoice.h"
#include "MonoSynthVoice.h"
#include "Pd8SynthVoice.h"
#include "ScanSynthVoice.h"
#include "StrgSynthVoice.h"
#include "SwarmSynthVoice.h"

namespace polysynth
{
// Overrides the weak hook in synth/source/synths/registry.cpp. The ids are the ones
// Snake Leg projects were saved with on CE 1.0, so old projects keep their engines.
// A .psyn that asks for one of these ids gets a dynamic id instead (PsynLoader).
void registerCustomEngines()
{
    struct Entry
    {
        int id;
        const char* code;
        const char* display;
        std::uint8_t maxVoices;
        std::unique_ptr<InstrumentType> (*create)();
    };
    static const Entry kEngines[] = {
        { kSwarmSynthTypeId, "SWRM", "Swarm", 8, &createSwarmSynth },
        { kFm6SynthTypeId, "FM6", "6-Op FM", 8, &createFm6Synth },
        { kScanSynthTypeId, "SCAN", "Wave Scan", 8, &createScanSynth },
        { kPd8SynthTypeId, "PD8", "Phase Dist 8", 8, &createPd8Synth },
        { kStrgSynthTypeId, "STRG", "String Machine", 8, &createStrgSynth },
        { kLayrSynthTypeId, "LAYR", "Layered Partials", 8, &createLayrSynth },
        { kMonoSynthTypeId, "MONO", "Mono Synth", 8, &createMonoSynth },
        { kKit8SynthTypeId, "808", "808 Kit", 8, &createKit8Synth },
        { kKit9SynthTypeId, "909", "909 Kit", 8, &createKit9Synth },
        { kKit6SynthTypeId, "606", "606 Kit", 8, &createKit6Synth },
    };
    for (const auto& e : kEngines)
    {
        SynthEngineDescriptor desc{};
        desc.typeId = e.id;
        desc.codeName = e.code;
        desc.displayName = e.display;
        desc.patchFolder = e.code;
        desc.defaultVoices = 1;
        desc.maxVoices = e.maxVoices;
        desc.createInstrumentType = e.create;
        registerSynthEngine(desc);
    }
}
} // namespace polysynth

namespace snakeleg
{
std::span<const polysynth::EnginePreset> factoryPresets(int typeId)
{
    using namespace polysynth;
    switch (typeId)
    {
        case kSwarmSynthTypeId: return swarmPresets();
        case kFm6SynthTypeId: return fm6Presets();
        case kScanSynthTypeId: return scanPresets();
        case kPd8SynthTypeId: return pd8Presets();
        case kStrgSynthTypeId: return strgPresets();
        case kLayrSynthTypeId: return layrPresets();
        case kMonoSynthTypeId: return monoPresets();
        case kKit8SynthTypeId: return kit8Presets();
        case kKit9SynthTypeId: return kit9Presets();
        case kKit6SynthTypeId: return kit6Presets();
        default: return {};
    }
}
} // namespace snakeleg

#endif
