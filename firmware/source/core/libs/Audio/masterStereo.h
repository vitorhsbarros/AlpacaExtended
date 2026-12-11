#ifndef LIBS_AUDIO_MASTERSTEREO_H_
#define LIBS_AUDIO_MASTERSTEREO_H_

// Alpaca master Stereo & Filter: the last stage before Tracker CE's limiter.
//
//   width (mid/side, 0 = mono .. 2 = twice as wide)
//   bass mono (the side signal high-passed, so everything below the frequency is mono)
//   one-control filter: below the middle a low-pass sweeping down, above it a high-pass
//   sweeping up, with three resonance characters
//
// No dependency on the audio framework, so it runs in host tests. The UI thread calls set(); the
// audio thread calls process().

#include <stdint.h>

namespace masterEq
{

constexpr int kStereoBassMonos = 5;  // off, 60, 100, 150, 250 Hz
constexpr int kStereoCharacters = 3; // Smooth, Res, Peak
constexpr float kStereoWidthMax = 2.0f;

struct StereoSettings
{
    float width = 1.0f;    // 0..2, 1 = as it is
    uint8_t bassMono = 0;  // index, 0 = off
    float filter = 0.0f;   // -1..1: < 0 low-pass, > 0 high-pass, 0 = off
    uint8_t character = 0; // index: Smooth, Res, Peak
};

float stereoBassMonoHz(int idx);         // 0 for off
const char* stereoCharacterName(int idx); // "Smooth"
float stereoFilterHz(float filter);       // cut-off for a filter position (0 for off)
bool stereoIsNeutral(const StereoSettings& s);
StereoSettings stereoClamp(const StereoSettings& s);

class StereoEngine
{
  public:
    void init(float sampleRate);
    void set(const StereoSettings& s); // UI thread
    // True while the stage changes the sound (or is gliding back to neutral).
    bool active() const { return !neutralNow || !stereoIsNeutral(target); }
    void process(float* left, float* right, int n); // audio thread, in place

  private:
    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[2] = { 0, 0 }, z2[2] = { 0, 0 };
        void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0.0f; }
    };
    void design(Biquad& f, float hz, float q, bool highPass);

    float fs = 44100.0f;
    StereoSettings target, cur;
    volatile uint32_t version = 0;
    uint32_t seen = 0;
    bool neutralNow = true;

    float widthNow = 1.0f;   // smoothed
    float monoMix = 0.0f;    // 0..1, fades bass mono in and out
    uint8_t monoIdx = 0;     // frequency in use
    Biquad sideHp;           // channel 0 only
    float filterNow = 0.0f;  // smoothed position
    float filterDesigned = 2.0f;
    uint8_t charDesigned = 255;
    bool filterOn = false;
    Biquad filt;
};

} // namespace masterEq

#endif /* LIBS_AUDIO_MASTERSTEREO_H_ */
