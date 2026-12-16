#pragma once
// Snake Leg: small DSP helpers shared by the open-source synth engines (SWRM, FM6).
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace polysynth::engines
{
constexpr float kSr = sdk::kSampleRate;
constexpr float kInvSr = 1.0f / sdk::kSampleRate;
constexpr float kPi = 3.14159265358979f;

// Sine of 2*pi*x for any x, polynomial (no table, no libm in the audio loop).
inline float sin2pi(float x)
{
    x -= std::floor(x + 0.5f); // -0.5..0.5
    // Bhaskara-style parabola with one correction pass, error < 0.1 %.
    float y = 8.0f * x - 16.0f * x * std::fabs(x);
    return 0.225f * (y * std::fabs(y) - y) + y;
}

// Cubic soft clip (no division): linear near zero, flat at +-1.
inline float softClip(float x)
{
    x = std::clamp(x, -1.5f, 1.5f);
    return x - x * x * x * (1.0f / 6.75f);
}

// Envelope time -> per-sample multiplier that falls to about -60 dB over `sec`.
inline float timeToCoef(float sec)
{
    return sec <= 0.0005f ? 0.0f : std::exp(-6.9f / (sec * kSr));
}

// Topology-preserving state-variable filter (one channel).
struct Svf
{
    float ic1 = 0.f, ic2 = 0.f;
    void reset() { ic1 = ic2 = 0.f; }
    // Returns lp, writes bp and hp.
    inline float tick(float x, float g, float k, float a1, float& bp, float& hp)
    {
        const float v3 = x - ic2;
        const float v1 = a1 * (ic1 + g * v3);
        const float v2 = ic2 + g * v1;
        ic1 = 2.f * v1 - ic1;
        ic2 = 2.f * v2 - ic2;
        bp = v1;
        hp = x - k * v1 - v2;
        return v2;
    }
};

constexpr int kEnvChunk = 16; // samples per tickChunk()

struct Adsr
{
    enum class Stage : uint8_t
    {
        kIdle,
        kAttack,
        kDecay,
        kSustain,
        kRelease
    };
    Stage stage = Stage::kIdle;
    float level = 0.f;
    float attackInc = 1.f;
    float decayCoef = 0.f;
    float releaseCoef = 0.f;
    float decayCoefChunk = 0.f;
    float releaseCoefChunk = 0.f;
    float sustain = 1.f;
    // Analog-style attack (opt-in): the level charges like a capacitor towards 1.3 and the
    // attack ends at 1.0, so it rises fast at first and bends over near the top, as the RC
    // envelopes of early-80s monosynths do. Off = straight line (the default for all engines).
    bool rcAttack = false;
    float rcCoef = 0.f, rcCoefChunk = 0.f;
    static constexpr float kRcTarget = 1.3f;

    void gateOn() { stage = Stage::kAttack; }
    void gateOff()
    {
        if (stage != Stage::kIdle)
        {
            stage = Stage::kRelease;
        }
    }
    void setAttack(float sec)
    {
        attackInc = sec <= 0.0005f ? 1.f : 1.f / (sec * kSr);
        // 0 -> 1 towards 1.3 takes ln(1.3 / 0.3) = 1.466 time constants.
        rcCoef = sec <= 0.0005f ? 0.f : std::exp(-1.466f / (sec * kSr));
        rcCoefChunk = std::pow(rcCoef, static_cast<float>(kEnvChunk));
    }
    void setDecay(float sec)
    {
        decayCoef = timeToCoef(sec);
        decayCoefChunk = std::pow(decayCoef, static_cast<float>(kEnvChunk));
    }
    void setRelease(float sec)
    {
        releaseCoef = timeToCoef(sec);
        releaseCoefChunk = std::pow(releaseCoef, static_cast<float>(kEnvChunk));
    }

    // Advance kEnvChunk samples in one step (closed form), for control-rate envelopes.
    inline float tickChunk()
    {
        switch (stage)
        {
            case Stage::kAttack:
                if (rcAttack)
                {
                    level = kRcTarget - (kRcTarget - level) * rcCoefChunk;
                }
                else
                {
                    level += attackInc * kEnvChunk;
                }
                if (level >= 1.f)
                {
                    level = 1.f;
                    stage = Stage::kDecay;
                }
                break;
            case Stage::kDecay:
                level = sustain + (level - sustain) * decayCoefChunk;
                if (level - sustain < 1e-4f)
                {
                    level = sustain;
                    stage = Stage::kSustain;
                }
                break;
            case Stage::kSustain:
                level = sustain;
                break;
            case Stage::kRelease:
                level *= releaseCoefChunk;
                if (level < 1e-4f)
                {
                    level = 0.f;
                    stage = Stage::kIdle;
                }
                break;
            case Stage::kIdle:
                break;
        }
        return level;
    }

    inline float tick()
    {
        switch (stage)
        {
            case Stage::kAttack:
                if (rcAttack)
                {
                    level = kRcTarget - (kRcTarget - level) * rcCoef;
                }
                else
                {
                    level += attackInc;
                }
                if (level >= 1.f)
                {
                    level = 1.f;
                    stage = Stage::kDecay;
                }
                break;
            case Stage::kDecay:
                level = sustain + (level - sustain) * decayCoef;
                if (level - sustain < 1e-4f)
                {
                    level = sustain;
                    stage = Stage::kSustain;
                }
                break;
            case Stage::kSustain:
                level = sustain;
                break;
            case Stage::kRelease:
                level *= releaseCoef;
                if (level < 1e-4f)
                {
                    level = 0.f;
                    stage = Stage::kIdle;
                }
                break;
            case Stage::kIdle:
                break;
        }
        return level;
    }
    // Advance n samples at once (for envelopes that only feed control-rate modulation).
    inline float tickN(int n)
    {
        float v = level;
        for (int i = 0; i < n && stage != Stage::kIdle; ++i)
        {
            v = tick();
        }
        return v;
    }
};

} // namespace polysynth::engines
