#ifndef SOURCE_MASTEREQSTATE_H_
#define SOURCE_MASTEREQSTATE_H_

// Alpaca master EQ settings: what the EQ screen edits and what gets saved with a project.

#include "busComp.h"
#include "masterEqDsp.h"
#include "masterStereo.h"

// Snake Leg: the extra Master Delay controls (page 2). Mix is Tracker CE's own delayVolume.
struct DelayExtSettings
{
    uint16_t lowCutHz = 20; // 20 = off
    uint8_t satMode = 0;    // 0 off, 1 analog, 2 tape
    uint8_t drive = 40;     // %
    uint8_t wow = 25;       // %, Tape only
};

struct strMasterEqSettings
{
    masterEq::BandSettings band[masterEq::kBands];
    float outputDb = 0.0f;
    bool bypass = false;
    masterEq::DriveSettings drive; // EQ-linked saturation, off by default
    masterEq::BusCompSettings busComp; // after the EQ and Drive, off by default
    masterEq::StereoSettings stereo;   // Stereo & Filter, last before the limiter; neutral
    uint8_t spectrum = 0;              // EQ analyzer: 0 off, 1 pre, 2 post
    DelayExtSettings delayExt;         // Master Delay page 2
};

extern strMasterEqSettings masterEqSettings;

// The starting point for band idx: a sensible shape and frequency for its position, switched off.
masterEq::BandSettings masterEqDefaultBand(int idx);
// Every band back to its default (off), output 0 dB, not bypassed, Drive and Bus Comp off at
// their defaults.
void masterEqResetAll();
// Sends the settings to the audio engine.
void masterEqApplyBand(int idx);
void masterEqApplyDrive();
// Sends the Bus Comp settings and updates who listens to the sidechain source.
void masterEqApplyBusComp();
void masterEqApplyStereo();
void masterEqApplySpectrum(); // the analyzer tap (only fed while the EQ screen shows it)
void masterEqApplyAll();
void masterEqApplyDelayExt();

#endif /* SOURCE_MASTEREQSTATE_H_ */
