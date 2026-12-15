// Snake Leg: SWRM swarm synth engine.
//
// An original virtual analog voice in the spirit of late-90s rack synths: a stacked-saw
// "swarm" oscillator plus five other waves on Osc 1, a second oscillator with sync, cross
// mod and ring, a pitch envelope, a multi-mode filter, two LFOs and in-voice unison.
//
// Cost notes: modulation runs at control rate (every kChunk samples); the per-sample loop
// only runs oscillators, two (or four) state-variable filters, the amp envelope and a tilt.
// An idle voice returns straight away, so silent voices cost nothing.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "SwarmSynthVoice.h"
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "EngineDsp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace polysynth
{
namespace
{

enum class SwParamId : int
{
    kOsc1Wave = 0,
    kOsc1Ctrl1,
    kOsc1Ctrl2,
    kOsc1Tune,
    kOsc1Fine,
    kOsc2Wave,
    kOsc2Range,
    kOsc2Fine,
    kOsc2Sync,
    kCrossMod,
    kRing,
    kBalance,
    kPEnvDepth,
    kPEnvAttack,
    kPEnvDecay,
    kPEnvTarget,
    kFltType,
    kCutoff,
    kReso,
    kKeyFollow,
    kFltEnvDepth,
    kFEnvAttack,
    kFEnvDecay,
    kFEnvSustain,
    kFEnvRelease,
    kAmpAttack,
    kAmpDecay,
    kAmpSustain,
    kAmpRelease,
    kVolume,
    kLfo1Wave,
    kLfo1Rate,
    kLfo1Sync,
    kLfo1Fade,
    kLfo1Pitch,
    kLfo1Filter,
    kLfo1Amp,
    kLfo2Rate,
    kLfo2Pitch,
    kLfo2Filter,
    kLfo2Amp,
    kPlayMode,
    kUnison,
    kUniDetune,
    kGlide,
    kBendRange,
    kTone,
};

enum class Osc1Wave : int
{
    kSwarm = 0,
    kSaw,
    kPulse,
    kTriMorph,
    kFeedback,
    kNoise,
};

enum class Osc2Wave : int
{
    kSaw = 0,
    kPulse,
    kTri,
    kNoise,
};

enum class FilterType : int
{
    kLp24 = 0,
    kLp12,
    kBp12,
    kHp12,
};

constexpr std::array<const char*, 6> kOsc1WaveNames = { "Swarm",     "Saw",      "Pulse",
                                                        "Tri Morph", "Feedback", "Noise" };
constexpr std::array<const char*, 6> kCtrl1Names = { "Detune", "Bright", "Width",
                                                     "Shape",  "Amount", "Colour" };
constexpr std::array<const char*, 6> kCtrl2Names = { "Side", "Sub",   "PWM",
                                                     "Fold", "Ratio", "Pitch" };
constexpr std::array<const char*, 4> kOsc2WaveNames = { "Saw", "Pulse", "Tri", "Noise" };
constexpr std::array<const char*, 2> kOffOnNames = { "Off", "On" };
constexpr std::array<const char*, 2> kPEnvTargetNames = { "Osc 1+2", "Osc 2" };
constexpr std::array<const char*, 4> kFilterNames = { "LP 24", "LP 12", "BP 12", "HP 12" };
constexpr std::array<const char*, 4> kLfoWaveNames = { "Tri", "Saw", "Square", "S&H" };
constexpr std::array<const char*, 8> kLfoSyncNames = { "Off", "1/16", "1/8",  "1/4",
                                                       "1/2", "1 bar", "2 bars", "4 bars" };
// LFO sync length in beats for each kLfoSyncNames entry (index 0 = free running).
constexpr std::array<float, 8> kLfoSyncBeats = { 0.f, 0.25f, 0.5f, 1.f, 2.f, 4.f, 8.f, 16.f };
constexpr std::array<const char*, 2> kPlayModeNames = { "Retrig", "Legato" };
constexpr std::array<const char*, 4> kUnisonNames = { "Off", "2", "3", "4" };

// Relative detune of the 7 swarm saws (centre = 0). Spacing measured from recordings of the
// classic late-90s supersaw (A. Szabo, "How to Emulate the Super Saw", 2010): the inner pair sits
// close to the centre, the outer pairs much further out, and the sides are slightly uneven.
constexpr std::array<float, 7> kSwarmSpread = { -1.0f, -0.5716f, -0.1775f, 0.0f, 0.1810f, 0.5650f, 0.9766f };
// Detune knob (0..1) -> outer saw offset, the measured curve from the same study: gentle over
// most of the range, then steep in the last tenth. At 100 % the outer saw is 11 % off pitch.
inline float swarmDetuneCurve(float x)
{
    constexpr float c[12] = { 10028.7312f, -50818.8652f, 111363.4808f, -138150.6761f,
                              106649.6679f, -53046.9642f, 17019.9518f, -3425.0836f,
                              404.2703f,    -24.1878f,    0.6717f,      0.0030f };
    float y = 0.f;
    for (float k : c)
    {
        y = y * x + k;
    }
    return 0.11002f * std::clamp(y, 0.f, 1.f);
}
// Output trim of the swarm stack (keeps presets at their old loudness).
constexpr float kSwarmOutGain = 0.68f;
// Pan of each swarm saw: -1 left, +1 right.
constexpr std::array<float, 7> kSwarmPan = { -0.9f, 0.7f, -0.45f, 0.0f, 0.5f, -0.7f, 0.9f };
// Unison stack offsets (in detune units) and pans for 1..4 stacks.
constexpr float kUniOffsets[4][4] = {
    { 0.f, 0.f, 0.f, 0.f },
    { -0.5f, 0.5f, 0.f, 0.f },
    { -1.f, 0.f, 1.f, 0.f },
    { -1.f, -0.33f, 0.33f, 1.f },
};
constexpr float kUniPans[4][4] = {
    { 0.f, 0.f, 0.f, 0.f },
    { -0.8f, 0.8f, 0.f, 0.f },
    { -0.9f, 0.f, 0.9f, 0.f },
    { -0.9f, 0.3f, -0.3f, 0.9f },
};

using namespace engines;
constexpr int kChunk = 16; // control-rate period in samples
constexpr int kMaxStacks = 4;

template<size_t N>
std::string nameAt(const std::array<const char*, N>& names, float value)
{
    return names[std::clamp<int>(static_cast<int>(std::lround(value)), 0, N - 1)];
}

inline int enumIdx(Patch::optional_paramvalue_t val, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*val)), 0, maxIdx);
}

