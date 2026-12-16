#include "effect_shortDelay.h"
#include "Audio.h"
#include "mtSequencer.h"
#include "utility/dspinst.h"

static int16_t zeroblock[AUDIO_BLOCK_SAMPLES] = {};

const float tempoSyncRatesShortDelay[19] = {
    8,        6,    4,      3,        2,     1.5,      1,      0.75,     0.5,     0.375,
    0.333333, 0.25, 0.1875, 0.166667, 0.125, 0.083333, 0.0625, 0.041667, 0.03125,
};
extern int16_t externalRamDelayBuff[];

AUDIO_CORE_FLASH void AudioEffectShortDelay::begin(float feedback,
                                             uint32_t timeMs,
                                             bool pingPongEnabled,
                                             bool syncEnabled,
                                             uint8_t syncRateIdx,
                                             float frequency)
{
    setPingpongEnable(pingPongEnabled);
    setSyncEnable(syncEnabled);
    setTime(timeMs);
    setFeedback(feedback);
    setRate(syncRateIdx);
    setFilterFrequency(frequency);

    setBuffer(externalRamDelayBuff);
    unblockUpdate();
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setBuffer(int16_t* buffer)
{
    pingpongDelaylineRight = &buffer[0];
    pingpongDelaylineLeft = &buffer[MAX_DELAYLINE_LENGTH];
    monoDelayline = &buffer[2 * MAX_DELAYLINE_LENGTH];

    clear();
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setFeedback(float feedback)
{
    if (feedback > kMaxFeedback)
        feedback = kMaxFeedback;
    else if (feedback < 0.0f)
        feedback = 0.0f;

    // stock kept feedback as uint8 (x/255); keep the same loop gain
    AudioNoInterrupts();
    feedbackGain = (float)(uint8_t)(UINT8_MAX * feedback) / 256.0f;
    AudioInterrupts();
}
AUDIO_CORE_FLASH void AudioEffectShortDelay::setTime(float time)
{
    if (time > MAX_SHORT_DELAY_TIME)
        time = MAX_SHORT_DELAY_TIME;
    if (time < 0.0f)
        time = 0.0f;
    AudioNoInterrupts();
    timeInSamples = (uint32_t)(time * 44.1f);
    AudioInterrupts();
}

AUDIO_CORE_FLASH int AudioEffectShortDelay::getTime()
{
    return int(timeInSamples / 44.1f);
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setRate(uint8_t syncRateIdx)
{
    if (!isSync)
        return;
    if (syncRateIdx >= sizeof(tempoSyncRatesShortDelay) / sizeof(tempoSyncRatesShortDelay[0]))
        syncRateIdx = 0;

    float tempo = sequencer.getCurrentTempo();

    float freq = (tempo / 15.0f); // one step = 1/4 beat
    float timeMs = (1000 / freq) * tempoSyncRatesShortDelay[syncRateIdx];

    setTime(timeMs);
}
AUDIO_CORE_FLASH void AudioEffectShortDelay::setPingpongEnable(bool pingPongEnabled)
{
    isPingpong = pingPongEnabled;
}
AUDIO_CORE_FLASH void AudioEffectShortDelay::setSyncEnable(bool syncEnabled)
{
    isSync = syncEnabled;
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setFilterFrequency(float frequency)
{
    if (frequency > 20000.0f)
        frequency = 20000.0f;
    if (frequency < 20.0f)
        frequency = 20.0f;
    float Qc = 2 * M_PI * frequency / 44100.0f;
    float y = (cosf(Qc) / (1 + sinf(Qc)));

    AudioNoInterrupts();
    lpA0 = (1.0f - y) / 2.0f;
    lpB1 = -y;
    AudioInterrupts();
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setLowCutFrequency(float frequency)
{
    AudioNoInterrupts();
    if (frequency <= 20.0f)
    {
        lowCutOn = false;
        hpCoeff = 1.0f;
    }
    else
    {
        if (frequency > 5000.0f)
            frequency = 5000.0f;
        hpCoeff = expf(-2.0f * (float)M_PI * frequency / 44100.0f);
        lowCutOn = true;
    }
    AudioInterrupts();
}

// soft clip, tanh-like, |u| >= 3 -> +-1
static inline float softClip(float u)
{
    if (u > 3.0f)
        return 1.0f;
    if (u < -3.0f)
        return -1.0f;
    float u2 = u * u;
    return u * (27.0f + u2) / (27.0f + 9.0f * u2);
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setSaturation(uint8_t mode, float drive)
{
    if (mode >= kSaturationCount)
        mode = kSaturationOff;
    if (drive < 0.0f)
        drive = 0.0f;
    if (drive > 1.0f)
        drive = 1.0f;

    // 0 .. +24 dB into the clipper, back down after it: small signals pass at
    // unity, peaks get rounded off and the repeats thicken as they circulate.
    // Drive in dB (0..+24 dB) so every step changes the colour by the same amount; the first
    // quarter fades the saturated signal in (0 % = clean, no jump when switching it on).
    float gain = powf(10.0f, drive * 24.0f / 20.0f);
    float blend = drive < 0.25f ? drive * 4.0f : 1.0f;
    float bias = (mode == kSaturationTape) ? 0.25f * drive : 0.0f;
    // Tape: each pass loses some top end (14 kHz at no drive, 6 kHz at full)
    float tapeCut = 14000.0f - 8000.0f * drive;

    AudioNoInterrupts();
    satMode = mode;
    satGain = gain;
    satInvGain = 1.0f / gain;
    satBias = bias;
    satBiasOut = softClip(bias);
    satBlend = blend;
    tapeLpCoeff = 1.0f - expf(-2.0f * (float)M_PI * tapeCut / 44100.0f);
    AudioInterrupts();
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::setWow(float amount)
{
    if (amount < 0.0f)
        amount = 0.0f;
    if (amount > 1.0f)
        amount = 1.0f;
    AudioNoInterrupts();
    wowDepth = amount * 60.0f; // up to ~1.4 ms of slow drift
    AudioInterrupts();
}

inline float AudioEffectShortDelay::saturate(float x) const
{
    // x in int16 units
    float u = x * (1.0f / 32768.0f) * satGain + satBias;
    float y = (softClip(u) - satBiasOut) * satInvGain * 32768.0f;
    return x + (y - x) * satBlend;
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::resetFilters()
{
    for (auto& c : ch)
    {
        c.lpIn = 0.0f;
        c.lpOut = 0.0f;
        c.hpIn = 0.0f;
        c.hpOut = 0.0f;
        c.tapeLp = 0.0f;
    }
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::clear()
{
    blockUpdate();
    headIdx = 0;
    resetFilters();
    currentDelay = (float)timeInSamples;
    lastMod = 0.0f;
    silentSamplesCount = MAX_DELAYLINE_LENGTH;

    memset(pingpongDelaylineRight, 0, MAX_DELAYLINE_LENGTH * sizeof(int16_t));
    memset(pingpongDelaylineLeft, 0, MAX_DELAYLINE_LENGTH * sizeof(int16_t));
    memset(monoDelayline, 0, MAX_DELAYLINE_LENGTH * sizeof(int16_t));
    unblockUpdate();
}

AUDIO_CORE_FLASH void AudioEffectShortDelay::blockUpdate()
{
    noRefresh = true;
}
AUDIO_CORE_FLASH void AudioEffectShortDelay::unblockUpdate()
{
    noRefresh = false;
}

AUDIO_CORE_RAM void AudioEffectShortDelay::update(void)
{
    audio_block_t* input;
    audio_block_t* outputLeft;
    audio_block_t* outputRight;

    input = receiveReadOnly(0);
    outputLeft = allocate();
    outputRight = allocate();

    bool processed = false;

    if (outputLeft != nullptr && outputRight != nullptr)
    {
        processed = process(input != nullptr ? input->data : zeroblock,
                            outputLeft->data,
                            outputRight->data,
                            AUDIO_BLOCK_SAMPLES);
    }

    if (outputRight != nullptr)
    {
        if (processed)
        {
            transmit(outputRight, 0);
        }
        release(outputRight);
    }
    if (outputLeft != nullptr)
    {
        if (processed)
        {
            transmit(outputLeft, 1);
        }
        release(outputLeft);
    }
    if (input != nullptr)
    {
        release(input);
    }
}

static inline int16_t toInt16(float x)
{
    if (x > 32767.0f)
        return 32767;
    if (x < -32768.0f)
        return -32768;
    return (int16_t)x; // truncate toward zero, so tails die out instead of buzzing at +-1
}

AUDIO_CORE_RAM bool AudioEffectShortDelay::process(int16_t input[],
                                               int16_t outputLeft[],
                                               int16_t outputRight[],
                                               int sampleCount)
{
    if (noRefresh == true)
    {
        return false;
    }

    // ---- per block: wow modulation (Tape only), interpolated over the block
    float newMod = 0.0f;
    if (satMode == kSaturationTape && wowDepth > 0.0f)
    {
        static constexpr float kTwoPi = 6.2831853f;
        wowPhase += kTwoPi * 0.7f * sampleCount / 44100.0f;
        flutterPhase += kTwoPi * 6.5f * sampleCount / 44100.0f;
        if (wowPhase > kTwoPi)
            wowPhase -= kTwoPi;
        if (flutterPhase > kTwoPi)
            flutterPhase -= kTwoPi;
        newMod = wowDepth * (1.0f + 0.85f * sinf(wowPhase) + 0.04f * sinf(flutterPhase));
    }
    float mod = lastMod;
    const float modStep = (newMod - lastMod) / sampleCount;
    lastMod = newMod;

    const float target = (float)timeInSamples;
    const float fb = feedbackGain;
    const float a0 = lpA0;
    const float b1 = lpB1;
    const float hp = hpCoeff;
    const bool doLowCut = lowCutOn;
    const uint8_t mode = satMode;
    const float tapeK = tapeLpCoeff;
    const bool pp = isPingpong;

    float d = currentDelay;

    for (int sample = 0; sample < sampleCount; sample++)
    {
        // smoothed delay time: glides (tape-like pitch bend) instead of jumping
        float step = (target - d) * 0.0006f;
        if (step > 0.9f)
            step = 0.9f;
        else if (step < -0.9f)
            step = -0.9f;
        d += step;
        mod += modStep;

        float readDist = d + mod;
        if (readDist < 1.0f)
            readDist = 1.0f;
        else if (readDist > (float)(MAX_DELAYLINE_LENGTH - 4))
            readDist = (float)(MAX_DELAYLINE_LENGTH - 4);
        uint32_t whole = (uint32_t)readDist;
        float frac = readDist - (float)whole;
        uint32_t i0 = (headIdx - whole) & delaylineLengthMask;
        uint32_t i1 = (i0 - 1) & delaylineLengthMask;

        float wet[3];
        int16_t* lines[3] = { pingpongDelaylineLeft, pingpongDelaylineRight, monoDelayline };
        for (int c = 0; c < 3; c++)
        {
            float s0 = lines[c][i0];
            float s1 = lines[c][i1];
            float x = s0 + (s1 - s0) * frac;

            ChannelState& st = ch[c];
            float y = a0 * (x + st.lpIn) - b1 * st.lpOut;
            st.lpIn = x;
            st.lpOut = y;

            if (doLowCut)
            {
                float h = hp * (st.hpOut + y - st.hpIn);
                st.hpIn = y;
                st.hpOut = h;
                y = h;
            }
            if (mode == kSaturationTape)
            {
                st.tapeLp += tapeK * (y - st.tapeLp);
                y = st.tapeLp;
            }
            wet[c] = y;
        }

        int16_t outL = toInt16(pp ? wet[0] : wet[2]);
        int16_t outR = toInt16(pp ? wet[1] : wet[2]);
        *outputLeft++ = outL;
        *outputRight++ = outR;

        float in = (float)(*input++);
        float newL = in + wet[1] * fb;
        float newR = wet[0] * fb;
        float newM = in + wet[2] * fb;

        if (mode != kSaturationOff)
        {
            newL = saturate(newL);
            newR = saturate(newR);
            newM = saturate(newM);
        }

        int16_t wL = toInt16(newL);
        int16_t wR = toInt16(newR);
        int16_t wM = toInt16(newM);

        bool isSampleSilent = pp ? (outL == 0 && outR == 0 && wL == 0 && wR == 0)
                                 : (outL == 0 && wM == 0);
        if (isSampleSilent)
        {
            if (silentSamplesCount < MAX_DELAYLINE_LENGTH)
            {
                silentSamplesCount++;
            }
        }
        else
        {
            silentSamplesCount = 0;
        }

        uint32_t headSampleIdx = headIdx++ & delaylineLengthMask;
        pingpongDelaylineLeft[headSampleIdx] = wL;
        pingpongDelaylineRight[headSampleIdx] = wR;
        monoDelayline[headSampleIdx] = wM;
    }

    currentDelay = d;
    return true;
}
