#include "effect_masterEq.h"

#include "config.h"
#include <math.h>

#if defined(__has_include)
#if __has_include(<cr_section_macros.h>)
#include <cr_section_macros.h>
// Per-block loops: run from flash (cached), leaving ITCM to the 224X's per-pass code.
#ifndef AUDIO_CORE_FLASH
#define AUDIO_CORE_FLASH
#endif
#endif
#endif
#ifndef __BSS
#define __BSS(x)
#endif

namespace
{
constexpr float kToFloat = 1.0f / 32768.0f;
constexpr int kPiece = AudioEffectMasterEq::kPiece;
// Analyzer sample ring (mono), in OCRAM so it does not take DTCM. One master EQ exists.
__BSS(SRAM_OC) int16_t s_specRing[AudioEffectMasterEq::kSpectrumLen];

AUDIO_CORE_FLASH void toFloat(const audio_block_t* block, int start, float* out)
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

AUDIO_CORE_FLASH void toInt(const float* in, int16_t* out)
{
    for (int i = 0; i < kPiece; i++)
    {
        float v = in[i] * 32768.0f;
        v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
        out[i] = (int16_t)v;
    }
}
} // namespace

// Spectrum ring (mono) and correlation sums, from int16 blocks.
AUDIO_CORE_FLASH void AudioEffectMasterEq::tap(const audio_block_t* l, const audio_block_t* r, bool spectrum, bool corr)
{
    if (!l || !r)
        return;
    if (spectrum)
    {
        uint16_t p = specPos;
        for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
        {
            s_specRing[p] = (int16_t)(((int32_t)l->data[i] + (int32_t)r->data[i]) >> 1);
            p = (uint16_t)((p + 1) & (kSpectrumLen - 1));
        }
        specPos = p;
    }
    if (corr)
    {
        float lr = 0.0f, ll = 0.0f, rr = 0.0f;
        for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i += 2) // every other sample is plenty
        {
            const float a = (float)l->data[i], b = (float)r->data[i];
            lr += a * b;
            ll += a * a;
            rr += b * b;
        }
        // About 300 ms of memory.
        corrLR = corrLR * 0.99f + lr;
        corrLL = corrLL * 0.99f + ll;
        corrRR = corrRR * 0.99f + rr;
    }
}

void AudioEffectMasterEq::copySpectrum(float* out) const
{
    const uint16_t p = specPos;
    for (int i = 0; i < kSpectrumLen; i++)
        out[i] = (float)s_specRing[(p + i) & (kSpectrumLen - 1)] * kToFloat;
}

float AudioEffectMasterEq::correlation() const
{
    const float ll = corrLL, rr = corrRR, lr = corrLR;
    if (ll < 1e3f || rr < 1e3f)
        return 0.0f;
    const float c = lr / sqrtf(ll * rr);
    return c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c);
}

AUDIO_CORE_FLASH void AudioEffectMasterEq::update(void)
{
    const bool eqOn = !eq.isTransparent();
    const bool compOn = comp.active();
    const bool stereoOn = stereo.active();
    const uint8_t specTap = spectrumTap;
    const bool corrOn = correlationOn;

    // The key is only needed while the Bus Comp listens to it; otherwise drop it.
    audio_block_t* keyL = receiveReadOnly(2);
    audio_block_t* keyR = receiveReadOnly(3);
    const bool keyed = compOn && keyExternal;
    if (!keyed)
    {
        if (keyL)
            release(keyL);
        if (keyR)
            release(keyR);
        keyL = keyR = nullptr;
    }

    if (!eqOn && !compOn && !stereoOn)
    {
        // Pass through without touching the samples.
        audio_block_t* inL = receiveReadOnly(0);
        audio_block_t* inR = receiveReadOnly(1);
        tap(inL, inR, specTap != kSpectrumOff, corrOn);
        for (int ch = 0; ch < 2; ch++)
        {
            audio_block_t* block = ch == 0 ? inL : inR;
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
    if (specTap == kSpectrumPre)
        tap(inL, inR, true, false);
    audio_block_t* outL = allocate();
    audio_block_t* outR = outL ? allocate() : nullptr;

    // In small pieces, so the float buffers stay small (fast RAM is tight). Keep processing
    // through silence, and even without output blocks, so filters ring out naturally.
    for (int start = 0; start < AUDIO_BLOCK_SAMPLES; start += kPiece)
    {
        toFloat(inL, start, left);
        toFloat(inR, start, right);
        if (eqOn)
            eq.process(left, right, kPiece);
        if (compOn)
        {
            if (keyed)
            {
                toFloat(keyL, start, keyLeft);
                toFloat(keyR, start, keyRight);
                comp.process(left, right, keyLeft, keyRight, kPiece);
            }
            else
                comp.process(left, right, nullptr, nullptr, kPiece);
        }
        if (stereoOn)
            stereo.process(left, right, kPiece);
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
    if (keyL)
        release(keyL);
    if (keyR)
        release(keyR);
    if (outR)
    {
        tap(outL, outR, specTap == kSpectrumPost, corrOn);
        transmit(outL, 0);
        transmit(outR, 1);
        release(outR);
    }
    if (outL)
        release(outL);
}
