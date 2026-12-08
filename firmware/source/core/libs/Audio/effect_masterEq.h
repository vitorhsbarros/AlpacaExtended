#ifndef LIBS_AUDIO_EFFECT_MASTEREQ_H_
#define LIBS_AUDIO_EFFECT_MASTEREQ_H_

#include "AudioStream.h"
#include "masterEqDsp.h"

// Alpaca master EQ as an audio stream object: stereo in (0 = left, 1 = right), stereo out.
// Sits between the master mix and the limiter. With every band off it passes the blocks
// through untouched.
class AudioEffectMasterEq : public AudioStream
{
  public:
    AudioEffectMasterEq(void)
      : AudioStream(2, inputQueueArray)
    {
        eq.init(AUDIO_SAMPLE_RATE_EXACT);
    }

    virtual void update(void);

    masterEq::Processor& processor() { return eq; }

    static constexpr int kPiece = 32; // samples converted and processed at a time

  private:
    audio_block_t* inputQueueArray[2];
    masterEq::Processor eq;
    float left[kPiece];
    float right[kPiece];
};

#endif /* LIBS_AUDIO_EFFECT_MASTEREQ_H_ */