// PolyBLEP with a precomputed 1/dt (the M7 divides slowly).
inline float polyBlepI(float t, float dt, float invDt)
{
    if (t < dt)
    {
        t *= invDt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        t = (t - 1.0f) * invDt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

inline float polyBlep(float t, float dt)
{
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

class SwarmSynthVoice : public sdk::CustomSynthVoice<SwarmSynthVoice, SwParamId>
{
  public:
    SwarmSynthVoice(int voiceIdx)
    {
        // Different free-running LFO 2 phase and noise seed per voice.
        lfo2Phase = 0.137f * static_cast<float>(voiceIdx);
        rng = 0x9E3779B9u * static_cast<uint32_t>(voiceIdx + 1);
        ampEnv.setAttack(0.003f);
        ampEnv.setDecay(0.4f);
        ampEnv.setRelease(0.35f);
        ampEnv.sustain = 0.8f;
        fltEnv.setAttack(0.003f);
        fltEnv.setDecay(0.5f);
        fltEnv.setRelease(0.4f);
        fltEnv.sustain = 0.3f;
        pEnvDecayCoef = timeToCoef(0.2f);
    }

    bool isActive() final { return ampEnv.stage != Adsr::Stage::kIdle; }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/,
                  note_t note,
                  float /*velocity*/,
                  bool isLegatoStep) final
    {
        targetNote = static_cast<float>(note);
        const bool wasIdle = ampEnv.stage == Adsr::Stage::kIdle;
        if (wasIdle || glideSec <= 0.001f)
        {
            currentNote = targetNote;
        }

        if (isLegatoStep && !wasIdle && ampEnv.stage != Adsr::Stage::kRelease)
        {
            return; // legato: glide only, envelopes keep running
        }

        if (wasIdle)
        {
            for (auto& f : filters)
            {
                f.reset();
            }
            for (auto& v : hpState)
            {
                v = 0.f;
            }
            toneLp[0] = toneLp[1] = 0.f;
            fbPrev[0] = fbPrev[1] = 0.f;
            fbPrevStack.fill(0.f);
        }
        ampEnv.gateOn();
        fltEnv.gateOn();
        pEnvLevel = 0.f;
        pEnvAttacking = true;
        lfo1Phase = 0.f;
        lfo1FadeLevel = lfo1FadeInc >= 1.f ? 1.f : 0.f;
        lfo1Hold = randBipolar();
        noteAge = 0;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        ampEnv.gateOff();
        fltEnv.gateOff();
    }

    void renderVoiceAudio(const InstrumentVoiceContext& ctx,
                          [[maybe_unused]] std::optional<AudioBufferStereoRef> inputBuffer,
                          AudioBufferStereoRef outputBuffer,
                          std::span<AudioBufferRef> /*auxOutBuffer*/) final
    {
        auto outL = outputBuffer[0];
        auto outR = outputBuffer[1];
        if (ampEnv.stage == Adsr::Stage::kIdle)
        {
            std::fill(outL.begin(), outL.end(), 0.0f);
            std::fill(outR.begin(), outR.end(), 0.0f);
            return;
        }

        const int stacks = unisonStacks;
        const float stackNorm = kStackNorm[stacks - 1];
        const float lfo1RateHz = lfo1SyncIdx > 0 && ctx.tempo > 1.f
                                   ? ctx.tempo / 60.f / kLfoSyncBeats[lfo1SyncIdx]
                                   : lfo1RateHzFree;

        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick(lfo1RateHz);
            // Amp modulation ramps across the chunk (no zipper on tremolo/gate).
            ampModNow = ampModPrev;
            ampModStep = (ampMod - ampModPrev) * (1.f / kChunk);

            // ---- per-chunk oscillator increments ----
            const float ctrl1 = osc1Ctrl1;
            const float ctrl2 = osc1Ctrl2;
            float pwmWidth = 0.5f;
            if (osc1Wave == Osc1Wave::kPulse)
            {
                pwmWidth = std::clamp(0.5f - 0.45f * ctrl1 + 0.45f * ctrl2 * lfo2Value * 0.98f,
                                      0.03f,
                                      0.97f);
            }
            // Detune and Side (mix) follow the measured supersaw curves: the centre saw drops
            // linearly while the six side saws rise along a curve.
            const float swarmAmt = osc1Wave == Osc1Wave::kSwarm ? swarmDetuneCurve(ctrl1) : 0.f;
            const float centreGain = 0.99785f - 0.55366f * ctrl2;
            const float sideGain = (-0.73764f * ctrl2 + 1.2841f) * ctrl2 + 0.044372f;
            const float brightCoef = osc1Wave == Osc1Wave::kSaw
                                       ? std::min(1.f, 0.05f + 0.95f * ctrl1 * ctrl1)
                                       : 1.f;
            const float subGain = osc1Wave == Osc1Wave::kSaw ? ctrl2 * 0.8f : 0.f;
            const float triApex = 0.5f - 0.495f * ctrl1;
            const float foldAmt = 1.0f + 3.0f * ctrl2;
            const float fbAmt = ctrl1 * ctrl1 * 1.3f;
            const float fbRatio = 1.0f + std::round(ctrl2 * 6.f) * 0.5f;
            const float noiseColour = ctrl1;
            const float noisePitch = ctrl2;
            const float hpCoef = 1.0f - std::min(0.5f, 2.f * kPi * osc1Freq * kInvSr);

            const bool useOsc2 = bal2 > 0.f || crossMod > 0.f;
            float swGainL[7], swGainR[7];
            for (int i = 0; i < 7; ++i)
            {
                const float p = kSwarmPan[i];
                swGainL[i] = i == 3 ? centreGain : sideGain * (1.f - p);
                swGainR[i] = i == 3 ? centreGain : sideGain * (1.f + p);
            }
            const bool useXm = crossMod > 0.f;
            if (osc1Wave == Osc1Wave::kSwarm)
            {
                for (int s = 0; s < stacks; ++s)
                {
                    for (int i = 0; i < 7; ++i)
                    {
                        const float dt = stack[s].osc1Inc * (1.f + swarmAmt * kSwarmSpread[i]);
                        stack[s].swInc[i] = dt;
                        stack[s].swInvDt[i] = 1.f / dt;
                    }
                }
            }
            const int fType = static_cast<int>(filterType);
            const float g = filterG;
            const float k = filterK;
            const float a1 = 1.0f / (1.0f + g * (g + k));
            const float g1 = filterG;
            const float k1 = 1.4142f;
            const float a1b = 1.0f / (1.0f + g1 * (g1 + k1));

            for (int n = c0; n < c0 + kChunk; ++n)
            {
                float sumL = 0.f, sumR = 0.f;

                for (int s = 0; s < stacks; ++s)
                {
                    Stack& st = stack[s];
                    // Osc 2 first (it may cross-modulate Osc 1).
                    float o2 = 0.f;
                    if (useOsc2)
                    {
                    const float o2inc = st.osc2Inc;
                    st.osc2Phase += o2inc;
                    if (st.osc2Phase >= 1.f)
                    {
                        st.osc2Phase -= 1.f;
                    }
                    switch (osc2Wave)
                    {
                        case Osc2Wave::kSaw:
                            o2 = 2.f * st.osc2Phase - 1.f - polyBlep(st.osc2Phase, o2inc);
                            break;
                        case Osc2Wave::kPulse:
                        {
                            float t2 = st.osc2Phase + 0.5f;
                            t2 -= t2 >= 1.f ? 1.f : 0.f;
                            o2 = (st.osc2Phase < 0.5f ? 1.f : -1.f) + polyBlep(st.osc2Phase, o2inc) -
                                 polyBlep(t2, o2inc);
                            break;
                        }
                        case Osc2Wave::kTri:
                            o2 = st.osc2Phase < 0.5f ? 4.f * st.osc2Phase - 1.f
                                                     : 3.f - 4.f * st.osc2Phase;
                            break;
                        case Osc2Wave::kNoise:
                            o2 = randBipolar();
                            break;
                    }
                    }

                    // Osc 1
                    const float xm = 1.f + crossMod * o2;
                    float o1L = 0.f, o1R = 0.f, o1c = 0.f;
                    bool wrapped = false;
                    switch (osc1Wave)
                    {
                        case Osc1Wave::kSwarm:
                        {
                            for (int i = 0; i < 7; ++i)
                            {
                                float& ph = st.swarmPhase[i];
                                const float dt = st.swInc[i];
                                if (useXm)
                                {
                                    ph += dt * xm;
                                    if (ph < 0.f)
                                    {
                                        ph += 1.f;
                                    }
                                }
                                else
                                {
                                    ph += dt;
                                }
                                if (ph >= 1.f)
                                {
                                    ph -= 1.f;
                                    wrapped |= (i == 3);
                                }
                                const float saw = 2.f * ph - 1.f - polyBlepI(ph, dt, st.swInvDt[i]);
                                o1L += saw * swGainL[i];
                                o1R += saw * swGainR[i];
                                if (i == 3)
                                {
                                    o1c = saw;
                                }
                            }
                            // High-pass at the played pitch, as in the measured supersaw: it removes the
                            // rumble below the fundamental and keeps the stack's low end tight.
                            st.hpL = st.hpL * hpCoef + o1L * (1.f - hpCoef);
                            st.hpR = st.hpR * hpCoef + o1R * (1.f - hpCoef);
                            o1L = (o1L - st.hpL) * kSwarmOutGain;
                            o1R = (o1R - st.hpR) * kSwarmOutGain;
                            break;
                        }
                        case Osc1Wave::kSaw:
                        {
                            const float inc = st.osc1Inc * xm;
                            float& ph = st.swarmPhase[3];
                            ph += inc;
                            if (ph >= 1.f)
                            {
                                ph -= 1.f;
                                wrapped = true;
                                st.subSign = -st.subSign;
                            }
                            else if (ph < 0.f)
                            {
                                ph += 1.f;
                            }
                            float saw = 2.f * ph - 1.f - polyBlep(ph, std::fabs(inc));
                            st.brightLp += brightCoef * (saw - st.brightLp);
                            o1c = st.brightLp;
                            // Square sub one octave down (flips every saw cycle).
                            o1L = o1R = o1c + subGain * st.subSign;
                            break;
                        }
                        case Osc1Wave::kPulse:
                        {
                            const float inc = st.osc1Inc * xm;
                            float& ph = st.swarmPhase[3];
                            ph += inc;
                            if (ph >= 1.f)
                            {
                                ph -= 1.f;
                                wrapped = true;
                            }
                            else if (ph < 0.f)
                            {
                                ph += 1.f;
                            }
                            const float dt = std::fabs(inc);
                            float t2 = ph + (1.f - pwmWidth);
                            t2 -= t2 >= 1.f ? 1.f : 0.f;
                            o1c = (ph < pwmWidth ? 1.f : -1.f) + polyBlep(ph, dt) - polyBlep(t2, dt);
                            o1L = o1R = o1c * 0.6f;
                            break;
                        }
                        case Osc1Wave::kTriMorph:
                        {
                            const float inc = st.osc1Inc * xm;
                            float& ph = st.swarmPhase[3];
                            ph += inc;
                            if (ph >= 1.f)
                            {
                                ph -= 1.f;
                                wrapped = true;
                            }
                            else if (ph < 0.f)
                            {
                                ph += 1.f;
                            }
                            float tri = ph < triApex ? -1.f + 2.f * ph / triApex
                                                     : 1.f - 2.f * (ph - triApex) / (1.f - triApex);
                            o1c = ctrl2 > 0.01f ? sin2pi(0.25f * tri * foldAmt) : tri;
                            o1L = o1R = o1c;
                            break;
                        }
                        case Osc1Wave::kFeedback:
                        {
                            const float inc = st.osc1Inc * xm;
                            float& ph = st.swarmPhase[3];
                            ph += inc;
                            if (ph >= 1.f)
                            {
                                ph -= 1.f;
                                wrapped = true;
                            }
                            else if (ph < 0.f)
                            {
                                ph += 1.f;
                            }
                            float& prev = fbPrevStack[s];
                            const float y = sin2pi(ph * fbRatio + fbAmt * prev);
                            prev = 0.5f * (prev + y);
                            o1c = y;
                            o1L = o1R = y;
                            break;
                        }
                        case Osc1Wave::kNoise:
                        {
                            float& ph = st.swarmPhase[3];
                            ph += st.osc1Inc;
                            if (ph >= 1.f)
                            {
                                ph -= 1.f;
                                wrapped = true;
                            }
                            const float w = randBipolar();
                            st.brightLp += (0.04f + 0.96f * noiseColour * noiseColour) * (w - st.brightLp);
                            float x = st.brightLp;
                            if (noisePitch > 0.01f)
                            {
                                // Two-pole resonator at the note pitch.
                                const float y = noiseResA1 * st.resY1 - noiseResA2 * st.resY2 + x * 0.12f;
                                st.resY2 = st.resY1;
                                st.resY1 = y;
                                x = x * (1.f - noisePitch) + y * noisePitch * 0.5f;
                            }
                            o1c = x;
                            o1L = o1R = x * 0.6f;
                            break;
                        }
                    }

                    // Sync: Osc 2 restarts with Osc 1's (centre) cycle.
                    if (osc2Sync && wrapped)
                    {
                        st.osc2Phase = 0.f;
                    }
                    if (ring)
                    {
                        o2 *= o1c;
                    }

                    const float mixL = o1L * bal1 + o2 * bal2;
                    const float mixR = o1R * bal1 + o2 * bal2;
                    if (stacks == 1)
                    {
                        sumL += mixL;
                        sumR += mixR;
                    }
                    else
                    {
                        const float p = kUniPans[stacks - 1][s];
                        const float m = 0.5f * (mixL + mixR);
                        sumL += mixL * 0.5f + m * (1.f - p) * 0.5f;
                        sumR += mixR * 0.5f + m * (1.f + p) * 0.5f;
                    }
                }

                sumL *= stackNorm;
                sumR *= stackNorm;

                // ---- filter ----
                float bpL, hpL, bpR, hpR;
                float yL, yR;
                switch (fType)
                {
                    case static_cast<int>(FilterType::kLp24):
                    {
                        float b, h;
                        const float l1 = filters[2].tick(sumL, g1, k1, a1b, b, h);
                        const float r1 = filters[3].tick(sumR, g1, k1, a1b, b, h);
                        yL = filters[0].tick(softClip(l1), g, k, a1, bpL, hpL);
                        yR = filters[1].tick(softClip(r1), g, k, a1, bpR, hpR);
                        break;
                    }
                    case static_cast<int>(FilterType::kLp12):
                        yL = filters[0].tick(sumL, g, k, a1, bpL, hpL);
                        yR = filters[1].tick(sumR, g, k, a1, bpR, hpR);
                        break;
                    case static_cast<int>(FilterType::kBp12):
                        filters[0].tick(sumL, g, k, a1, bpL, hpL);
                        filters[1].tick(sumR, g, k, a1, bpR, hpR);
                        yL = bpL * k;
                        yR = bpR * k;
                        break;
                    default:
                        filters[0].tick(sumL, g, k, a1, bpL, hpL);
                        filters[1].tick(sumR, g, k, a1, bpR, hpR);
                        yL = hpL;
                        yR = hpR;
                        break;
                }

                // ---- tone (tilt) ----
                if (toneOn)
                {
                    toneLp[0] += kToneCoef * (yL - toneLp[0]);
                    toneLp[1] += kToneCoef * (yR - toneLp[1]);
                    yL = toneLp[0] * toneLo + (yL - toneLp[0]) * toneHi;
                    yR = toneLp[1] * toneLo + (yR - toneLp[1]) * toneHi;
                }

                // ---- amp ----
                const float env = ampEnv.tick();
                ampModNow += ampModStep;
                const float gain = env * ampModNow;
                outL[n] = softClip(yL * gain);
                outR[n] = softClip(yR * gain);
            }
            noteAge += kChunk;
            if (ampEnv.stage == Adsr::Stage::kIdle)
            {
                std::fill(outL.begin() + c0 + kChunk, outL.end(), 0.0f);
                std::fill(outR.begin() + c0 + kChunk, outR.end(), 0.0f);
                break;
            }
        }
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  private:
    static constexpr float kToneCoef = 2.f * kPi * 700.f / kSr;
    static constexpr float kStackNorm[4] = { 1.0f, 0.75f, 0.62f, 0.54f };

    struct Stack
    {
        std::array<float, 7> swarmPhase = { 0.11f, 0.53f, 0.27f, 0.f, 0.71f, 0.38f, 0.89f };
        float osc1Inc = 0.f;
        std::array<float, 7> swInc{};
        std::array<float, 7> swInvDt{};
        float osc2Phase = 0.f;
        float osc2Inc = 0.f;
        float hpL = 0.f, hpR = 0.f;
        float brightLp = 0.f;
        float subSign = 1.f;
        float resY1 = 0.f, resY2 = 0.f;
    };

    inline float randBipolar()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    // Control-rate update: LFOs, pitch envelope, glide, filter envelope, filter coefficients.
    void controlTick(float lfo1RateHz)
    {
        const float dt = kChunk * kInvSr;

        // LFO 1 (key-synced, with fade-in)
        float prevPhase = lfo1Phase;
        lfo1Phase += lfo1RateHz * dt;
        if (lfo1Phase >= 1.f)
        {
            lfo1Phase -= std::floor(lfo1Phase);
        }
        float lfo1 = 0.f;
        switch (lfo1Wave)
        {
            case 0: lfo1 = lfo1Phase < 0.5f ? 4.f * lfo1Phase - 1.f : 3.f - 4.f * lfo1Phase; break;
            case 1: lfo1 = 1.f - 2.f * lfo1Phase; break;
            case 2: lfo1 = lfo1Phase < 0.5f ? 1.f : -1.f; break;
            default:
                if (lfo1Phase < prevPhase)
                {
                    lfo1Hold = randBipolar();
                }
                lfo1 = lfo1Hold;
                break;
        }
        lfo1FadeLevel = std::min(1.f, lfo1FadeLevel + lfo1FadeInc * kChunk);
        lfo1 *= lfo1FadeLevel;

        // LFO 2 (sine, free running)
        lfo2Phase += lfo2RateHz * dt;
        lfo2Phase -= std::floor(lfo2Phase);
        lfo2Value = sin2pi(lfo2Phase);

        // Pitch envelope (attack-decay, to zero)
        if (pEnvAttacking)
        {
            pEnvLevel += pEnvAttackInc * kChunk;
            if (pEnvLevel >= 1.f)
            {
                pEnvLevel = 1.f;
                pEnvAttacking = false;
            }
        }
        else
        {
            pEnvLevel *= pEnvDecayChunk;
        }

        // Glide
        currentNote = targetNote + (currentNote - targetNote) * glideChunk;

        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float vib = lfo1 * lfo1PitchSt + lfo2Value * lfo2PitchSt;
        const float pEnvSt = pEnvLevel * pEnvDepthSt;
        const float base = currentNote + bend + vib + osc1TuneSt + osc1FineCt * 0.01f;
        const float osc1Note = base + (pEnvTargetOsc2 ? 0.f : pEnvSt);
        const float osc2Note = base - osc1TuneSt - osc1FineCt * 0.01f + osc2RangeSt +
                               osc2FineCt * 0.01f + pEnvSt;

        osc1Freq = sdk::kNoteA4Freq * std::exp2((osc1Note - kNoteA4) / 12.f);
        const float osc2Freq = sdk::kNoteA4Freq * std::exp2((osc2Note - kNoteA4) / 12.f);
        const int stacks = unisonStacks;
        for (int s = 0; s < stacks; ++s)
        {
            const float m = stacks > 1 ? std::exp2(kUniOffsets[stacks - 1][s] * uniDetuneSt / 12.f)
                                       : 1.f;
            stack[s].osc1Inc = std::min(0.45f, osc1Freq * m * kInvSr);
            stack[s].osc2Inc = std::min(0.45f, osc2Freq * m * kInvSr);
        }
        if (osc1Wave == Osc1Wave::kNoise)
        {
            const float w = 2.f * kPi * std::min(osc1Freq, 12000.f) * kInvSr;
            const float r = 0.995f;
            noiseResA1 = 2.f * r * std::cos(w);
            noiseResA2 = r * r;
        }

        // Filter
        const float fEnv = fltEnv.tickN(kChunk);
        const float octaves = fltEnvDepth * 7.f * fEnv + lfo1 * lfo1Filter * 3.f +
                              lfo2Value * lfo2Filter * 3.f +
                              keyFollow * (currentNote - 60.f) / 12.f;
        const float fc = std::clamp(cutoffHz * std::exp2(octaves), 20.f, 19000.f);
        filterG = std::tan(kPi * std::min(fc * kInvSr, 0.45f));
        filterK = 2.0f - 1.97f * resonance;

        // Amp modulation (tremolo) and volume
        // LFO in -1..1; at full Amp depth the level dips to zero at the LFO's low point.
        const float trem = (1.f - lfo1Amp * (1.f - lfo1) * 0.5f) *
                           (1.f - lfo2Amp * (1.f - lfo2Value) * 0.5f);
        ampModPrev = ampMod;
        ampMod = volume * std::max(0.f, trem) * 0.5f;
    }

    // ---- parameters ----
    Osc1Wave osc1Wave = Osc1Wave::kSwarm;
    float osc1Ctrl1 = 0.45f;
    float osc1Ctrl2 = 0.7f;
    float osc1TuneSt = 0.f;
    float osc1FineCt = 0.f;
    Osc2Wave osc2Wave = Osc2Wave::kSaw;
    float osc2RangeSt = 0.f;
    float osc2FineCt = 0.f;
    bool osc2Sync = false;
    float crossMod = 0.f;
    bool ring = false;
    float bal1 = 1.f, bal2 = 0.f;
    float pEnvDepthSt = 0.f;
    float pEnvAttackInc = 1.f;
    float pEnvDecayChunk = 0.f;
    float pEnvDecayCoef = 0.f;
    bool pEnvTargetOsc2 = false;
    FilterType filterType = FilterType::kLp24;
    float cutoffHz = 8000.f;
    float resonance = 0.1f;
    float keyFollow = 0.5f;
    float fltEnvDepth = 0.2f;
    float volume = 1.f;
    int lfo1Wave = 0;
    float lfo1RateHzFree = 5.f;
    int lfo1SyncIdx = 0;
    float lfo1FadeInc = 1.f;
    float lfo1PitchSt = 0.f;
    float lfo1Filter = 0.f;
    float lfo1Amp = 0.f;
    float lfo2RateHz = 0.3f;
    float lfo2PitchSt = 0.f;
    float lfo2Filter = 0.f;
    float lfo2Amp = 0.f;
    int unisonStacks = 1;
    float uniDetuneSt = 0.2f;
    float glideSec = 0.f;
    float glideChunk = 0.f;
    float bendRange = 2.f;
    bool toneOn = false;
    float toneLo = 1.f, toneHi = 1.f;

    // ---- state ----
    Adsr ampEnv;
    Adsr fltEnv;
    std::array<Stack, kMaxStacks> stack{};
    std::array<Svf, 4> filters{};
    std::array<float, 2> hpState{};
    float toneLp[2] = { 0.f, 0.f };
    float fbPrev[2] = { 0.f, 0.f };
    std::array<float, kMaxStacks> fbPrevStack{};
    float filterG = 0.5f;
    float filterK = 1.4f;
    float osc1Freq = 440.f;
    float noiseResA1 = 0.f, noiseResA2 = 0.f;
    float pEnvLevel = 0.f;
    bool pEnvAttacking = false;
    float lfo1Phase = 0.f;
    float lfo1Hold = 0.f;
    float lfo1FadeLevel = 1.f;
    float lfo2Phase = 0.f;
    float lfo2Value = 0.f;
    float currentNote = 60.f;
    float targetNote = 60.f;
    float ampMod = 0.5f;
    float ampModPrev = 0.5f;
    float ampModNow = 0.5f;
    float ampModStep = 0.f;
    uint32_t rng = 1;
    uint32_t noteAge = 0;

};

// ---------------------------------------------------------------------------------------------
// Metadata (parameters, editor layout, macros)
// ---------------------------------------------------------------------------------------------

using PH = sdk::ParamHelper<SwarmSynthVoice>;
using sdk::createCentsFormatter;
using sdk::createFrequencyFormatter;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using Curve = Patch::Metadata::Param::Curve;

template<size_t N>
auto enumFormatter(const std::array<const char*, N>& names)
{
    return [&names](const Patch&, Patch::paramvalue_t v) { return nameAt(names, v); };
}

Patch::Metadata::Param enumParam(const char* name, int count, int def, tiny::optional<uint8_t, 0xff> cc,
                                 std::function<std::string(const Patch&, Patch::paramvalue_t)> fmtr)
{
    return Patch::Metadata::Param{
        .displayName = name,
        .defaultValue = static_cast<float>(def),
        .minValue = 0,
        .maxValue = static_cast<Patch::paramvalue_short_t>(count - 1),
        .isEnum = true,
        .midiCC = cc,
        .valueFormatter = std::move(fmtr),
    };
}

Patch::Metadata::Param percentParam(const char* name, float def, float min, float max,
                                    tiny::optional<uint8_t, 0xff> cc = std::nullopt)
{
    return Patch::Metadata::Param{
        .displayName = name,
        .defaultValue = def,
        .minValue = static_cast<Patch::paramvalue_short_t>(min),
        .maxValue = static_cast<Patch::paramvalue_short_t>(max),
        .midiCC = cc,
        .valueFormatter = createPercentFormatter(),
    };
}

Patch::Metadata::Param timeParam(const char* name, float def, float max,
                                 tiny::optional<uint8_t, 0xff> cc = std::nullopt)
{
    return Patch::Metadata::Param{
        .displayName = name,
        .defaultValue = def,
        .minValue = 0,
        .maxValue = static_cast<Patch::paramvalue_short_t>(max),
        .editCurve = Curve::kExponentialSteep,
        .midiCC = cc,
        .valueFormatter = createTimeFormatter(),
    };
}

// Ctrl 1 / Ctrl 2 show what they do for the selected Osc 1 wave, e.g. "Detune 45 %".
auto ctrlFormatter(const std::array<const char*, 6>& names)
{
    return [&names](const Patch& patch, Patch::paramvalue_t value)
    {
        const auto wave = patch.getParamValue(*SwParamId::kOsc1Wave);
        const int idx = wave ? std::clamp<int>(static_cast<int>(std::lround(*wave)), 0, 5) : 0;
        if (idx == static_cast<int>(Osc1Wave::kFeedback) && &names == &kCtrl2Names)
        {
            return fmt::format("Ratio {:.1f}", 1.0f + std::round(value * 6.f) * 0.5f);
        }
        return fmt::format("{} {:.0f} %", names[idx], value * 100.0f);
    };
}

void SwarmSynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<SwParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<SwParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    const auto cc = [](MidiCCs c, int off = 0) -> tiny::optional<uint8_t, 0xff>
    { return static_cast<uint8_t>(*c + off); };

    // ---- Oscillator 1 ----
    h.addParam(*SwParamId::kOsc1Wave,
               enumParam("Wave", kOsc1WaveNames.size(), 0, cc(MidiCCs::kOscParam0),
                         enumFormatter(kOsc1WaveNames)),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.osc1Wave = static_cast<Osc1Wave>(enumIdx(x, kOsc1WaveNames.size() - 1)); });
    h.addParam(*SwParamId::kOsc1Ctrl1,
               { .displayName = "Ctrl 1", .defaultValue = 0.45f, .minValue = 0, .maxValue = 1,
                 .midiCC = cc(MidiCCs::kOscParam0, 1), .valueFormatter = ctrlFormatter(kCtrl1Names) },
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc1Ctrl1 = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*SwParamId::kOsc1Ctrl2,
               { .displayName = "Ctrl 2", .defaultValue = 0.7f, .minValue = 0, .maxValue = 1,
                 .midiCC = cc(MidiCCs::kOscParam0, 2), .valueFormatter = ctrlFormatter(kCtrl2Names) },
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc1Ctrl2 = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*SwParamId::kOsc1Tune,
               { .displayName = "Tune", .defaultValue = 0.f, .minValue = -24, .maxValue = 24,
                 .midiCC = cc(MidiCCs::kOscParam0, 3), .valueFormatter = createSemitoneFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc1TuneSt = std::round(*x); });
    h.addParam(*SwParamId::kOsc1Fine,
               { .displayName = "Fine", .defaultValue = 0.f, .minValue = -100, .maxValue = 100,
                 .midiCC = cc(MidiCCs::kOscParam0, 4), .valueFormatter = createCentsFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc1FineCt = *x; });

    // ---- Oscillator 2 ----
    h.addParam(*SwParamId::kOsc2Wave,
               enumParam("Wave", kOsc2WaveNames.size(), 0, cc(MidiCCs::kOscParam0, 5),
                         enumFormatter(kOsc2WaveNames)),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.osc2Wave = static_cast<Osc2Wave>(enumIdx(x, kOsc2WaveNames.size() - 1)); });
    h.addParam(*SwParamId::kOsc2Range,
               { .displayName = "Range", .defaultValue = 0.f, .minValue = -24, .maxValue = 24,
                 .midiCC = cc(MidiCCs::kOscParam0, 6), .valueFormatter = createSemitoneFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc2RangeSt = std::round(*x); });
    h.addParam(*SwParamId::kOsc2Fine,
               { .displayName = "Fine", .defaultValue = 0.f, .minValue = -100, .maxValue = 100,
                 .midiCC = cc(MidiCCs::kOscParam0, 7), .valueFormatter = createCentsFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc2FineCt = *x; });
    h.addParam(*SwParamId::kOsc2Sync,
               enumParam("Sync", 2, 0, cc(MidiCCs::kOscParam0, 8), enumFormatter(kOffOnNames)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.osc2Sync = enumIdx(x, 1) == 1; });
    h.addParam(*SwParamId::kCrossMod,
               percentParam("Cross Mod", 0.f, 0, 1, cc(MidiCCs::kOscParam0, 9)),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.crossMod = std::clamp(*x, 0.f, 1.f) * std::clamp(*x, 0.f, 1.f) * 2.f; });
    h.addParam(*SwParamId::kRing,
               enumParam("Ring", 2, 0, cc(MidiCCs::kOscParam0, 10), enumFormatter(kOffOnNames)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.ring = enumIdx(x, 1) == 1; });

    // ---- Mixer (balance + pitch envelope) ----
    h.addParam(*SwParamId::kBalance,
               { .displayName = "Balance", .defaultValue = 0.f, .minValue = 0, .maxValue = 1,
                 .midiCC = cc(MidiCCs::kOscParam0, 11),
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t x)
                 { return fmt::format("{:.0f} / {:.0f}", (1.f - x) * 100.f, x * 100.f); } },
               [](auto& v, Patch::optional_paramvalue_t x)
               {
                   const float b = std::clamp(*x, 0.f, 1.f);
                   v.bal1 = std::min(1.f, 2.f * (1.f - b));
                   v.bal2 = std::min(1.f, 2.f * b) * 0.8f;
               });
    h.addParam(*SwParamId::kPEnvDepth,
               { .displayName = "P.Env Depth", .defaultValue = 0.f, .minValue = -48, .maxValue = 48,
                 .valueFormatter = createSemitoneFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.pEnvDepthSt = *x; });
    h.addParam(*SwParamId::kPEnvAttack, timeParam("P.Env Attack", 0.f, 5),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.pEnvAttackInc = *x <= 0.0005f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*SwParamId::kPEnvDecay, timeParam("P.Env Decay", 0.2f, 5),
               [](auto& v, Patch::optional_paramvalue_t x)
               {
                   v.pEnvDecayCoef = timeToCoef(*x);
                   v.pEnvDecayChunk = std::pow(v.pEnvDecayCoef, static_cast<float>(kChunk));
               });
    h.addParam(*SwParamId::kPEnvTarget,
               enumParam("P.Env Target", 2, 0, std::nullopt, enumFormatter(kPEnvTargetNames)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.pEnvTargetOsc2 = enumIdx(x, 1) == 1; });

    // ---- Filter ----
    h.addParam(*SwParamId::kFltType,
               enumParam("Type", kFilterNames.size(), 0, cc(MidiCCs::kFilterType),
                         enumFormatter(kFilterNames)),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.filterType = static_cast<FilterType>(enumIdx(x, kFilterNames.size() - 1)); });
    h.addParam(*SwParamId::kCutoff,
               { .displayName = "Cutoff", .defaultValue = 8000.f, .minValue = 20, .maxValue = 18000,
                 .editCurve = Curve::kExponential, .midiCC = cc(MidiCCs::kFilterCutoff),
                 .valueFormatter = createFrequencyFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.cutoffHz = std::clamp(*x, 20.f, 18000.f); });
    h.addParam(*SwParamId::kReso, percentParam("Resonance", 0.1f, 0, 1, cc(MidiCCs::kFilterResonance)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.resonance = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*SwParamId::kKeyFollow, percentParam("Key Follow", 0.5f, 0, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.keyFollow = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*SwParamId::kFltEnvDepth,
               percentParam("Env Depth", 0.2f, -1, 1, cc(MidiCCs::kFilterEnvAmount)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.fltEnvDepth = std::clamp(*x, -1.f, 1.f); });

    // ---- Filter envelope ----
    h.addParam(*SwParamId::kFEnvAttack, timeParam("Attack", 0.003f, 10, cc(MidiCCs::kFilterEnvAttack)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.fltEnv.setAttack(*x); });
    h.addParam(*SwParamId::kFEnvDecay, timeParam("Decay", 0.5f, 10, cc(MidiCCs::kFilterEnvDecay)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.fltEnv.setDecay(*x); });
    h.addParam(*SwParamId::kFEnvSustain, percentParam("Sustain", 0.3f, 0, 1, cc(MidiCCs::kFilterEnvSustain)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.fltEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*SwParamId::kFEnvRelease, timeParam("Release", 0.4f, 10, cc(MidiCCs::kFilterEnvRelease)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.fltEnv.setRelease(*x); });

    // ---- Amp envelope ----
    h.addParam(*SwParamId::kAmpAttack, timeParam("Attack", 0.003f, 10, cc(MidiCCs::kAmpEnvAttack)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.ampEnv.setAttack(*x); });
    h.addParam(*SwParamId::kAmpDecay, timeParam("Decay", 0.4f, 10, cc(MidiCCs::kAmpEnvDecay)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.ampEnv.setDecay(*x); });
    h.addParam(*SwParamId::kAmpSustain, percentParam("Sustain", 0.8f, 0, 1, cc(MidiCCs::kAmpEnvSustain)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.ampEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*SwParamId::kAmpRelease, timeParam("Release", 0.35f, 10, cc(MidiCCs::kAmpEnvRelease)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.ampEnv.setRelease(*x); });
    h.addParam(*SwParamId::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.volume = std::max(0.f, *x); });

    // ---- LFO 1 ----
    h.addParam(*SwParamId::kLfo1Wave,
               enumParam("Wave", kLfoWaveNames.size(), 0, std::nullopt, enumFormatter(kLfoWaveNames)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo1Wave = enumIdx(x, kLfoWaveNames.size() - 1); });
    h.addParam(*SwParamId::kLfo1Rate,
               { .displayName = "Rate", .defaultValue = 5.f, .minValue = 0.05f, .maxValue = 30,
                 .editCurve = Curve::kExponential, .midiCC = cc(MidiCCs::kLfo1Frequency),
                 .valueFormatter = createFrequencyFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo1RateHzFree = std::max(0.01f, *x); });
    h.addParam(*SwParamId::kLfo1Sync,
               enumParam("Tempo Sync", kLfoSyncNames.size(), 0, std::nullopt, enumFormatter(kLfoSyncNames)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo1SyncIdx = enumIdx(x, kLfoSyncNames.size() - 1); });
    h.addParam(*SwParamId::kLfo1Fade, timeParam("Fade In", 0.f, 5),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.lfo1FadeInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*SwParamId::kLfo1Pitch, percentParam("Pitch", 0.f, 0, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo1PitchSt = *x * *x * 12.f; });
    h.addParam(*SwParamId::kLfo1Filter, percentParam("Filter", 0.f, -1, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo1Filter = std::clamp(*x, -1.f, 1.f); });
    h.addParam(*SwParamId::kLfo1Amp, percentParam("Amp", 0.f, 0, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo1Amp = std::clamp(*x, 0.f, 1.f); });

    // ---- LFO 2 ----
    h.addParam(*SwParamId::kLfo2Rate,
               { .displayName = "Rate", .defaultValue = 0.3f, .minValue = 0.05f, .maxValue = 30,
                 .editCurve = Curve::kExponential, .midiCC = cc(MidiCCs::kLfo2Frequency),
                 .valueFormatter = createFrequencyFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo2RateHz = std::max(0.01f, *x); });
    h.addParam(*SwParamId::kLfo2Pitch, percentParam("Pitch", 0.f, 0, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo2PitchSt = *x * *x * 12.f; });
    h.addParam(*SwParamId::kLfo2Filter, percentParam("Filter", 0.f, -1, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo2Filter = std::clamp(*x, -1.f, 1.f); });
    h.addParam(*SwParamId::kLfo2Amp, percentParam("Amp", 0.f, 0, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.lfo2Amp = std::clamp(*x, 0.f, 1.f); });

    // ---- Voice ----
    h.addParam(*SwParamId::kPlayMode,
               enumParam("Play Mode", kPlayModeNames.size(), 0, std::nullopt, enumFormatter(kPlayModeNames)),
               [](auto& v, Patch::optional_paramvalue_t x)
               { v.playMode = enumIdx(x, 1) == 1 ? PlayMode::kLegato : PlayMode::kAlways; });
    h.addParam(*SwParamId::kUnison,
               enumParam("Unison", kUnisonNames.size(), 0, std::nullopt, enumFormatter(kUnisonNames)),
               [](auto& v, Patch::optional_paramvalue_t x) { v.unisonStacks = enumIdx(x, 3) + 1; });
    h.addParam(*SwParamId::kUniDetune, percentParam("Unison Detune", 0.25f, 0, 1),
               [](auto& v, Patch::optional_paramvalue_t x) { v.uniDetuneSt = *x * *x * 0.8f; });
    h.addParam(*SwParamId::kGlide, timeParam("Glide", 0.f, 5),
               [](auto& v, Patch::optional_paramvalue_t x)
               {
                   v.glideSec = *x;
                   v.glideChunk = *x <= 0.001f ? 0.f : std::exp(-4.6f * kChunk / (*x * kSr));
               });
    h.addParam(*SwParamId::kBendRange,
               { .displayName = "Bend Range", .defaultValue = 2.f, .minValue = 1, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](auto& v, Patch::optional_paramvalue_t x) { v.bendRange = std::round(*x); });
    h.addParam(*SwParamId::kTone,
               { .displayName = "Tone", .defaultValue = 0.f, .minValue = -6, .maxValue = 6,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t x)
                 { return fmt::format("{:+.1f} dB", x); } },
               [](auto& v, Patch::optional_paramvalue_t x)
               {
                   const float db = std::clamp(*x, -6.f, 6.f);
                   v.toneOn = std::fabs(db) > 0.05f;
                   v.toneHi = sdk::dbToAmplitude(db);
                   v.toneLo = sdk::dbToAmplitude(-db);
               });

    // ---- Layout: 9 sections (the grid holds 16 cells, 7 go to macros) ----
    auto el = [](SwParamId id) { return E{ .type = E::Type::kParam, .id = *id }; };
    metadata.layoutFlat = Patch::Metadata::EditorLayout{
        .sections = {
          { .name = "Oscillator 1", .shortName = "Osc 1",
            .elements = { el(SwParamId::kOsc1Wave), el(SwParamId::kOsc1Ctrl1), el(SwParamId::kOsc1Ctrl2),
                          el(SwParamId::kOsc1Tune), el(SwParamId::kOsc1Fine) } },
          { .name = "Oscillator 2", .shortName = "Osc 2",
            .elements = { el(SwParamId::kOsc2Wave), el(SwParamId::kOsc2Range), el(SwParamId::kOsc2Fine),
                          el(SwParamId::kOsc2Sync), el(SwParamId::kCrossMod), el(SwParamId::kRing) } },
          { .name = "Mixer", .shortName = "Mixer",
            .elements = { el(SwParamId::kBalance), el(SwParamId::kPEnvDepth), el(SwParamId::kPEnvAttack),
                          el(SwParamId::kPEnvDecay), el(SwParamId::kPEnvTarget) } },
          { .name = "Filter", .shortName = "Filter",
            .elements = { el(SwParamId::kFltType), el(SwParamId::kCutoff), el(SwParamId::kReso),
                          el(SwParamId::kKeyFollow), el(SwParamId::kFltEnvDepth) } },
          { .name = "Filter Envelope", .shortName = "F.Env",
            .elements = { el(SwParamId::kFEnvAttack), el(SwParamId::kFEnvDecay),
                          el(SwParamId::kFEnvSustain), el(SwParamId::kFEnvRelease) } },
          { .name = "Amp Envelope", .shortName = "Amp",
            .elements = { el(SwParamId::kAmpAttack), el(SwParamId::kAmpDecay), el(SwParamId::kAmpSustain),
                          el(SwParamId::kAmpRelease), el(SwParamId::kVolume) } },
          { .name = "LFO 1", .shortName = "LFO 1",
            .elements = { el(SwParamId::kLfo1Wave), el(SwParamId::kLfo1Rate), el(SwParamId::kLfo1Sync),
                          el(SwParamId::kLfo1Fade), el(SwParamId::kLfo1Pitch), el(SwParamId::kLfo1Filter),
                          el(SwParamId::kLfo1Amp) } },
          { .name = "LFO 2", .shortName = "LFO 2",
            .elements = { el(SwParamId::kLfo2Rate), el(SwParamId::kLfo2Pitch), el(SwParamId::kLfo2Filter),
                          el(SwParamId::kLfo2Amp) } },
          { .name = "Voice", .shortName = "Voice",
            .elements = { el(SwParamId::kPlayMode), el(SwParamId::kUnison), el(SwParamId::kUniDetune),
                          el(SwParamId::kGlide), el(SwParamId::kBendRange), el(SwParamId::kTone) } },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        macros[0] = Patch::Metadata::Macro{ .displayName = "Cutoff",
                                            .modifiers = { { *SwParamId::kCutoff, 1.0f } },
                                            .bipolar = true };
        macros[1] = Patch::Metadata::Macro{ .displayName = "Resonance",
                                            .modifiers = { { *SwParamId::kReso, 1.0f } },
                                            .bipolar = true };
        macros[2] = Patch::Metadata::Macro{ .displayName = "Detune",
                                            .modifiers = { { *SwParamId::kOsc1Ctrl1, 1.0f } },
                                            .bipolar = true };
        macros[3] = Patch::Metadata::Macro{ .displayName = "Env",
                                            .modifiers = { { *SwParamId::kFltEnvDepth, 0.5f } },
                                            .bipolar = true };
        macros[4] = Patch::Metadata::Macro{ .displayName = "LFO",
                                            .modifiers = { { *SwParamId::kLfo1Rate, 1.0f } },
                                            .bipolar = true };
        macros[5] = Patch::Metadata::Macro{ .displayName = "Release",
                                            .modifiers = { { *SwParamId::kAmpRelease, 0.6f },
                                                           { *SwParamId::kFEnvRelease, 0.6f } },
                                            .bipolar = true };
        macros[*Patch::SystemMacroId::kVelocity].modifiers = {
            { *SwParamId::kVolume, 1.0f },
        };
    };

    metadata.instrumentTypeId = kSwarmSynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Factory presets
// ---------------------------------------------------------------------------------------------
namespace
{
using P = SwParamId;
#define SV(id, v) SwarmPresetValue{ *P::id, static_cast<float>(v) }

constexpr SwarmPresetValue kSwarmLead[] = {
    SV(kOsc1Ctrl1, 0.679), SV(kOsc1Ctrl2, 0.75), SV(kCutoff, 5200), SV(kReso, 0.15), SV(kFltEnvDepth, 0.25),
    SV(kFEnvDecay, 0.6), SV(kAmpAttack, 0.004), SV(kAmpDecay, 0.3), SV(kAmpSustain, 0.9),
    SV(kAmpRelease, 0.3), SV(kUnison, 1), SV(kUniDetune, 0.2), SV(kLfo1Pitch, 0.08), SV(kLfo1Fade, 0.6),
    SV(kLfo1Rate, 5.5),
};
constexpr SwarmPresetValue kTrancePad[] = {
    SV(kOsc1Ctrl1, 0.73), SV(kOsc1Ctrl2, 0.85), SV(kCutoff, 2200), SV(kReso, 0.12), SV(kFltEnvDepth, 0.3),
    SV(kFEnvAttack, 1.5), SV(kFEnvDecay, 2.0), SV(kFEnvSustain, 0.5), SV(kFEnvRelease, 2.0),
    SV(kAmpAttack, 0.8), SV(kAmpSustain, 1.0), SV(kAmpRelease, 2.2), SV(kLfo2Rate, 0.18),
    SV(kLfo2Filter, 0.12), SV(kTone, 1.5),
};
constexpr SwarmPresetValue kPluckStack[] = {
    SV(kOsc1Ctrl1, 0.571), SV(kOsc1Ctrl2, 0.6), SV(kCutoff, 900), SV(kReso, 0.25), SV(kFltEnvDepth, 0.6),
    SV(kFEnvAttack, 0.0), SV(kFEnvDecay, 0.4), SV(kFEnvSustain, 0.0), SV(kFEnvRelease, 0.3),
    SV(kAmpAttack, 0.0), SV(kAmpDecay, 0.6), SV(kAmpSustain, 0.0), SV(kAmpRelease, 0.35),
};
constexpr SwarmPresetValue kGateChords[] = {
    SV(kOsc1Ctrl1, 0.627), SV(kOsc1Ctrl2, 0.7), SV(kFltType, 1), SV(kCutoff, 3200), SV(kReso, 0.2),
    SV(kFltEnvDepth, 0.1), SV(kAmpAttack, 0.002), SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.12),
    SV(kLfo1Wave, 2), SV(kLfo1Sync, 1), SV(kLfo1Amp, 1.0),
};
constexpr SwarmPresetValue kSyncLead[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 1.0), SV(kOsc1Ctrl2, 0.0), SV(kOsc2Wave, 0), SV(kOsc2Range, 12),
    SV(kOsc2Sync, 1), SV(kBalance, 0.6), SV(kPEnvDepth, 24), SV(kPEnvDecay, 0.35), SV(kPEnvTarget, 1),
    SV(kCutoff, 7000), SV(kReso, 0.1), SV(kFltEnvDepth, 0.15), SV(kAmpSustain, 0.9), SV(kAmpRelease, 0.2),
    SV(kPlayMode, 1), SV(kGlide, 0.06), SV(kLfo1Pitch, 0.1), SV(kLfo1Fade, 0.5),
};
constexpr SwarmPresetValue kHollowPulse[] = {
    SV(kOsc1Wave, 2), SV(kOsc1Ctrl1, 0.2), SV(kOsc1Ctrl2, 0.6), SV(kLfo2Rate, 0.7), SV(kFltType, 1),
    SV(kCutoff, 1800), SV(kReso, 0.3), SV(kFltEnvDepth, 0.3), SV(kFEnvDecay, 0.8), SV(kAmpAttack, 0.05),
    SV(kAmpSustain, 0.85), SV(kAmpRelease, 0.6),
};
constexpr SwarmPresetValue kFatBass[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 0.8), SV(kOsc1Ctrl2, 0.7), SV(kOsc2Wave, 1), SV(kOsc2Range, -12),
    SV(kBalance, 0.35), SV(kCutoff, 500), SV(kReso, 0.35), SV(kFltEnvDepth, 0.55), SV(kKeyFollow, 0.3),
    SV(kFEnvAttack, 0.0), SV(kFEnvDecay, 0.3), SV(kFEnvSustain, 0.1), SV(kAmpAttack, 0.0),
    SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.1), SV(kPlayMode, 1), SV(kGlide, 0.03),
};
constexpr SwarmPresetValue kAcidFeedback[] = {
    SV(kOsc1Wave, 4), SV(kOsc1Ctrl1, 0.65), SV(kOsc1Ctrl2, 0.0), SV(kCutoff, 700), SV(kReso, 0.72),
    SV(kFltEnvDepth, 0.6), SV(kFEnvAttack, 0.0), SV(kFEnvDecay, 0.2), SV(kFEnvSustain, 0.0),
    SV(kAmpAttack, 0.0), SV(kAmpSustain, 0.9), SV(kAmpRelease, 0.08), SV(kPlayMode, 1), SV(kGlide, 0.05),
};
constexpr SwarmPresetValue kGlassBell[] = {
    SV(kOsc1Wave, 3), SV(kOsc1Ctrl1, 0.05), SV(kOsc1Ctrl2, 0.55), SV(kOsc2Wave, 2), SV(kOsc2Range, 19),
    SV(kRing, 1), SV(kBalance, 0.45), SV(kFltType, 1), SV(kCutoff, 9000), SV(kFltEnvDepth, 0.0),
    SV(kAmpAttack, 0.0), SV(kAmpDecay, 1.4), SV(kAmpSustain, 0.0), SV(kAmpRelease, 1.2),
    SV(kLfo2Rate, 4.0), SV(kLfo2Pitch, 0.03), SV(kVolume, 0.6),
};
constexpr SwarmPresetValue kNoiseWind[] = {
    SV(kOsc1Wave, 5), SV(kOsc1Ctrl1, 0.5), SV(kOsc1Ctrl2, 0.8), SV(kFltType, 2), SV(kCutoff, 1200),
    SV(kReso, 0.6), SV(kKeyFollow, 1.0), SV(kFltEnvDepth, 0.0), SV(kLfo1Filter, 0.5), SV(kLfo1Rate, 0.15),
    SV(kAmpAttack, 1.0), SV(kAmpSustain, 1.0), SV(kAmpRelease, 2.0), SV(kVolume, 0.5),
};
constexpr SwarmPresetValue kMegaUnison[] = {
    SV(kOsc1Ctrl1, 0.91), SV(kOsc1Ctrl2, 0.85), SV(kCutoff, 6500), SV(kReso, 0.1), SV(kFltEnvDepth, 0.15),
    SV(kAmpAttack, 0.01), SV(kAmpSustain, 0.95), SV(kAmpRelease, 0.5), SV(kUnison, 3), SV(kUniDetune, 0.35),
    SV(kPlayMode, 1), SV(kGlide, 0.04),
};
constexpr SwarmPresetValue kCrossGrowl[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 1.0), SV(kOsc1Ctrl2, 0.2), SV(kOsc2Wave, 0), SV(kOsc2Range, -5),
    SV(kCrossMod, 0.45), SV(kBalance, 0.3), SV(kCutoff, 1400), SV(kReso, 0.4), SV(kFltEnvDepth, 0.4),
    SV(kFEnvDecay, 0.4), SV(kFEnvSustain, 0.2), SV(kLfo1Filter, 0.3), SV(kLfo1Rate, 3.0),
    SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.15),
};

