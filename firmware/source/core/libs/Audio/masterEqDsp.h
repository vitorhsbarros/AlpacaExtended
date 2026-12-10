#ifndef LIBS_AUDIO_MASTEREQDSP_H_
#define LIBS_AUDIO_MASTEREQDSP_H_

// Alpaca master EQ: the signal processing, with no dependency on the audio framework so it can be
// tested on a host computer (see firmware/source/tests/masterEq).
//
// Six bands, each a bell, shelf, cut or notch, working on stereo, left, right, mid or side.
// The UI thread writes target settings with setBand()/setOutputGain()/setBypass(); the audio
// thread calls process() once per block. Frequency, gain and Q glide towards their targets so
// changes don't click, and a change of shape, slope or channel crossfades the band out and back in.

#include <stdint.h>

#include "masterDrive.h"

namespace masterEq
{

constexpr int kBands = 6;
constexpr int kMaxSections = 4; // 48 dB/oct cuts are four biquads

constexpr float kMinFreq = 20.0f;
constexpr float kMaxFreq = 20000.0f;
constexpr float kMinGainDb = -24.0f;
constexpr float kMaxGainDb = 24.0f;
constexpr float kMinQ = 0.1f;
constexpr float kMaxQ = 18.0f;
constexpr float kMinOutputDb = -12.0f;
constexpr float kMaxOutputDb = 12.0f;

enum class Shape : uint8_t
{
    kBell,
    kLowShelf,
    kHighShelf,
    kLowCut,
    kHighCut,
    kNotch,
    kCount
};

enum class Slope : uint8_t
{
    k12dB,
    k24dB,
    k48dB,
    kCount
};

enum class Channel : uint8_t
{
    kStereo,
    kLeft,
    kRight,
    kMid,
    kSide,
    kCount
};

struct BandSettings
{
    bool enabled = false;
    Shape shape = Shape::kBell;
    Slope slope = Slope::k24dB;
    Channel channel = Channel::kStereo;
    float freq = 1000.0f;
    float gainDb = 0.0f;
    float q = 0.707f;

    // Dynamic band (bell and shelves only): the gain moves by up to rangeDb while the level in
    // the band's own region is above thresholdDb.
    bool dynamic = false;
    float thresholdDb = -20.0f;
    float rangeDb = -6.0f;
    float attackMs = 10.0f;
    float releaseMs = 120.0f;
};

constexpr float kMinThresholdDb = -60.0f;
constexpr float kMaxThresholdDb = 0.0f;
constexpr float kMinRangeDb = -24.0f;
constexpr float kMaxRangeDb = 24.0f;
constexpr float kMinAttackMs = 0.5f;
constexpr float kMaxAttackMs = 200.0f;
constexpr float kMinReleaseMs = 10.0f;
constexpr float kMaxReleaseMs = 2000.0f;

// True when a band shape can be dynamic.
bool canBeDynamic(Shape s);

struct Biquad
{
    // Normalised so a0 == 1. Direct form II transposed.
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
};

// Coefficient design. Exposed for tests and for drawing the curve on screen.
// Returns the number of biquad sections written to out (0 means "no filtering").
int designBand(const BandSettings& band, float sampleRate, Biquad out[kMaxSections]);
// Magnitude in dB of designed sections at a frequency.
float sectionsResponseDb(const Biquad* sections, int count, float sampleRate, float freq);
// Magnitude in dB of a band's response at a frequency (curve display, tests).
float bandResponseDb(const BandSettings& band, float sampleRate, float freq);

float clampFreq(float f);
float clampGain(float g);
float clampQ(float q);

class Processor
{
  public:
    void init(float sampleRate);

    // --- UI thread ---
    void setBand(int idx, const BandSettings& settings);
    const BandSettings& getBand(int idx) const { return target[idx]; }
    void setOutputGain(float db);
    float getOutputGain() const { return outputDbTarget; }
    void setBypass(bool bypass);
    bool isBypassed() const { return bypassTarget; }
    void setDrive(const DriveSettings& settings);
    const DriveSettings& getDrive() const { return driveTarget; }
    // How hard the music hits the Drive's curve right now (boost peak times drive gain).
    float getDriveLevel() const { return drive.level(); }
    // True when nothing would change the sound, so the caller may skip process().
    bool isTransparent() const;
    // How far a dynamic band's gain has moved right now, in dB (for the screen's meter).
    float getDynamicOffsetDb(int idx) const { return state[idx].dynOffset; }

    // --- audio thread ---
    // In-place processing of n samples of left and right, nominal range +-1.0.
    void process(float* left, float* right, int n);

  private:
    struct BandState
    {
        BandSettings active;  // settings currently being heard (structural part)
        float freq, gainDb, q; // smoothed values
        float wet = 0.0f;      // crossfade 0..1
        int sections = 0;
        Biquad coef[kMaxSections];
        float z1[2][kMaxSections], z2[2][kMaxSections];
        bool needsDesign = true;
        bool waiting = false; // a shape/slope/channel change is waiting for the fade-out

        // Dynamic band
        Biquad det;            // detector filter for the band's region
        float detZ1[2], detZ2[2];
        float env = 0.0f;      // detected level, linear
        float dynOffset = 0.0f; // current gain movement in dB
        float detFreq = 0.0f, detQ = 0.0f;
        Shape detShape = Shape::kBell;
        float attMs = -1.0f, relMs = -1.0f; // the times att/rel were computed for
        float att = 0.0f, rel = 0.0f;
        uint8_t dynTick = 0; // redesigns from the detector: at most every 4th chunk
    };

    void processChunk(float* left, float* right, int n);
    void updateBand(int idx, int n);
    void runBand(BandState& b, float* left, float* right, int n, float wetStart, float wetEnd);
    static void runSections(BandState& b, int ch, float* x, int n, float wetStart, float wetEnd);
    void resetState(BandState& b);
    void runDynamics(BandState& b, const float* left, const float* right, int n);

    float fs = 44100.0f;
    float glide = 0.0f;     // per-block smoothing factor for freq/gain/q
    float fadeStep = 0.0f;  // per-sample change of wet during a crossfade
    BandSettings target[kBands];
    volatile uint32_t targetVersion[kBands] = {};
    uint32_t seenVersion[kBands] = {};
    BandState state[kBands];
    float outputDbTarget = 0.0f;
    float outputGain = 1.0f; // linear, smoothed
    bool bypassTarget = false;
    float mix = 1.0f; // 1 = EQ heard, 0 = bypassed; smoothed

    // Drive
    DriveSettings driveTarget;
    volatile uint32_t driveVersion = 0;
    uint32_t driveSeen = 0;
    DriveEngine drive;

    // Scratch buffers, kept here rather than on the stack of the audio interrupt.
    static constexpr int kChunk = 32; // inner chunk: keeps the scratch buffers small (fast RAM is tight)
    float dryBufL[kChunk], dryBufR[kChunk];
    float scratchA[kChunk], scratchB[kChunk];
    float preL[kChunk], preR[kChunk];   // a band's input, to measure its boost
    float boostL[kChunk], boostR[kChunk]; // what the boosting bands added (Drive's input)
};

} // namespace masterEq

#endif /* LIBS_AUDIO_MASTEREQDSP_H_ */
