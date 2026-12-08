#include "effect_masterEq.h"

#include "config.h"
#include <math.h>

namespace
{
constexpr float kToFloat = 1.0f / 32768.0f;

AUDIO_CORE_RAM void toFloat(const audio_block_t* block, float* out)
{
    if (!block)
    {
        for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
            out[i] = 0.0f;
        return;
    }
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
        out[i] = (float)block->data[i] * kToFloat;
}

AUDIO_CORE_RAM void toInt(const float* in, int16_t* out)
{
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
    {
        float v = in[i] * 32768.0f;
        v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
        out[i] = (int16_t)v;
    }
}
} // namespace

AUDIO_CORE_RAM void AudioEffectMasterEq::update(void)
{
    if (eq.isTransparent())
    {
        // Pass through without touching the samples.
        for (int ch = 0; ch < 2; ch++)
        {
            audio_block_t* block = receiveReadOnly(ch);
            if (block)
            {
                transmit(block, ch);
                release(block);
            }
        }
        return;
    }

    audio_block_t* inL = receiveReadOnly(0);
    audio_block_t* inR = receiveReadOnly(1);

    toFloat(inL, left);
    toFloat(inR, right);
    if (inL)
        release(inL);
    if (inR)
        release(inR);

    // Keep processing through silence so filters ring out naturally.
    eq.process(left, right, AUDIO_BLOCK_SAMPLES);

    audio_block_t* outL = allocate();
    if (!outL)
        return;
    audio_block_t* outR = allocate();
    if (!outR)
    {
        release(outL);
        return;
    }
    toInt(left, outL->data);
    toInt(right, outR->data);
    transmit(outL, 0);
    transmit(outR, 1);
    release(outL);
    release(outR);
}