// ---- second batch ----
constexpr SwarmPresetValue kSuperChords[] = {
    SV(kOsc1Ctrl1, 0.779), SV(kOsc1Ctrl2, 0.8), SV(kCutoff, 4500), SV(kReso, 0.1), SV(kFltEnvDepth, 0.2), SV(kFEnvDecay, 0.5),
    SV(kAmpAttack, 0.005), SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.4), SV(kVolume, 0.8),
};
constexpr SwarmPresetValue kDreamPad[] = {
    SV(kOsc1Ctrl1, 0.493), SV(kOsc1Ctrl2, 0.9), SV(kCutoff, 1800), SV(kReso, 0.15), SV(kFltEnvDepth, 0.25),
    SV(kFEnvAttack, 2.0), SV(kFEnvDecay, 3.0), SV(kFEnvSustain, 0.5), SV(kFEnvRelease, 2.5),
    SV(kAmpAttack, 1.2), SV(kAmpSustain, 1.0), SV(kAmpRelease, 2.5), SV(kLfo2Rate, 0.12), SV(kLfo2Filter, 0.15), SV(kVolume, 0.85),
};
constexpr SwarmPresetValue kRaveStab[] = {
    SV(kOsc1Ctrl1, 0.73), SV(kOsc1Ctrl2, 0.75), SV(kCutoff, 1200), SV(kReso, 0.25), SV(kFltEnvDepth, 0.7),
    SV(kFEnvAttack, 0.0), SV(kFEnvDecay, 0.25), SV(kFEnvSustain, 0.0), SV(kAmpAttack, 0.0), SV(kAmpDecay, 0.4),
    SV(kAmpSustain, 0.0), SV(kAmpRelease, 0.25),
    SV(kVolume, 0.75),
};
constexpr SwarmPresetValue kSawBrass[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 0.8), SV(kOsc1Ctrl2, 0.0), SV(kOsc2Wave, 0), SV(kOsc2Fine, 8), SV(kBalance, 0.5),
    SV(kCutoff, 900), SV(kReso, 0.1), SV(kFltEnvDepth, 0.6), SV(kFEnvAttack, 0.08), SV(kFEnvDecay, 0.6), SV(kFEnvSustain, 0.5),
    SV(kAmpAttack, 0.05), SV(kAmpSustain, 0.9), SV(kAmpRelease, 0.3), SV(kLfo1Pitch, 0.05), SV(kLfo1Fade, 0.8),
};
constexpr SwarmPresetValue kSquareLead[] = {
    SV(kOsc1Wave, 2), SV(kOsc1Ctrl1, 0.5), SV(kOsc1Ctrl2, 0.0), SV(kCutoff, 5000), SV(kReso, 0.15), SV(kFltEnvDepth, 0.2),
    SV(kAmpSustain, 0.9), SV(kAmpRelease, 0.2), SV(kPlayMode, 1), SV(kGlide, 0.05),
    SV(kLfo1Pitch, 0.08), SV(kLfo1Fade, 0.5), SV(kLfo1Rate, 5.5),
};
constexpr SwarmPresetValue kPwmStrings[] = {
    SV(kOsc1Wave, 2), SV(kOsc1Ctrl1, 0.4), SV(kOsc1Ctrl2, 0.7), SV(kLfo2Rate, 0.5), SV(kFltType, 1), SV(kCutoff, 2500),
    SV(kReso, 0.1), SV(kFltEnvDepth, 0.1), SV(kAmpAttack, 0.4), SV(kAmpSustain, 1.0), SV(kAmpRelease, 1.2),
};
constexpr SwarmPresetValue kReeseBass[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 0.8), SV(kOsc1Ctrl2, 0.0), SV(kOsc1Tune, -12), SV(kOsc2Wave, 0), SV(kOsc2Range, -12),
    SV(kOsc2Fine, 15), SV(kBalance, 0.5), SV(kCutoff, 600), SV(kReso, 0.2), SV(kFltEnvDepth, 0.2), SV(kKeyFollow, 0.3),
    SV(kAmpAttack, 0.0), SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.1), SV(kPlayMode, 1), SV(kGlide, 0.04),
    SV(kVolume, 0.6),
};
constexpr SwarmPresetValue kSubBass[] = {
    SV(kOsc1Wave, 3), SV(kOsc1Ctrl1, 0.0), SV(kOsc1Ctrl2, 0.0), SV(kOsc1Tune, -12), SV(kCutoff, 400), SV(kReso, 0.0),
    SV(kFltEnvDepth, 0.1), SV(kAmpAttack, 0.002), SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.1), SV(kPlayMode, 1), SV(kVolume, 1.3),
};
constexpr SwarmPresetValue kWobbleBass[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 0.8), SV(kOsc1Ctrl2, 0.6), SV(kOsc1Tune, -12), SV(kCutoff, 500), SV(kReso, 0.5),
    SV(kFltEnvDepth, 0.0), SV(kLfo1Wave, 0), SV(kLfo1Sync, 2), SV(kLfo1Filter, 0.8),
    SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.1), SV(kPlayMode, 1),
};
constexpr SwarmPresetValue kSyncSweep[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 1.0), SV(kOsc1Ctrl2, 0.0), SV(kOsc2Wave, 0), SV(kOsc2Range, 7), SV(kOsc2Sync, 1),
    SV(kBalance, 0.65), SV(kPEnvDepth, 36), SV(kPEnvDecay, 1.5), SV(kPEnvTarget, 1), SV(kCutoff, 6000), SV(kFltEnvDepth, 0.1),
    SV(kAmpSustain, 0.9), SV(kAmpRelease, 0.4),
};
constexpr SwarmPresetValue kUnisonLead[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 0.9), SV(kOsc1Ctrl2, 0.3), SV(kCutoff, 7000), SV(kReso, 0.1), SV(kFltEnvDepth, 0.15),
    SV(kAmpSustain, 0.95), SV(kAmpRelease, 0.3), SV(kUnison, 2), SV(kUniDetune, 0.3), SV(kPlayMode, 1), SV(kGlide, 0.05),
    SV(kLfo1Pitch, 0.07), SV(kLfo1Fade, 0.7), SV(kVolume, 0.8),
};
constexpr SwarmPresetValue kFeedbackLead[] = {
    SV(kOsc1Wave, 4), SV(kOsc1Ctrl1, 0.5), SV(kOsc1Ctrl2, 0.5), SV(kCutoff, 4000), SV(kReso, 0.2), SV(kFltEnvDepth, 0.3),
    SV(kFEnvDecay, 0.5), SV(kAmpSustain, 0.9), SV(kAmpRelease, 0.25), SV(kPlayMode, 1), SV(kGlide, 0.04),
};
constexpr SwarmPresetValue kNoiseSweep[] = {
    SV(kOsc1Wave, 5), SV(kOsc1Ctrl1, 0.7), SV(kOsc1Ctrl2, 0.5), SV(kFltType, 2), SV(kCutoff, 800), SV(kReso, 0.7),
    SV(kFltEnvDepth, 0.0), SV(kLfo1Filter, 0.9), SV(kLfo1Rate, 0.2), SV(kAmpAttack, 2.0), SV(kAmpSustain, 1.0),
    SV(kAmpRelease, 3.0), SV(kVolume, 0.5),
};
constexpr SwarmPresetValue kRingBell[] = {
    SV(kOsc1Wave, 3), SV(kOsc1Ctrl1, 0.0), SV(kOsc1Ctrl2, 0.3), SV(kOsc2Wave, 2), SV(kOsc2Range, 24), SV(kOsc2Fine, 14),
    SV(kRing, 1), SV(kBalance, 0.5), SV(kFltType, 1), SV(kCutoff, 10000), SV(kFltEnvDepth, 0.0),
    SV(kAmpAttack, 0.0), SV(kAmpDecay, 2.0), SV(kAmpSustain, 0.0), SV(kAmpRelease, 1.6), SV(kVolume, 0.6),
};
constexpr SwarmPresetValue kPulsePluck[] = {
    SV(kOsc1Wave, 2), SV(kOsc1Ctrl1, 0.3), SV(kOsc1Ctrl2, 0.0), SV(kCutoff, 800), SV(kReso, 0.3), SV(kFltEnvDepth, 0.7),
    SV(kFEnvAttack, 0.0), SV(kFEnvDecay, 0.2), SV(kFEnvSustain, 0.0), SV(kAmpAttack, 0.0), SV(kAmpDecay, 0.4),
    SV(kAmpSustain, 0.0), SV(kAmpRelease, 0.3),
};
constexpr SwarmPresetValue kDriftOrgan[] = {
    SV(kOsc1Wave, 3), SV(kOsc1Ctrl1, 0.3), SV(kOsc1Ctrl2, 0.0), SV(kOsc2Wave, 2), SV(kOsc2Range, 12), SV(kBalance, 0.4),
    SV(kFltType, 1), SV(kCutoff, 6000), SV(kFltEnvDepth, 0.0), SV(kAmpAttack, 0.005), SV(kAmpSustain, 1.0),
    SV(kAmpRelease, 0.1), SV(kLfo1Amp, 0.12), SV(kLfo1Rate, 6.5),
    SV(kVolume, 0.45),
};
constexpr SwarmPresetValue kSyncBass[] = {
    SV(kOsc1Wave, 1), SV(kOsc1Ctrl1, 1.0), SV(kOsc1Ctrl2, 0.0), SV(kOsc1Tune, -12), SV(kOsc2Wave, 0), SV(kOsc2Range, 7),
    SV(kOsc2Sync, 1), SV(kBalance, 0.7), SV(kPEnvDepth, 12), SV(kPEnvDecay, 0.15), SV(kPEnvTarget, 1),
    SV(kCutoff, 1500), SV(kReso, 0.2), SV(kFltEnvDepth, 0.4), SV(kFEnvDecay, 0.25), SV(kFEnvSustain, 0.2),
    SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.1), SV(kPlayMode, 1),
};
constexpr SwarmPresetValue kSlowSweepPad[] = {
    SV(kOsc1Ctrl1, 0.679), SV(kOsc1Ctrl2, 0.8), SV(kCutoff, 600), SV(kReso, 0.35), SV(kFltEnvDepth, 0.6),
    SV(kFEnvAttack, 3.0), SV(kFEnvDecay, 4.0), SV(kFEnvSustain, 0.6), SV(kFEnvRelease, 3.0),
    SV(kAmpAttack, 1.5), SV(kAmpSustain, 1.0), SV(kAmpRelease, 3.0), SV(kVolume, 0.85),
};
constexpr SwarmPresetValue kTranceGate[] = {
    SV(kOsc1Ctrl1, 0.779), SV(kOsc1Ctrl2, 0.85), SV(kCutoff, 3500), SV(kReso, 0.2), SV(kFltEnvDepth, 0.1),
    SV(kAmpAttack, 0.002), SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.15), SV(kLfo1Wave, 2), SV(kLfo1Sync, 1), SV(kLfo1Amp, 1.0),
    SV(kVolume, 0.85),
};
constexpr SwarmPresetValue kAcidSquelch[] = {
    SV(kOsc1Wave, 2), SV(kOsc1Ctrl1, 0.5), SV(kOsc1Ctrl2, 0.0), SV(kCutoff, 400), SV(kReso, 0.8), SV(kFltEnvDepth, 0.75),
    SV(kFEnvAttack, 0.0), SV(kFEnvDecay, 0.18), SV(kFEnvSustain, 0.0), SV(kAmpAttack, 0.0), SV(kAmpSustain, 0.9),
    SV(kAmpRelease, 0.08), SV(kPlayMode, 1), SV(kGlide, 0.06),
};
constexpr SwarmPresetValue kChipSquare[] = {
    SV(kOsc1Wave, 2), SV(kOsc1Ctrl1, 0.5), SV(kOsc1Ctrl2, 0.0), SV(kFltType, 1), SV(kCutoff, 18000), SV(kReso, 0.0),
    SV(kFltEnvDepth, 0.0), SV(kAmpAttack, 0.0), SV(kAmpSustain, 1.0), SV(kAmpRelease, 0.05), SV(kVolume, 0.6),
};
constexpr SwarmPresetValue kAiryPad[] = {
    SV(kOsc1Ctrl1, 0.627), SV(kOsc1Ctrl2, 0.9), SV(kFltType, 3), SV(kCutoff, 400), SV(kReso, 0.15), SV(kFltEnvDepth, 0.0),
    SV(kAmpAttack, 1.5), SV(kAmpSustain, 1.0), SV(kAmpRelease, 2.5), SV(kLfo2Rate, 0.2), SV(kLfo2Amp, 0.15), SV(kTone, 2.0),
    SV(kVolume, 0.6),
};
#undef SV

