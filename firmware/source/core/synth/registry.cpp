#include "config.h"
#ifdef FEATURE_SYNTH

#include "PolySynth/sdk/InstrumentTypeRegistry.h"
#include "engines/ChiptuneSynthVoice.h"
#include "engines/SwarmSynthVoice.h"
#include "engines/Fm6SynthVoice.h"
#include "engines/Pd8SynthVoice.h"
#include "engines/StrgSynthVoice.h"
#include "engines/LayrSynthVoice.h"
#include "engines/MonoSynthVoice.h"
#include "engines/Kit8SynthVoice.h"
#include "engines/ScanSynthVoice.h"

namespace polysynth
{
// Factory synth engines (provided by precompiled libPolySynth.a + libPolyDSP.a)
extern std::unique_ptr<InstrumentType> createMidiOut();
extern std::unique_ptr<InstrumentType> createSimpleAnalogSynth();
extern std::unique_ptr<InstrumentType> createFatAnalogSynth();
extern std::unique_ptr<InstrumentType> createVASynth();
extern std::unique_ptr<InstrumentType> createFMSynth();
extern std::unique_ptr<InstrumentType> createDrumSynth();
extern std::unique_ptr<InstrumentType> createShapingSynth();

void InstrumentTypeRegistry::registerInstrumentTypes(
  InstrumentTypeRegistry& registry,
  [[maybe_unused]] const Synth::Allocator& largeBuffersAlloc)
{
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kMidiOut), createMidiOut());
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kSimpleAnalogSynth),
                               createSimpleAnalogSynth());
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kFatAnalogSynth),
                               createFatAnalogSynth());
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kVASynth), createVASynth());
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kFMSynth), createFMSynth());
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kDrumSynth), createDrumSynth());
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kShapingSynth),
                               createShapingSynth());

    // Open-Source Custom Synth Engines
    registry.addInstrumentType(static_cast<int>(InstrumentTypeId::kChiptuneSynth),
                               createChiptuneSynth());
    // Snake Leg: SWRM swarm synth
    registry.addInstrumentType(kSwarmSynthTypeId, createSwarmSynth());
    // Snake Leg: FM6 6-operator FM synth
    registry.addInstrumentType(kFm6SynthTypeId, createFm6Synth());
    // Snake Leg: SCAN wavetable synth and PD8 phase distortion synth
    registry.addInstrumentType(kScanSynthTypeId, createScanSynth());
    registry.addInstrumentType(kPd8SynthTypeId, createPd8Synth());
    // Snake Leg: STRG string machine
    registry.addInstrumentType(kStrgSynthTypeId, createStrgSynth());
    // Snake Leg: LAYR layered partials
    registry.addInstrumentType(kLayrSynthTypeId, createLayrSynth());
    // Snake Leg: MONO single-oscillator monosynth
    registry.addInstrumentType(kMonoSynthTypeId, createMonoSynth());
    // Snake Leg: 808 / 909 / 606 drum kits (one engine, three models)
    registry.addInstrumentType(kKit8SynthTypeId, createKit8Synth());
    registry.addInstrumentType(kKit9SynthTypeId, createKit9Synth());
    registry.addInstrumentType(kKit6SynthTypeId, createKit6Synth());
}

} // namespace polysynth

#endif
