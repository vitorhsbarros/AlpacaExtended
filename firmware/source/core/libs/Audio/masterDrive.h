#ifndef LIBS_AUDIO_MASTERDRIVE_H_
#define LIBS_AUDIO_MASTERDRIVE_H_

// Alpaca master Drive: EQ-linked saturation for the master EQ (masterEqDsp.h).
//
// The input is only what the EQ's boosting bands add, so cuts stay clean and a flat EQ adds no
// colour. Only the saturator's harmonics (shaped minus straight) are added back, so the clean
// signal is never delayed. Every mode runs the same chain:
//
//   pre-voicing (1x) -> drive gain -> shaper + its dynamic element (2x oversampled)
//   -> DC blocker, post-voicing, tone tilt (1x) -> mix
//
// plus, for Tape only, a linear head-bump path on the boost itself (1x, so no comb filtering).
// No dependency on the audio framework, so it runs in host tests.

#include <stdint.h>

namespace masterEq
{

enum class DriveMode : uint8_t
{
    kOpAmp,
    kDiscreteClean,
    kDiscreteGrit,
    kTubeWarm,
    kTubePush,
    kTape,
    kTransformer,
    kDiode,
    kCount
};
constexpr int kDriveModes = (int)DriveMode::kCount;

// The four values each mode keeps for itself, all 0..1. a and b mean something different in
// each mode (see driveParamName / driveFormatParam).
struct DriveModeParams
{
    float depth; // soft to hard knee
    float asym;  // bias: more even harmonics
    float a;     // mode control A
    float b;     // mode control B
};

DriveModeParams driveDefaultParams(DriveMode mode);

struct DriveSettings
{
    bool enabled = false;
    DriveMode mode = DriveMode::kTubeWarm;
    float driveDb = 12.0f; // 0..24: gain into the shaper (shared by all modes)
    float toneDb = 0.0f;   // -6..+6: tilt of the harmonics around 1 kHz (shared)
    float mix = 0.7f;      // 0..1: how much of the harmonics is added (shared)
    bool wholeMix = false; // false: only what the EQ boosts (EQ-linked); true: the whole mix
    bool eco = true;       // true: no oversampling (less CPU, a little aliasing up top); new Drives start here
    DriveModeParams params[kDriveModes];

    DriveSettings();
    DriveModeParams& current() { return params[(int)mode]; }
    const DriveModeParams& current() const { return params[(int)mode]; }
};

constexpr float kMaxDriveDb = 24.0f;
constexpr float kMaxToneDb = 6.0f;

// Mode controls A and B as the user sees them.
const char* driveModeName(DriveMode mode);      // "TUBE WARM"
const char* driveModeShort(DriveMode mode);     // "Tube Warm"
const char* driveModeFamily(DriveMode mode);    // "TUBE"
const char* driveModeNote(DriveMode mode);      // one line of description
const char* driveParamName(DriveMode mode, int which); // which 0 = A, 1 = B: "SAG"
// Value text for A or B, e.g. "35 %", "80 ms", "15 ips".
void driveFormatParam(DriveMode mode, int which, float v, char* out, int len);
// Steps of A or B for one +1 press: 0.01 for continuous values, 0.5 for three-way choices.
float driveParamStep(DriveMode mode, int which);

// Value mappings, shared by the DSP and the screen.
float driveRailDb(float a);     // Op-Amp rail: -12..0 dB
float driveBloomMs(float b);    // Tube bloom: 10..500 ms
float driveIronHz(float a);     // Transformer corner: 40..400 Hz
int driveChoice3(float a);      // three-way choice: 0, 1 or 2

// One channel of the shaper and its dynamic element. Input is the boost already multiplied by
// the drive gain; output has slope 1 around zero. Used at the 2x rate by the engine, and by the
// screen (driveSimulate) to draw the curve and measure harmonics.
class DriveShaper
{
  public:
    void setup(DriveMode mode, const DriveModeParams& p, float sampleRate);
    void reset();
    // Tube modes: the sag envelope (0..~1) for the next samples.
    void setSag(float env);
    float run(float x);

  private:
    void updateBias(float bias);

