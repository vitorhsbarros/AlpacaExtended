#ifndef LIBS_AUDIO_BUSCOMP_H_
#define LIBS_AUDIO_BUSCOMP_H_

// Alpaca master Bus Comp: a stereo-linked, feed-forward VCA-style bus compressor.
//
// One detector for both channels (the louder side drives both), working in dB at a control
// rate of one point per 4 samples (gain interpolated in between):
//
//   key (internal = post-EQ/Drive mix, or an external key) -> optional sidechain high-pass
//   -> linked peak -> dB -> static curve with a ratio-dependent soft knee
//   -> attack / release smoothing (Auto = fast release riding on a slow one)
//   -> one gain for both channels, make-up on the compressed part, dry/wet mix
//
// No look-ahead, so it adds no latency. No dependency on the audio framework, so it runs in
// host tests. The UI thread calls set(); the audio thread calls process().

#include "masterDrive.h" // Oversampler2x

#include <stdint.h>

namespace masterEq
{

constexpr int kBusCompRatios = 3;   // 2:1, 4:1, 10:1
constexpr int kBusCompAttacks = 6;  // 0.1, 0.3, 1, 3, 10, 30 ms
constexpr int kBusCompReleases = 5; // 0.1, 0.3, 0.6, 1.2 s, Auto
constexpr int kBusCompHpfs = 4;     // off, 60, 90, 150 Hz
constexpr int kBusCompReleaseAuto = kBusCompReleases - 1;

constexpr float kBusCompThresholdMin = -20.0f;
constexpr float kBusCompThresholdMax = 10.0f;
constexpr float kBusCompMakeupMax = 15.0f;

struct BusCompSettings
{
    bool enabled = false;
    float thresholdDb = -10.0f; // dBFS, -20..+10
    uint8_t ratio = 1;          // index: 4:1
    uint8_t attack = 4;         // index: 10 ms
    uint8_t release = kBusCompReleaseAuto;
    float makeupDb = 0.0f;      // 0..+15, on the compressed signal only
    uint8_t hpf = 0;            // index: off
    float mix = 1.0f;           // 0..1, 1 = fully compressed
    float color = 0.0f;         // 0..1: console-style colour after the gain stage (0 = clean)
    bool colorHq = false;       // Color 2x oversampled (adds ~0.2 ms latency) instead of 1x
};

float busCompRatio(int idx);
float busCompKneeDb(int ratioIdx);
float busCompAttackMs(int idx);
float busCompReleaseS(int idx); // < 0 for Auto
float busCompHpfHz(int idx);    // 0 for off
// Gain reduction in dB (>= 0) that the static curve gives for a steady level in dBFS.
float busCompStaticGr(float levelDb, const BusCompSettings& s);
// Clamps every field into its range.
BusCompSettings busCompClamp(const BusCompSettings& s);

class BusCompEngine
{
  public:
    void init(float sampleRate);
    // UI thread.
    void set(const BusCompSettings& s);
    const BusCompSettings& get() const { return target; }
    // True while the compressor changes the sound (on, or fading out).
    bool active() const { return target.enabled || onLevel > 0.0f; }
    // Audio thread. In-place on left/right. keyL/keyR may be null: the detector then listens to
    // left/right themselves.
    void process(float* left, float* right, const float* keyL, const float* keyR, int n);

    // Meters, peak-held since the last call (UI thread; a lost update only affects a meter).
    float takeGrDb();
    float takeInPeak();
    float takeOutPeak();

  private:
    struct Hpf
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[2] = { 0, 0 }, z2[2] = { 0, 0 };
    };
    void applySettings();
    void designHpf(float hz);
    float colorSample(int c, float u);

    float fs = 44100.0f;
    BusCompSettings target;
    BusCompSettings cur;
    volatile uint32_t version = 0;
    uint32_t seen = 0;

    // coefficients (from cur)
    float thr = -10.0f, slope = 0.75f, knee = 6.0f;
    float atkCoef = 0.0f, relCoef = 0.0f;
    float autoFastRel = 0.0f, autoSlowAtk = 0.0f, autoSlowRel = 0.0f;
    bool autoRelease = true;
    bool hpfOn = false;
    Hpf hpf;

    // state
    float grFast = 0.0f, grSlow = 0.0f; // dB
    float gainNow = 1.0f;               // linear gain at the last control point
    float makeupLin = 1.0f;             // smoothed
    float mixNow = 1.0f;                // smoothed
    float onLevel = 0.0f;               // 0..1, fades on/off
    float onStep = 0.0f;                // per-chunk change of onLevel

    // Color: even harmonics that grow with the gain reduction, then a soft output stage.
    float colorNow = 0.0f;              // smoothed amount
    float colorEven = 0.0f;             // per control step
    float colorDrv = 1.0f, colorInvDrv = 1.0f;
    float colorDcX[2] = {}, colorDcY[2] = {};
    float colorDcCoef = 0.999f;
    bool colorHqNow = false;
    float osTaps[Oversampler2x::kTaps];
    Oversampler2x os[2];

    // meters
    float grHold = 0.0f, inHold = 0.0f, outHold = 0.0f;
};

} // namespace masterEq

#endif /* LIBS_AUDIO_BUSCOMP_H_ */
