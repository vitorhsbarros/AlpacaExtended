#ifndef LIBS_AUDIO_EFFECT_MASTEREQ_H_
#define LIBS_AUDIO_EFFECT_MASTEREQ_H_

#include "AudioStream.h"
#include "busComp.h"
#include "masterEqDsp.h"

// Alpaca master EQ as an audio stream object: stereo in (0 = left, 1 = right), stereo out.
// Sits between the master mix and the limiter. Runs the EQ (with its Drive), then the Bus Comp.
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
    }

    virtual void update(void);

    masterEq::Processor& processor() { return eq; }
    masterEq::BusCompEngine& busComp() { return comp; }
    // True: the Bus Comp listens to inputs 2/3 (the sidechain source) instead of the mix.
    void setKeyExternal(bool external) { keyExternal = external; }
    bool isKeyExternal() const { return keyExternal; }

    static constexpr int kPiece = 32; // samples converted and processed at a time

  private:
    audio_block_t* inputQueueArray[4];
    masterEq::Processor eq;
    masterEq::BusCompEngine comp;
    volatile bool keyExternal = false;
    float left[kPiece];
    float right[kPiece];
    float keyLeft[kPiece];
    float keyRight[kPiece];
};

#endif /* LIBS_AUDIO_EFFECT_MASTEREQ_H_ */