#define PRESET(name, arr) SwarmPreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr SwarmPreset kSwarmPresets[] = {
    PRESET("Swarm Lead", kSwarmLead),     PRESET("Trance Pad", kTrancePad),
    PRESET("Pluck Stack", kPluckStack),   PRESET("Gate Chords", kGateChords),
    PRESET("Sync Lead", kSyncLead),       PRESET("Hollow Pulse", kHollowPulse),
    PRESET("Fat Bass", kFatBass),         PRESET("Acid Feedback", kAcidFeedback),
    PRESET("Glass Bell", kGlassBell),     PRESET("Noise Wind", kNoiseWind),
    PRESET("Mega Unison", kMegaUnison),   PRESET("Cross Growl", kCrossGrowl),
    PRESET("Super Chords", kSuperChords), PRESET("Dream Pad", kDreamPad),
    PRESET("Rave Stab", kRaveStab),       PRESET("Saw Brass", kSawBrass),
    PRESET("Square Lead", kSquareLead),   PRESET("PWM Strings", kPwmStrings),
    PRESET("Reese Bass", kReeseBass),     PRESET("Sub Bass", kSubBass),
    PRESET("Wobble Bass", kWobbleBass),   PRESET("Sync Sweep", kSyncSweep),
    PRESET("Unison Lead", kUnisonLead),   PRESET("Feedback Lead", kFeedbackLead),
    PRESET("Noise Sweep", kNoiseSweep),   PRESET("Ring Bell", kRingBell),
    PRESET("Pulse Pluck", kPulsePluck),   PRESET("Drift Organ", kDriftOrgan),
    PRESET("Sync Bass", kSyncBass),       PRESET("Slow Sweep Pad", kSlowSweepPad),
    PRESET("Trance Gate", kTranceGate),   PRESET("Acid Squelch", kAcidSquelch),
    PRESET("Chip Square", kChipSquare),   PRESET("Airy Pad", kAiryPad),
};
#undef PRESET
} // namespace

std::span<const SwarmPreset> swarmPresets()
{
    return kSwarmPresets;
}

std::unique_ptr<InstrumentType> createSwarmSynth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "SWRM",
                      .createMetadata = &SwarmSynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<SwarmSynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
