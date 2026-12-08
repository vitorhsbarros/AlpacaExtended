#include "effect_masterEq.h"

#include "config.h"
#include <math.h>

namespace
{
constexpr float kToFloat = 1.0f / 32768.0f;
constexpr int kPiece = AudioEffectMasterEq::kPiece;

AUDIO_CORE_RAM void toFloat(const audio_block_t* block, int start, float* out)
{
    if (!block)
    {
        for (int i = 0; i < kPiece; i++)
            out[i] = 0.0f;
        return;
    }
    for (int i = 0; i < kPiece; i++)
        out[i] = (float)block->data[start + i] * kToFloat;
}

AUDIO_CORE_RAM void toInt(const float* in, int16_t* out)
{
    for (int i = 0; i < kPiece; i++)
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
    audio_block_t* outL = allocate();
    audio_block_t* outR = outL ? allocate() : nullptr;

    // In small pieces, so the float buffers stay small (fast RAM is tight). Keep processing
    // through silence, and even without output blocks, so filters ring out naturally.
    for (int start = 0; start < AUDIO_BLOCK_SAMPLES; start += kPiece)
    {
        toFloat(inL, start, left);
        toFloat(inR, start, right);
        eq.process(left, right, kPiece);
        if (outR)
        {
            toInt(left, outL->data + start);
            toInt(right, outR->data + start);
        }
    }

    if (inL)
        release(inL);
    if (inR)
        release(inR);
    if (outR)
    {
        transmit(outL, 0);
        transmit(outR, 1);
        release(outR);
    }
    if (outL)
        release(outL);
}