    DriveMode mode = DriveMode::kTubeWarm;
    float k = 1.0f;          // curve steepness
    float bias = 0.0f;       // set bias
    float biasNow = 0.0f;    // bias including sag
    float cb = 0.0f;         // curve at the bias
    float inv = 1.0f;        // 1 / slope at the bias
    float kIn = 1.0f;        // tanh modes: input scale (k, times the sag squeeze for tubes)
    float kBias = 0.0f;      // tanh modes: k * biasNow
    float outScale = 1.0f;   // tanh modes: inv / kIn, so run() needs no divide
    float sag = 0.0f;        // tube sag amount
    float sagScale = 1.0f;   // tube: 1 / headroom left by the sag
    float blend = 0.0f;      // discrete: soft/hard blend
    float cross = 0.0f;      // discrete: crossover amount (class AB)
    float tP = 1.0f, tN = 1.0f; // clip thresholds (op-amp rails, diode)
    float wP = 0.1f, wN = 0.1f; // knee half-widths
    float fold = 0.0f;       // diode fold-back
    float slewStep = 0.0f;   // op-amp: max change per sample (0 = off)
    float hyst = 0.0f;       // tape hysteresis width
    float prevX = 0.0f;
    float prevY = 0.0f;
};

// Runs the shaper over n samples (no oversampling, no filters): for the screen.
void driveSimulate(DriveMode mode, const DriveModeParams& p, float driveGain, const float* in, float* out,
                   int n);

// Second-order filter (direct form II transposed) used by the Drive's voicing stages.
struct DriveFilter
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1[2] = {}, z2[2] = {};
    bool flat = true;

    void setFlat() { b0 = 1.0f; b1 = b2 = a1 = a2 = 0.0f; flat = true; }
    void lowShelf(float fs, float f, float gainDb);
    void highShelf(float fs, float f, float gainDb);
    void bell(float fs, float f, float gainDb, float q);
    void lowPass(float fs, float f);
    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0.0f; }
    inline float run(int ch, float x)
    {
        const float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return y;
    }
};

// Half-band 2x up- and down-sampler for one channel, in polyphase form: per input sample one
// 16-tap filter going up, one going down, plus a delayed centre tap each way.
class Oversampler2x
{
  public:
    static constexpr int kTaps = 31; // the half-band prototype
    static constexpr int kHalf = 16; // its taps at even offsets from the start
    static void design(float taps[kTaps]);

    void reset();
    // Up-samples x, runs shape() on both 2x samples (time order), down-samples the result.
    template<typename F> inline float run(const float* taps, float x, F&& shape)
    {
        xh[xp] = xh[xp + kHalf] = x;
        xp = xp + 1 == kHalf ? 0 : xp + 1;
        const float* xs = xh + xp; // oldest .. newest
        float uA = 0.0f;
        for (int i = 0; i < kHalf; i++)
            uA += taps[2 * (kHalf - 1 - i)] * xs[i];
        uA *= 2.0f;
        const float uB = 2.0f * taps[kTaps / 2] * xs[kHalf - 1 - 7];

        const float rA = shape(uA);
        const float rB = shape(uB);

        rbh[rp] = rbh[rp + kHalf] = rB;
        rah[rp] = rah[rp + kHalf] = rA;
        rp = rp + 1 == kHalf ? 0 : rp + 1;
        const float* rbs = rbh + rp;
        float y = 0.0f;
        for (int i = 0; i < kHalf; i++)
            y += taps[2 * (kHalf - 1 - i)] * rbs[i];
        y += taps[kTaps / 2] * rah[rp + kHalf - 1 - 7];
        return y;
    }

  private:
    float xh[2 * kHalf] = {};
    float rah[2 * kHalf] = {};
    float rbh[2 * kHalf] = {};
    int xp = 0, rp = 0;
};

// The whole Drive for a stereo pair, on the audio thread.
class DriveEngine
{
  public:
    void init(float sampleRate);
    // Picks up new settings; a mode change fades the harmonics out and back in.
    void set(const DriveSettings& s);
    // True while there is anything to add (on, or fading out).
    bool active() const { return amount > 0.0f || amountTarget() > 0.0f || pendingMode; }
    // The scope being heard now (a change waits for the fade-out, like a mode change).
    bool wholeMix() const { return settings.wholeMix; }
    // Adds the harmonics of boostL/R to outL/R (n <= 128).
    void process(const float* boostL, const float* boostR, float* outL, float* outR, int n);
    // How hard the music hits the curve: peak of the boost times the drive gain, smoothed.
    float level() const { return levelNow; }

  private:
    float amountTarget() const { return settings.enabled && !pendingMode ? settings.mix : 0.0f; }
    void applyMode();

    float fs = 44100.0f;
    float glide = 0.1f;
    DriveSettings settings;
    DriveSettings pending;
    bool pendingMode = false;
    bool designed = false;
    DriveMode modeNow = DriveMode::kTubeWarm;
    DriveModeParams paramsNow = {};
    float amount = 0.0f;
    float gain = 1.0f;
    float taps[Oversampler2x::kTaps];
    Oversampler2x os[2];
    DriveShaper shaper[2];
    DriveFilter pre, post1, post2, voice, tone;
    float toneGain = 1.0f;
    float toneDesigned = 1000.0f;
    float dcX[2] = {}, dcY[2] = {};
    float dcCoef = 0.999f;
    float sagEnv[2] = {};
    float sagAttack = 0.0f, sagRelease = 0.0f;
    float sagAmount = 0.0f;
    bool voiceOn = false;
    volatile float levelNow = 0.0f;
};

} // namespace masterEq

#endif /* LIBS_AUDIO_MASTERDRIVE_H_ */
