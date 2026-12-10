#ifndef LIBS_AUDIO_EFFECT_MASTEREQ_H_
#define LIBS_AUDIO_EFFECT_MASTEREQ_H_

#include "AudioStream.h"
#include "busComp.h"
#include "masterEqDsp.h"
#include "masterStereo.h"

// Alpaca master EQ as an audio stream object: stereo in (0 = left, 1 = right), stereo out.
// Sits between the master mix and the limiter. Runs the EQ (with its Drive), the Bus Comp, then
// the Stereo & Filter stage.
// Inputs 2 and 3 are the sidechain key (left, right), used by the Bus Comp when keyed. With
// every band off and the Bus Comp off it passes the blocks through untouched.
class AudioEffectMasterEq : public AudioStream
{
  public:
    AudioEffectMasterEq(void)
      : AudioStream(4, inputQueueArray)
    {
        eq.init(AUDIO_SAMPLE_RATE_EXACT);
        comp.init(AUDIO_SAMPLE_RATE_EXACT);
        stereo.init(AUDIO_SAMPLE_RATE_EXACT);
    }

    virtual void update(void);

    masterEq::Processor& processor() { return eq; }
    masterEq::BusCompEngine& busComp() { return comp; }
    masterEq::StereoEngine& stereoStage() { return stereo; }

    // Meters for the screens (UI thread reads; torn reads only affect a meter).
    enum SpectrumTap : uint8_t { kSpectrumOff, kSpectrumPre, kSpectrumPost };
    void setSpectrumTap(uint8_t tap) { spectrumTap = tap; }
    void setCorrelationOn(bool on) { correlationOn = on; }
    static constexpr int kSpectrumLen = 512;
    // Copies the last kSpectrumLen mono samples, oldest first.
    void copySpectrum(int16_t* out) const;
    // Stereo correlation, -1 (out of phase) .. +1 (mono); 0 when silent.
    float correlation() const;
    // True: the Bus Comp listens to inputs 2/3 (the sidechain source) instead of the mix.
    void setKeyExternal(bool external) { keyExternal = external; }
    bool isKeyExternal() const { return keyExternal; }

    static constexpr int kPiece = 32; // samples converted and processed at a time

  private:
    audio_block_t* inputQueueArray[4];
    masterEq::Processor eq;
    masterEq::BusCompEngine comp;
    masterEq::StereoEngine stereo;
    void tap(const audio_block_t* l, const audio_block_t* r, bool spectrum, bool corr);
    volatile uint8_t spectrumTap = kSpectrumOff;
    volatile bool correlationOn = false;
    int16_t specRing[kSpectrumLen] = {};
    volatile uint16_t specPos = 0;
    volatile float corrLR = 0.0f, corrLL = 0.0f, corrRR = 0.0f;
    volatile bool keyExternal = false;
    float left[kPiece];
    float right[kPiece];
    float keyLeft[kPiece];
    float keyRight[kPiece];
};

#endif /* LIBS_AUDIO_EFFECT_MASTEREQ_H_ */
