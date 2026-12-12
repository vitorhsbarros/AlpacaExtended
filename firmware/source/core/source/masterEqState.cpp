#include "masterEqState.h"
#include "masterEqStore.h"

#include "mtAudioEngine.h"
#include <cr_section_macros.h>

// UI-side settings live in on-chip RAM (OCRAM): the fast DTCM is kept for the audio path.
__BSS(SRAM_OC) strMasterEqSettings masterEqSettings;

masterEq::BandSettings masterEqDefaultBand(int idx)
{
    using namespace masterEq;
    struct Default
    {
        Shape shape;
        float freq;
        float q;
    };
    static const Default kDefaults[kBands] = {
        { Shape::kLowCut, 30.0f, 0.7071f },    { Shape::kLowShelf, 100.0f, 0.7071f },
        { Shape::kBell, 300.0f, 1.0f },        { Shape::kBell, 1200.0f, 1.0f },
        { Shape::kBell, 4000.0f, 1.0f },       { Shape::kHighShelf, 10000.0f, 0.7071f },
    };
    BandSettings b;
    if (idx < 0 || idx >= kBands)
        return b;
    b.enabled = false;
    b.shape = kDefaults[idx].shape;
    b.slope = Slope::k24dB;
    b.channel = Channel::kStereo;
    b.freq = kDefaults[idx].freq;
    b.gainDb = 0.0f;
    b.q = kDefaults[idx].q;
    return b;
}

void masterEqResetAll()
{
    for (int i = 0; i < masterEq::kBands; i++)
        masterEqSettings.band[i] = masterEqDefaultBand(i);
    masterEqSettings.outputDb = 0.0f;
    masterEqSettings.bypass = false;
    masterEqSettings.drive = masterEq::DriveSettings();
    masterEqSettings.busComp = masterEq::BusCompSettings();
    masterEqSettings.stereo = masterEq::StereoSettings();
    masterEqSettings.spectrum = 0;
    masterEqSettings.delayExt = DelayExtSettings();
    masterEqApplyAll();
}

// Edits from the screens also mark the project as changed, so the workspace autosave keeps them.
void masterEqApplyBand(int idx)
{
    engine.getMasterEq().setBand(idx, masterEqSettings.band[idx]);
    masterEqMarkChanged();
}

void masterEqApplyDrive()
{
    engine.getMasterEq().setDrive(masterEqSettings.drive);
    masterEqMarkChanged();
}

static void applyBusComp()
{
    engine.getBusComp().set(masterEqSettings.busComp);
    engine.refreshSidechainRouting();
}

void masterEqApplyBusComp()
{
    applyBusComp();
    masterEqMarkChanged();
}

void masterEqApplyStereo()
{
    engine.getStereo().set(masterEqSettings.stereo);
    masterEqMarkChanged();
}

void masterEqApplySpectrum()
{
    masterEqMarkChanged();
}

static void applyDelayExt()
{
    const DelayExtSettings& d = masterEqSettings.delayExt;
    AudioEffectShortDelay* delay = engine.getMixerAndFx()->getDelay();
    delay->setLowCutFrequency(d.lowCutHz);
    delay->setSaturation(d.satMode, d.drive / 100.0f);
    delay->setWow(d.wow / 100.0f);
}

void masterEqApplyDelayExt()
{
    applyDelayExt();
    masterEqMarkChanged();
}

void masterEqApplyAll()
{
    masterEq::Processor& p = engine.getMasterEq();
    for (int i = 0; i < masterEq::kBands; i++)
        p.setBand(i, masterEqSettings.band[i]);
    p.setOutputGain(masterEqSettings.outputDb);
    p.setBypass(masterEqSettings.bypass);
    p.setDrive(masterEqSettings.drive);
    applyBusComp();
    engine.getStereo().set(masterEqSettings.stereo);
    applyDelayExt();
}
