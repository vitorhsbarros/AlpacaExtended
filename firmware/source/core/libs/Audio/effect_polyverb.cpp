// Copyright 2020 Wojciech Jakóbczyk (jakobczyk.woj@gmail.com)

#include "effect_polyverb.h"
#include "cr_mtb_buffer.h"
#include "reverb224x.h"
#include <string.h>

extern uint16_t externalRamReverbBuff[];
#ifdef PLATFORM_IMX
static uint16_t internalRamReverbBuff[16384] __attribute__((section(".noinit")));
#else
static __NOINIT(EXTERNAL_RAM) uint16_t internalRamReverbBuff[16384];
#endif

AudioEffectPolyverb::AudioEffectPolyverb()
  : AudioStream(2, inputQueueArray)
{
    buffer = internalRamReverbBuff;
    buffer2 = externalRamReverbBuff;
    reverb.Init(buffer, buffer2);

    reverb.SetInputGain(0.1f);
    reverb.SetDiffusion(0.625f);
    setTime(0.7f);
    setDamp(0.2f);
    setAmount(0.8f);
    blockUpdate();
}

AudioEffectPolyverb::~AudioEffectPolyverb()
{
}

AUDIO_CORE_RAM void AudioEffectPolyverb::update(void)
{
    if (isBlockedUpdate)
        return;

    audio_block_t* block_left;
    audio_block_t* block_right;

    // Snake Leg: the 224X, once it has booted from the user's ROM chips.
    if (reverb224x::active())
    {
        update224x();
        return;
    }

    block_left = receiveWritable(0);
    if (block_left == NULL)
        return;
    block_right = receiveWritable(1);
    if (block_right == NULL)
    {
        release(block_left);
        return;
    }

    reverb.Process(block_left->data, block_right->data, AUDIO_BLOCK_SAMPLES);

    transmit(block_left, 0);
    transmit(block_right, 1);

    release(block_left);
    release(block_right);
}

// The reverb send through the 224X. Missing input blocks are silence (the
// tail goes on); a sleeping 224X (silent in, tail gone) sends nothing.
void AudioEffectPolyverb::update224x(void)
{
    audio_block_t* block_left = receiveWritable(0);
    audio_block_t* block_right = receiveWritable(1);
    bool silent = true;
    for (audio_block_t* b : {block_left, block_right})
    {
        if (b == NULL)
            continue;
        const uint32_t* p = (const uint32_t*)b->data;
        for (int i = 0; i < AUDIO_BLOCK_SAMPLES / 2 && silent; i++)
            silent = p[i] == 0;
    }
    auto zeroBlock = [this]() -> audio_block_t*
    {
        audio_block_t* b = allocate();
        if (b)
            memset(b->data, 0, sizeof(b->data));
        return b;
    };
    if (block_left == NULL)
        block_left = zeroBlock();
    if (block_right == NULL)
        block_right = zeroBlock();
    if (block_left == NULL || block_right == NULL)
    {
        if (block_left)
            release(block_left);
        if (block_right)
            release(block_right);
        return;
    }
    if (reverb224x::process(block_left->data, block_right->data, AUDIO_BLOCK_SAMPLES, silent))
    {
        transmit(block_left, 0);
        transmit(block_right, 1);
    }
    release(block_left);
    release(block_right);
}

AUDIO_CORE_FLASH void AudioEffectPolyverb::reset(void)
{
    isBlockedUpdate = true;
    reverb.Reset();
    isBlockedUpdate = false;
}

AUDIO_CORE_FLASH bool AudioEffectPolyverb::isActive(void)
{
    return reverb.IsActive();
}

AUDIO_CORE_FLASH void AudioEffectPolyverb::setActiveThreshold(float threshold)
{
    reverb.SetActiveThreshold(threshold);
}
