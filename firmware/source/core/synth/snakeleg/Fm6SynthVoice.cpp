// Snake Leg: FM6, a 6-operator FM synth engine.
//
// Original design in the style of the classic 80s FM keyboards: six sine operators, 32
// routings (algorithms), feedback on one operator, an ADSR envelope per operator, per-operator
// velocity and key scaling, an LFO with delay and a pitch envelope. Stereo out via the built-in chorus (dry voices are mono).
//
// Cost notes: operators with Level 0 are skipped; LFO, pitch envelope and glide run at
// control rate (every kChunk samples); idle voices return at once.
//
// Built-in stereo chorus (Voice section): one delay line on the instrument's mixdown, read by two
// taps with opposite LFO phase (left/right). It runs once per instrument in
// renderPostProcessAudio (EngineChorus.*).
#include "config.h"
#ifdef FEATURE_SYNTH

#include "Fm6SynthVoice.h"
#include "EngineChorus.h"
#include "EngineDsp.h"
#include "PolySynth/sdk/SynthVoiceSDK.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace polysynth
{
namespace
{
using namespace engines;

enum class FmParamId : int
{
    kAlgorithm = 0,
    kFeedback,
    kBrightness,
    kTranspose,
    kVolume,
    kOp1Ratio,
    kOp1Fine,
    kOp1Detune,
    kOp1Level,
    kOp1Attack,
    kOp1Decay,
    kOp1Sustain,
    kOp1Release,
    kOp1Velocity,
    kOp1KeyScale,
    kOp2Ratio,
    kOp2Fine,
    kOp2Detune,
    kOp2Level,
    kOp2Attack,
    kOp2Decay,
    kOp2Sustain,
    kOp2Release,
    kOp2Velocity,
    kOp2KeyScale,
    kOp3Ratio,
    kOp3Fine,
    kOp3Detune,
    kOp3Level,
    kOp3Attack,
    kOp3Decay,
    kOp3Sustain,
    kOp3Release,
    kOp3Velocity,
    kOp3KeyScale,
    kOp4Ratio,
    kOp4Fine,
    kOp4Detune,
    kOp4Level,
    kOp4Attack,
    kOp4Decay,
    kOp4Sustain,
    kOp4Release,
    kOp4Velocity,
    kOp4KeyScale,
    kOp5Ratio,
    kOp5Fine,
    kOp5Detune,
    kOp5Level,
    kOp5Attack,
    kOp5Decay,
    kOp5Sustain,
    kOp5Release,
    kOp5Velocity,
    kOp5KeyScale,
    kOp6Ratio,
    kOp6Fine,
    kOp6Detune,
    kOp6Level,
    kOp6Attack,
    kOp6Decay,
    kOp6Sustain,
    kOp6Release,
    kOp6Velocity,
    kOp6KeyScale,
    kLfoWave,
    kLfoRate,
    kLfoDelay,
    kLfoPitch,
    kLfoAmp,
    kPEnvDepth,
    kPEnvAttack,
    kPEnvDecay,
    kPlayMode,
    kGlide,
    kBendRange,
    kTone,
    kChorus,
    kChorusMix,
};

constexpr int kOps = 6;
constexpr int kOpParams = 10;
enum OpField : int
{
    kRatio = 0,
    kFine,
    kDetune,
    kLevel,
    kAttack,
    kDecay,
    kSustain,
    kRelease,
    kVelocity,
    kKeyScale,
};
constexpr int opParam(int op, int field)
{
    return *FmParamId::kOp1Ratio + op * kOpParams + field;
}

// ---- Algorithms -----------------------------------------------------------------------------
// Operators are numbered 1..6 on screen (index 0..5 here). In every routing an operator is only
// modulated by higher-numbered operators, so rendering 6 -> 1 sees each modulator's output for
// the current sample.
struct Algorithm
{
    uint8_t mods[kOps][3]; // modulators of each operator (1-based, 0 = none)
    uint8_t carriers;      // bit mask, bit 0 = operator 1
    uint8_t feedbackOp;    // 1-based
};

constexpr uint8_t C(int a, int b = 0, int c = 0, int d = 0, int e = 0, int f = 0)
{
    auto bit = [](int op) { return op ? (1u << (op - 1)) : 0u; };
    return static_cast<uint8_t>(bit(a) | bit(b) | bit(c) | bit(d) | bit(e) | bit(f));
}

// mods listed for operators 1..6
constexpr Algorithm kAlgorithms[32] = {
    /* 1*/ { { { 2 }, {}, { 4 }, { 5 }, { 6 }, {} }, C(1, 3), 6 },
    /* 2*/ { { { 2 }, {}, { 4 }, { 5 }, { 6 }, {} }, C(1, 3), 2 },
    /* 3*/ { { { 2 }, { 3 }, {}, { 5 }, { 6 }, {} }, C(1, 4), 6 },
    /* 4*/ { { { 2 }, { 3 }, {}, { 5 }, { 6 }, {} }, C(1, 4), 4 },
    /* 5*/ { { { 2 }, {}, { 4 }, {}, { 6 }, {} }, C(1, 3, 5), 6 },
    /* 6*/ { { { 2 }, {}, { 4 }, {}, { 6 }, {} }, C(1, 3, 5), 5 },
    /* 7*/ { { { 2 }, {}, { 4, 5 }, {}, { 6 }, {} }, C(1, 3), 6 },
    /* 8*/ { { { 2 }, {}, { 4, 5 }, {}, { 6 }, {} }, C(1, 3), 4 },
    /* 9*/ { { { 2 }, {}, { 4, 5 }, {}, { 6 }, {} }, C(1, 3), 2 },
    /*10*/ { { { 2 }, { 3 }, {}, { 5, 6 }, {}, {} }, C(1, 4), 3 },
    /*11*/ { { { 2 }, { 3 }, {}, { 5, 6 }, {}, {} }, C(1, 4), 6 },
    /*12*/ { { { 2 }, {}, { 4, 5, 6 }, {}, {}, {} }, C(1, 3), 2 },
    /*13*/ { { { 2 }, {}, { 4, 5, 6 }, {}, {}, {} }, C(1, 3), 6 },
    /*14*/ { { { 2 }, {}, { 4 }, { 5, 6 }, {}, {} }, C(1, 3), 6 },
    /*15*/ { { { 2 }, {}, { 4 }, { 5, 6 }, {}, {} }, C(1, 3), 2 },
    /*16*/ { { { 2, 3, 5 }, {}, { 4 }, {}, { 6 }, {} }, C(1), 6 },
    /*17*/ { { { 2, 3, 5 }, {}, { 4 }, {}, { 6 }, {} }, C(1), 2 },
    /*18*/ { { { 2, 3, 4 }, {}, {}, { 5 }, { 6 }, {} }, C(1), 3 },
    /*19*/ { { { 2 }, { 3 }, {}, { 6 }, { 6 }, {} }, C(1, 4, 5), 6 },
    /*20*/ { { { 3 }, { 3 }, {}, { 5, 6 }, {}, {} }, C(1, 2, 4), 3 },
    /*21*/ { { { 3 }, { 3 }, {}, { 6 }, { 6 }, {} }, C(1, 2, 4, 5), 3 },
    /*22*/ { { { 2 }, {}, { 6 }, { 6 }, { 6 }, {} }, C(1, 3, 4, 5), 6 },
    /*23*/ { { {}, { 3 }, {}, { 6 }, { 6 }, {} }, C(1, 2, 4, 5), 6 },
    /*24*/ { { {}, {}, { 6 }, { 6 }, { 6 }, {} }, C(1, 2, 3, 4, 5), 6 },
    /*25*/ { { {}, {}, {}, { 6 }, { 6 }, {} }, C(1, 2, 3, 4, 5), 6 },
    /*26*/ { { {}, { 3 }, {}, { 5, 6 }, {}, {} }, C(1, 2, 4), 6 },
    /*27*/ { { {}, { 3 }, {}, { 5, 6 }, {}, {} }, C(1, 2, 4), 3 },
    /*28*/ { { { 2 }, {}, { 4 }, { 5 }, {}, {} }, C(1, 3, 6), 5 },
    /*29*/ { { {}, {}, { 4 }, {}, { 6 }, {} }, C(1, 2, 3, 5), 6 },
    /*30*/ { { {}, {}, { 4 }, { 5 }, {}, {} }, C(1, 2, 3, 6), 5 },
    /*31*/ { { {}, {}, {}, {}, { 6 }, {} }, C(1, 2, 3, 4, 5), 6 },
    /*32*/ { { {}, {}, {}, {}, {}, {} }, C(1, 2, 3, 4, 5, 6), 6 },
};

constexpr int carrierCount(const Algorithm& a)
{
    int n = 0;
    for (int i = 0; i < kOps; ++i)
    {
        n += (a.carriers >> i) & 1;
    }
    return n;
}

// Feedback for settings 0..7: phase offset (cycles) per unit of the feedback operator's last two
// outputs summed, the outputs counted at their full modulator scale (level and envelope applied),
// halving per step like the classic 6-op FM keyboards.
constexpr std::array<float, 8> kFeedbackAmt = { 0.f, 1.f / 256, 1.f / 128, 1.f / 64, 1.f / 32, 1.f / 16, 1.f / 8, 1.f / 4 };
// Phase deviation (in cycles) of a modulator at level 99: 2 cycles (4 pi rad), as on the
// classic 6-op FM keyboards.
constexpr float kModDepth = 2.0f;
constexpr int kChunk = 16;

constexpr std::array<const char*, 6> kLfoWaveNames = { "Tri", "Saw Down", "Saw Up", "Square", "Sine", "S&H" };
constexpr std::array<const char*, 2> kPlayModeNames = { "Retrig", "Legato" };


// Output level 0..99 -> gain. 0.75 dB per step from 20 up; below 20 the steps get wider, so low
// levels fall away faster (the level curve of the classic 6-op FM keyboards).
inline float levelToAmp(float level)
{
    static constexpr uint8_t kLowLevels[20] = { 0,  5,  9,  13, 17, 20, 23, 25, 27, 29,
                                                31, 33, 35, 37, 39, 41, 42, 43, 45, 46 };
    const int l = static_cast<int>(std::lround(std::clamp(level, 0.f, 99.f)));
    if (l == 0)
    {
        return 0.f;
    }
    const int scaled = l >= 20 ? 28 + l : kLowLevels[l];
    return std::exp2(static_cast<float>(scaled - 127) / 8.f);
}

// Velocity -> gain: the classic 6-op FM keyboards' velocity curve (in dB, steep at soft
// velocities), scaled by Velocity (0..100 % = sensitivity 0..7). Full velocity = 0 dB.
inline float velocityGain(float velocity, float sens)
{
    static constexpr uint8_t kVel[64] = { 0,   70,  86,  97,  106, 114, 121, 126, 132, 138, 142, 148, 152,
                                          156, 160, 163, 166, 170, 173, 174, 178, 181, 184, 186, 189, 190,
                                          194, 196, 198, 200, 202, 205, 206, 209, 211, 214, 216, 218, 220,
                                          222, 224, 225, 227, 229, 230, 232, 233, 235, 237, 238, 240, 241,
                                          242, 243, 244, 246, 246, 248, 249, 250, 251, 252, 253, 254 };
    if (sens <= 0.f)
    {
        return 1.f;
    }
    const float pos = std::clamp(velocity, 0.f, 1.f) * 63.f;
    const int i = std::min(62, static_cast<int>(pos));
    const float v = kVel[i] + (kVel[i + 1] - kVel[i]) * (pos - static_cast<float>(i));
    // 1 table unit = 1/16 log2 at full sensitivity (7/8 of 8 steps).
    return std::exp2((v - 254.f) * sens * (7.f / 8.f) * (1.f / 16.f));
}

// Operator envelope in the log (dB) domain, like the classic 6-op FM keyboards: decay and
// release fall at a constant dB rate straight to their target (Decay/Release = time for 60 dB),
// and the attack jumps to about -50 dB, then rises along a curve that is fast in dB at first and
// slows near the top: the typical punchy FM attack. Attack = time to full level.
struct FmEnv
{
    using Stage = Adsr::Stage;
    static constexpr float kFloor = -14.f; // log2 units (about -84 dB) = silent
    static constexpr float kJump = -8.3f;  // attack starts here at once (about -50 dB)
    static constexpr float k60dB = 9.966f; // 60 dB in log2 units
    Stage stage = Stage::kIdle;
    float level = 0.f;   // linear gain (read by the voice)
    float lg = kFloor;   // log2 gain
    float atkK = 1e9f;   // attack curve speed per chunk
    float decStep = 1.f; // log2 units per chunk
    float relStep = 1.f;
    float sustain = 1.f; // linear
    float susLg = 0.f;

    void setAttack(float sec)
    {
        // dx/dt = k (2 - x) takes ln((2 - kJump) / 2) / k = 1.639 / k from kJump to 0.
        atkK = sec <= 0.0005f ? 1e9f : 1.639f / (sec * kSr) * kEnvChunk;
    }
    void setDecay(float sec) { decStep = sec <= 0.0005f ? 100.f : k60dB / (sec * kSr) * kEnvChunk; }
    void setRelease(float sec) { relStep = sec <= 0.0005f ? 100.f : k60dB / (sec * kSr) * kEnvChunk; }
    void gateOn()
    {
        susLg = sustain > 0.0001f ? std::log2(sustain) : kFloor - 1.f;
        stage = Stage::kAttack;
    }
    void gateOff()
    {
        if (stage != Stage::kIdle)
        {
            stage = Stage::kRelease;
        }
    }
    void reset()
    {
        lg = kFloor;
        level = 0.f;
    }
    inline float tickChunk()
    {
        switch (stage)
        {
            case Stage::kAttack:
                lg = std::max(lg, kJump);
                lg = atkK >= 1e8f ? 0.f : 2.f - (2.f - lg) * std::exp(-atkK);
                if (lg >= 0.f)
                {
                    lg = 0.f;
                    stage = Stage::kDecay;
                }
                break;
            case Stage::kDecay:
                lg -= decStep;
                if (lg <= susLg)
                {
                    lg = susLg;
                    stage = Stage::kSustain;
                }
                break;
            case Stage::kRelease:
                lg -= relStep;
                break;
            default:
                break;
        }
        if (lg <= kFloor)
        {
            lg = kFloor;
            level = 0.f;
            if (stage != Stage::kAttack)
            {
                stage = Stage::kIdle;
            }
            return level;
        }
        level = std::exp2(lg);
        return level;
    }
};

inline float opRatio(float ratioIdx, float fine)
{
    const float r = std::round(std::clamp(ratioIdx, 0.f, 31.f));
    return (r < 0.5f ? 0.5f : r) * (1.f + std::clamp(fine, 0.f, 0.99f));
}

class Fm6SynthVoice : public sdk::CustomSynthVoice<Fm6SynthVoice, FmParamId>
{
  public:
    explicit Fm6SynthVoice(int voiceIdx)
    {
        rng = 0x2545F491u * static_cast<uint32_t>(voiceIdx + 1);
        for (int i = 0; i < kOps; ++i)
        {
            Op& o = ops[i];
            o.env.setAttack(0.f);
            o.env.setDecay(1.f);
            o.env.setRelease(0.3f);
            o.env.sustain = 1.f;
        }
        setAlgorithm(0);
    }

    bool isActive() final
    {
        for (int i = 0; i < kOps; ++i)
        {
            if (((algo->carriers >> i) & 1) && ops[i].env.stage != FmEnv::Stage::kIdle)
            {
                return true;
            }
        }
        return false;
    }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/, note_t note, float velocity, bool isLegatoStep) final
    {
        targetNote = static_cast<float>(note);
        const bool wasIdle = !isActive();
        if (wasIdle || glideSec <= 0.001f)
        {
            currentNote = targetNote;
        }
        if (isLegatoStep && !wasIdle)
        {
            return;
        }

        const float keyAbove = std::max(0.f, static_cast<float>(note) - 48.f);
        for (int i = 0; i < kOps; ++i)
        {
            Op& o = ops[i];
            const float ks = o.keyScale;
            const float levelScale = ks > 0.f ? std::exp2(-ks * keyAbove / 24.f) : 1.f;
            const float timeScale = ks > 0.f ? std::exp2(-ks * keyAbove / 36.f) : 1.f;
            o.env.setDecay(o.decaySec * timeScale);
            o.env.setRelease(o.releaseSec * timeScale);
            const float vel = velocityGain(velocity, o.velSens);
            o.noteGain = o.levelAmp * levelScale * vel;
            if (wasIdle)
            {
                o.phase = 0.f;
                o.env.reset();
            }
            o.env.gateOn();
        }
        fb1 = fb2 = 0.f;
        pEnvLevel = 0.f;
        pEnvAttacking = true;
        lfoDelayLevel = lfoDelayInc >= 1.f ? 1.f : 0.f;
        lfoPhase = 0.f;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        for (auto& o : ops)
        {
            o.env.gateOff();
        }
    }

    void renderVoiceAudio(const InstrumentVoiceContext& /*ctx*/,
                          [[maybe_unused]] std::optional<AudioBufferStereoRef> inputBuffer,
                          AudioBufferStereoRef outputBuffer,
                          std::span<AudioBufferRef> /*auxOutBuffer*/) final
    {
        auto out = outputBuffer[0];
        auto outR = outputBuffer[1];
        if (!isActive())
        {
            std::fill(out.begin(), out.end(), 0.0f);
            std::fill(outR.begin(), outR.end(), 0.0f);
            return;
        }
        renderMono(out);
        std::copy(out.begin(), out.end(), outR.begin());
    }

    void renderPostProcessAudio(const InstrumentVoiceContext& /*ctx*/, AudioBufferStereoRef outputBuffer) final
    {
        chorusProcess(getPatch() != nullptr ? static_cast<const void*>(getPatch()) : this, chorusMode, chorusMix,
                      outputBuffer);
    }

    void renderMono(AudioBufferRef out)
    {

        const Algorithm& a = *algo;
        const int fbOp = a.feedbackOp - 1;
        const float fbAmt = feedbackAmt;
        const float fbScale = fbOp >= 0 ? ops[fbOp].noteGain * kModDepth : 0.f;
        // Per-operator gain: carriers at their level, modulators scaled by Brightness and depth.
        float gain[kOps];
        int order[kOps];
        int nActive = 0;
        for (int i = kOps - 1; i >= 0; --i)
        {
            const bool carrier = (a.carriers >> i) & 1;
            gain[i] = ops[i].noteGain * (carrier ? 1.f : kModDepth * brightness);
            if (ops[i].noteGain > 0.f)
            {
                order[nActive++] = i;
            }
        }

        static_assert(kChunk == kEnvChunk);
        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick();
            // Operator envelopes at control rate, ramped linearly across the chunk.
            float envNow[kOps], envStep[kOps];
            for (int k = 0; k < nActive; ++k)
            {
                const int i = order[k];
                const float from = ops[i].env.level;
                const float to = ops[i].env.tickChunk();
                envNow[i] = from;
                envStep[i] = (to - from) * (1.f / kChunk);
            }
            for (int n = c0; n < c0 + kChunk; ++n)
            {
                float opOut[kOps] = { 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };
                float sum = 0.f;
                for (int k = 0; k < nActive; ++k)
                {
                    const int i = order[k];
                    Op& o = ops[i];
                    float mod = opOut[a.mods[i][0] ? a.mods[i][0] - 1 : 0] * (a.mods[i][0] != 0);
                    if (a.mods[i][1])
                    {
                        mod += opOut[a.mods[i][1] - 1];
                        if (a.mods[i][2])
                        {
                            mod += opOut[a.mods[i][2] - 1];
                        }
                    }
                    if (i == fbOp)
                    {
                        mod += fbAmt * (fb1 + fb2);
                    }
                    envNow[i] += envStep[i];
                    const float y = sin2pi(o.phase + mod) * envNow[i];
                    o.phase += o.inc;
                    o.phase -= o.phase >= 1.f ? 1.f : 0.f;
                    if (i == fbOp)
                    {
                        fb2 = fb1;
                        fb1 = y * fbScale;
                    }
                    opOut[i] = y * gain[i];
                    if ((a.carriers >> i) & 1)
                    {
                        sum += opOut[i];
                    }
                }
                if (toneOn)
                {
                    toneLp += kToneCoef * (sum - toneLp);
                    sum = toneLp * toneLo + (sum - toneLp) * toneHi;
                }
                ampNow += ampStep;
                out[n] = softClip(sum * ampNow);
            }
        }
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  public:
    static constexpr float kToneCoef = 2.f * kPi * 700.f / kSr;

    struct Op
    {
        float ratioIdx = 1.f;
        float fine = 0.f;
        float detuneCents = 0.f;
        float levelAmp = 0.f;
        float decaySec = 1.f;
        float releaseSec = 0.3f;
        float velSens = 0.f;
        float keyScale = 0.f;
        // state
        FmEnv env;
        float phase = 0.f;

        float inc = 0.f;
        float noteGain = 0.f;
    };

    void setAlgorithm(int idx)
    {
        algo = &kAlgorithms[std::clamp(idx, 0, 31)];
        const int n = carrierCount(*algo);
        carrierNorm = 1.f / std::sqrt(static_cast<float>(n));
    }

    inline float randBipolar()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    void controlTick()
    {
        const float dt = kChunk * kInvSr;
        // LFO
        const float prev = lfoPhase;
        lfoPhase += lfoRateHz * dt;
        lfoPhase -= std::floor(lfoPhase);
        float lfo = 0.f;
        switch (lfoWave)
        {
            case 0: lfo = lfoPhase < 0.5f ? 4.f * lfoPhase - 1.f : 3.f - 4.f * lfoPhase; break;
            case 1: lfo = 1.f - 2.f * lfoPhase; break;
            case 2: lfo = 2.f * lfoPhase - 1.f; break;
            case 3: lfo = lfoPhase < 0.5f ? 1.f : -1.f; break;
            case 4: lfo = sin2pi(lfoPhase); break;
            default:
                if (lfoPhase < prev)
                {
                    lfoHold = randBipolar();
                }
                lfo = lfoHold;
                break;
        }
        lfoDelayLevel = std::min(1.f, lfoDelayLevel + lfoDelayInc * kChunk);
        lfo *= lfoDelayLevel;

        // Pitch envelope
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

        currentNote = targetNote + (currentNote - targetNote) * glideChunk;
        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float note = currentNote + transposeSt + bend + lfo * lfoPitchSt + pEnvLevel * pEnvDepthSt;
        const float baseFreq = sdk::kNoteA4Freq * std::exp2((note - kNoteA4) / 12.f);
        for (auto& o : ops)
        {
            const float f = baseFreq * opRatio(o.ratioIdx, o.fine) *
                            (o.detuneCents != 0.f ? std::exp2(o.detuneCents / 1200.f) : 1.f);
            o.inc = std::min(0.49f, f * kInvSr);
        }

        const float trem = 1.f - lfoAmp * (1.f - lfo) * 0.5f;
        const float target = volume * carrierNorm * 0.5f * std::max(0.f, trem);
        ampStep = (target - ampNow) * (1.f / kChunk);
    }

    // ---- parameters ----
    const Algorithm* algo = &kAlgorithms[0];
    float carrierNorm = 1.f;
    float feedbackAmt = 0.f;
    float brightness = 1.f;
    float transposeSt = 0.f;
    float volume = 1.f;
    std::array<Op, kOps> ops{};
    int lfoWave = 0;
    float lfoRateHz = 5.f;
    float lfoDelayInc = 1.f;
    float lfoPitchSt = 0.f;
    float lfoAmp = 0.f;
    float pEnvDepthSt = 0.f;
    float pEnvAttackInc = 1.f;
    float pEnvDecayChunk = 0.f;
    float glideSec = 0.f;
    float glideChunk = 0.f;
    float bendRange = 2.f;
    bool toneOn = false;
    float toneLo = 1.f, toneHi = 1.f;
    int chorusMode = 0;
    float chorusMix = 0.5f;

    // ---- state ----
    float fb1 = 0.f, fb2 = 0.f;
    float lfoPhase = 0.f, lfoHold = 0.f, lfoDelayLevel = 1.f;
    float pEnvLevel = 0.f;
    bool pEnvAttacking = false;
    float currentNote = 60.f, targetNote = 60.f;
    float toneLp = 0.f;
    float ampNow = 0.f, ampStep = 0.f;
    uint32_t rng = 1;

    template<int I>
    friend void addOpParams(sdk::ParamHelper<Fm6SynthVoice>& h);
};

using PH = sdk::ParamHelper<Fm6SynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;

Patch::Metadata::Param timeParam(const char* name, float def, float max, CC cc = std::nullopt)
{
    return { .displayName = name, .defaultValue = def, .minValue = 0,
             .maxValue = static_cast<Patch::paramvalue_short_t>(max), .editCurve = Curve::kExponentialSteep,
             .midiCC = cc, .valueFormatter = createTimeFormatter() };
}

Patch::Metadata::Param percentParam(const char* name, float def, float min, float max, CC cc = std::nullopt)
{
    return { .displayName = name, .defaultValue = def,
             .minValue = static_cast<Patch::paramvalue_short_t>(min),
             .maxValue = static_cast<Patch::paramvalue_short_t>(max), .midiCC = cc,
             .valueFormatter = createPercentFormatter() };
}

auto intFormatter()
{
    return [](const Patch&, Patch::paramvalue_t v) { return fmt::format("{}", static_cast<int>(std::lround(v))); };
}

template<int I>
void addOpParams(PH& h)
{
    using V = Fm6SynthVoice;
    using X = Patch::optional_paramvalue_t;
    h.addParam(opParam(I, kRatio),
               { .displayName = "Ratio", .defaultValue = 1.f, .minValue = 0, .maxValue = 31,
                 .valueFormatter = [](const Patch& p, Patch::paramvalue_t v)
                 {
                     const auto fine = p.getParamValue(opParam(I, kFine));
                     return fmt::format("{:.2f}", opRatio(v, fine ? *fine : 0.f));
                 } },
               [](V& v, X x) { v.ops[I].ratioIdx = std::round(*x); });
    h.addParam(opParam(I, kFine), percentParam("Fine", 0.f, 0, 1),
               [](V& v, X x) { v.ops[I].fine = std::clamp(*x, 0.f, 0.99f); });
    h.addParam(opParam(I, kDetune),
               { .displayName = "Detune", .defaultValue = 0.f, .minValue = -7, .maxValue = 7,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { const int d = static_cast<int>(std::lround(v)); return d > 0 ? fmt::format("+{}", d) : fmt::format("{}", d); } },
               [](V& v, X x) { v.ops[I].detuneCents = std::round(*x) * 1.5f; });
    h.addParam(opParam(I, kLevel),
               { .displayName = "Level", .defaultValue = I == 0 ? 99.f : 0.f, .minValue = 0, .maxValue = 99,
                 .valueFormatter = intFormatter() },
               [](V& v, X x) { v.ops[I].levelAmp = levelToAmp(std::round(*x)); });
    h.addParam(opParam(I, kAttack), timeParam("Attack", 0.f, 10),
               [](V& v, X x) { v.ops[I].env.setAttack(*x); });
    h.addParam(opParam(I, kDecay), timeParam("Decay", 1.f, 20),
               [](V& v, X x)
               {
                   v.ops[I].decaySec = std::max(0.f, *x);
                   v.ops[I].env.setDecay(v.ops[I].decaySec);
               });
    h.addParam(opParam(I, kSustain), percentParam("Sustain", 1.f, 0, 1),
               [](V& v, X x) { v.ops[I].env.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(opParam(I, kRelease), timeParam("Release", 0.3f, 20),
               [](V& v, X x)
               {
                   v.ops[I].releaseSec = std::max(0.f, *x);
                   v.ops[I].env.setRelease(v.ops[I].releaseSec);
               });
    h.addParam(opParam(I, kVelocity), percentParam("Velocity", 0.f, 0, 1),
               [](V& v, X x) { v.ops[I].velSens = std::clamp(*x, 0.f, 1.f); });
    h.addParam(opParam(I, kKeyScale), percentParam("Key Scale", 0.f, 0, 1),
               [](V& v, X x) { v.ops[I].keyScale = std::clamp(*x, 0.f, 1.f); });
}

void Fm6SynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    using V = Fm6SynthVoice;
    using X = Patch::optional_paramvalue_t;
    metadata.params.resize(enumutil::EnumMax<FmParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<FmParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);

    h.addParam(*FmParamId::kAlgorithm,
               { .displayName = "Algorithm", .defaultValue = 0.f, .minValue = 0, .maxValue = 31, .isEnum = true,
                 .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kOscParam0)),
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 {
                     const int i = std::clamp<int>(static_cast<int>(std::lround(v)), 0, 31);
                     const int n = carrierCount(kAlgorithms[i]);
                     return fmt::format("{}  {} out", i + 1, n);
                 } },
               [](V& v, X x) { v.setAlgorithm(static_cast<int>(std::lround(*x))); });
    h.addParam(*FmParamId::kFeedback,
               { .displayName = "Feedback", .defaultValue = 0.f, .minValue = 0, .maxValue = 7,
                 .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kOscParam0 + 1)), .valueFormatter = intFormatter() },
               [](V& v, X x) { v.feedbackAmt = kFeedbackAmt[std::clamp<int>(static_cast<int>(std::lround(*x)), 0, 7)]; });
    h.addParam(*FmParamId::kBrightness,
               percentParam("Brightness", 0.f, -1, 1, CC(static_cast<uint8_t>(*MidiCCs::kFilterCutoff))),
               [](V& v, X x) { v.brightness = std::exp2(std::clamp(*x, -1.f, 1.f) * 1.5f); });
    h.addParam(*FmParamId::kTranspose,
               { .displayName = "Transpose", .defaultValue = 0.f, .minValue = -24, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.transposeSt = std::round(*x); });
    h.addParam(*FmParamId::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](V& v, X x) { v.volume = std::max(0.f, *x); });

    addOpParams<0>(h);
    addOpParams<1>(h);
    addOpParams<2>(h);
    addOpParams<3>(h);
    addOpParams<4>(h);
    addOpParams<5>(h);

    h.addParam(*FmParamId::kLfoWave,
               { .displayName = "Wave", .defaultValue = 4.f, .minValue = 0, .maxValue = 5, .isEnum = true,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { return std::string(kLfoWaveNames[std::clamp<int>(static_cast<int>(std::lround(v)), 0, 5)]); } },
               [](V& v, X x) { v.lfoWave = std::clamp<int>(static_cast<int>(std::lround(*x)), 0, 5); });
    h.addParam(*FmParamId::kLfoRate,
               { .displayName = "Rate", .defaultValue = 5.f, .minValue = 0.05f, .maxValue = 30,
                 .editCurve = Curve::kExponential, .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kLfo1Frequency)),
                 .valueFormatter = sdk::createFrequencyFormatter() },
               [](V& v, X x) { v.lfoRateHz = std::max(0.01f, *x); });
    h.addParam(*FmParamId::kLfoDelay, timeParam("Delay", 0.f, 5),
               [](V& v, X x) { v.lfoDelayInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*FmParamId::kLfoPitch, percentParam("Pitch Depth", 0.f, 0, 1),
               [](V& v, X x) { v.lfoPitchSt = *x * *x * 12.f; });
    h.addParam(*FmParamId::kLfoAmp, percentParam("Amp Depth", 0.f, 0, 1),
               [](V& v, X x) { v.lfoAmp = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*FmParamId::kPEnvDepth,
               { .displayName = "P.Env Depth", .defaultValue = 0.f, .minValue = -48, .maxValue = 48,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.pEnvDepthSt = *x; });
    h.addParam(*FmParamId::kPEnvAttack, timeParam("P.Env Attack", 0.f, 5),
               [](V& v, X x) { v.pEnvAttackInc = *x <= 0.0005f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*FmParamId::kPEnvDecay, timeParam("P.Env Decay", 0.2f, 5),
               [](V& v, X x) { v.pEnvDecayChunk = std::pow(timeToCoef(*x), static_cast<float>(kChunk)); });

    h.addParam(*FmParamId::kPlayMode,
               { .displayName = "Play Mode", .defaultValue = 0.f, .minValue = 0, .maxValue = 1, .isEnum = true,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { return std::string(kPlayModeNames[std::clamp<int>(static_cast<int>(std::lround(v)), 0, 1)]); } },
               [](V& v, X x) { v.playMode = std::lround(*x) == 1 ? PlayMode::kLegato : PlayMode::kAlways; });
    h.addParam(*FmParamId::kGlide, timeParam("Glide", 0.f, 5),
               [](V& v, X x)
               {
                   v.glideSec = *x;
                   v.glideChunk = *x <= 0.001f ? 0.f : std::exp(-4.6f * kChunk / (*x * kSr));
               });
    h.addParam(*FmParamId::kBendRange,
               { .displayName = "Bend Range", .defaultValue = 2.f, .minValue = 1, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.bendRange = std::round(*x); });
    h.addParam(*FmParamId::kTone,
               { .displayName = "Tone", .defaultValue = 0.f, .minValue = -6, .maxValue = 6,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t x) { return fmt::format("{:+.1f} dB", x); } },
               [](V& v, X x)
               {
                   const float db = std::clamp(*x, -6.f, 6.f);
                   v.toneOn = std::fabs(db) > 0.05f;
                   v.toneHi = sdk::dbToAmplitude(db);
                   v.toneLo = sdk::dbToAmplitude(-db);
               });
    h.addParam(*FmParamId::kChorus,
               { .displayName = "Chorus", .defaultValue = 0.f, .minValue = 0, .maxValue = 3, .isEnum = true,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { return std::string(kChorusNames[std::clamp<int>(static_cast<int>(std::lround(v)), 0, 3)]); } },
               [](V& v, X x) { v.chorusMode = std::clamp<int>(static_cast<int>(std::lround(*x)), 0, 3); });
    h.addParam(*FmParamId::kChorusMix, percentParam("Chorus Mix", 0.5f, 0, 1),
               [](V& v, X x) { v.chorusMix = std::clamp(*x, 0.f, 1.f); });

    auto el = [](int id) { return E{ .type = E::Type::kParam, .id = id }; };
    auto opSection = [&](int i)
    {
        sdk::EditorSection s;
        s.name = fmt::format("Operator {}", i + 1);
        s.shortName = fmt::format("Op {}", i + 1);
        for (int f = 0; f < kOpParams; ++f)
        {
            s.elements.push_back(el(opParam(i, f)));
        }
        return s;
    };
    metadata.layoutFlat = Patch::Metadata::EditorLayout{
        .sections = {
          { .name = "Algorithm", .shortName = "Algo",
            .elements = { el(*FmParamId::kAlgorithm), el(*FmParamId::kFeedback), el(*FmParamId::kBrightness),
                          el(*FmParamId::kTranspose), el(*FmParamId::kVolume) } },
          opSection(0), opSection(1), opSection(2), opSection(3), opSection(4), opSection(5),
          { .name = "LFO", .shortName = "LFO",
            .elements = { el(*FmParamId::kLfoWave), el(*FmParamId::kLfoRate), el(*FmParamId::kLfoDelay),
                          el(*FmParamId::kLfoPitch), el(*FmParamId::kLfoAmp), el(*FmParamId::kPEnvDepth),
                          el(*FmParamId::kPEnvAttack), el(*FmParamId::kPEnvDecay) } },
          { .name = "Voice", .shortName = "Voice",
            .elements = { el(*FmParamId::kPlayMode), el(*FmParamId::kGlide), el(*FmParamId::kBendRange),
                          el(*FmParamId::kTone), el(*FmParamId::kChorus), el(*FmParamId::kChorusMix) } },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Bright", .modifiers = { { *FmParamId::kBrightness, 1.0f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Attack",
                       .modifiers = { { opParam(0, kAttack), 0.3f }, { opParam(2, kAttack), 0.3f },
                                      { opParam(4, kAttack), 0.3f }, { opParam(1, kAttack), 0.3f },
                                      { opParam(3, kAttack), 0.3f } },
                       .bipolar = true };
        macros[2] = M{ .displayName = "Release",
                       .modifiers = { { opParam(0, kRelease), 0.3f }, { opParam(2, kRelease), 0.3f },
                                      { opParam(4, kRelease), 0.3f }, { opParam(5, kRelease), 0.3f },
                                      { opParam(3, kRelease), 0.3f } },
                       .bipolar = true };
        macros[3] = M{ .displayName = "Mod Env",
                       .modifiers = { { opParam(1, kDecay), 0.3f }, { opParam(3, kDecay), 0.3f },
                                      { opParam(5, kDecay), 0.3f } },
                       .bipolar = true };
        macros[4] = M{ .displayName = "Vibrato", .modifiers = { { *FmParamId::kLfoPitch, 0.4f } }, .bipolar = false };
        macros[5] = M{ .displayName = "Feedback", .modifiers = { { *FmParamId::kFeedback, 1.0f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kFm6SynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = FmParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }

constexpr EnginePresetValue kTinePiano[] = {
    SV(kAlgorithm, 4),
    SV(kFeedback, 6),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 3.0),
    SV(kOp1Sustain, 0),
    SV(kOp1Release, 0.7),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.3),
    SV(kOp2Ratio, 1),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 74),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 1.6),
    SV(kOp2Sustain, 0.1),
    SV(kOp2Release, 0.6),
    SV(kOp2Velocity, 0.7),
    SV(kOp2KeyScale, 0.3),
    SV(kOp3Ratio, 1),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 3),
    SV(kOp3Level, 90),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 2.6),
    SV(kOp3Sustain, 0),
    SV(kOp3Release, 0.6),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.3),
    SV(kOp4Ratio, 14),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 58),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 0.25),
    SV(kOp4Sustain, 0),
    SV(kOp4Release, 0.2),
    SV(kOp4Velocity, 0.8),
    SV(kOp4KeyScale, 0.5),
    SV(kOp5Ratio, 1),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, -3),
    SV(kOp5Level, 84),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 2.8),
    SV(kOp5Sustain, 0),
    SV(kOp5Release, 0.6),
    SV(kOp5Velocity, 0.3),
    SV(kOp5KeyScale, 0.3),
    SV(kOp6Ratio, 1),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 92),
    SV(kOp6Attack, 0),
    SV(kOp6Decay, 1.2),
    SV(kOp6Sustain, 0),
    SV(kOp6Release, 0.5),
    SV(kOp6Velocity, 0.6),
    SV(kOp6KeyScale, 0.3),
    SV(kLfoPitch, 0.05),
    SV(kLfoRate, 5.0),
    SV(kLfoAmp, 0.12),
    SV(kLfoWave, 0),
    SV(kChorus, 1),
    SV(kChorusMix, 0.5),
};
constexpr EnginePresetValue kGlassKeys[] = {
    SV(kAlgorithm, 4),
    SV(kFeedback, 3),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 2.2),
    SV(kOp1Sustain, 0.1),
    SV(kOp1Release, 0.9),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.4),
    SV(kOp2Ratio, 3),
    SV(kOp2Fine, 0.5),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 70),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 1.4),
    SV(kOp2Sustain, 0.15),
    SV(kOp2Release, 0.8),
    SV(kOp2Velocity, 0.6),
    SV(kOp2KeyScale, 0.4),
    SV(kOp3Ratio, 2),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 2),
    SV(kOp3Level, 85),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 1.8),
    SV(kOp3Sustain, 0.1),
    SV(kOp3Release, 0.8),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.4),
    SV(kOp4Ratio, 7),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 55),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 0.6),
    SV(kOp4Sustain, 0),
    SV(kOp4Release, 0.5),
    SV(kOp4Velocity, 0.7),
    SV(kOp4KeyScale, 0.5),
    SV(kOp5Ratio, 1),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, -2),
    SV(kOp5Level, 80),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 2.0),
    SV(kOp5Sustain, 0.1),
    SV(kOp5Release, 0.9),
    SV(kOp5Velocity, 0.3),
    SV(kOp5KeyScale, 0.4),
    SV(kOp6Ratio, 5),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 52),
    SV(kOp6Attack, 0),
    SV(kOp6Decay, 0.9),
    SV(kOp6Sustain, 0),
    SV(kOp6Release, 0.6),
    SV(kOp6Velocity, 0.6),
    SV(kOp6KeyScale, 0.4),
    SV(kChorus, 1),
    SV(kChorusMix, 0.45),
};
constexpr EnginePresetValue kSolidBass[] = {
    SV(kAlgorithm, 0),
    SV(kFeedback, 5),
    SV(kOp1Ratio, 0),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 1.5),
    SV(kOp1Sustain, 0.5),
    SV(kOp1Release, 0.12),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.2),
    SV(kOp2Ratio, 0),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 84),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 0.35),
    SV(kOp2Sustain, 0.35),
    SV(kOp2Release, 0.1),
    SV(kOp2Velocity, 0.6),
    SV(kOp2KeyScale, 0.2),
    SV(kOp3Ratio, 0),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 2),
    SV(kOp3Level, 80),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 0.9),
    SV(kOp3Sustain, 0.4),
    SV(kOp3Release, 0.12),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.2),
    SV(kOp4Ratio, 1),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 78),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 0.25),
    SV(kOp4Sustain, 0.2),
    SV(kOp4Release, 0.1),
    SV(kOp4Velocity, 0.6),
    SV(kOp4KeyScale, 0.2),
    SV(kOp5Ratio, 1),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 62),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 0.4),
    SV(kOp5Sustain, 0.1),
    SV(kOp5Release, 0.1),
    SV(kOp5Velocity, 0.4),
    SV(kOp5KeyScale, 0.2),
    SV(kOp6Ratio, 2),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 58),
    SV(kOp6Attack, 0),
    SV(kOp6Decay, 0.3),
    SV(kOp6Sustain, 0),
    SV(kOp6Release, 0.1),
    SV(kOp6Velocity, 0.4),
    SV(kOp6KeyScale, 0.2),
    SV(kPlayMode, 1),
    SV(kGlide, 0.02),
};
constexpr EnginePresetValue kBrassSection[] = {
    SV(kAlgorithm, 21),
    SV(kFeedback, 5),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0.07),
    SV(kOp1Decay, 0.6),
    SV(kOp1Sustain, 0.85),
    SV(kOp1Release, 0.25),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.1),
    SV(kOp2Ratio, 1),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 80),
    SV(kOp2Attack, 0.09),
    SV(kOp2Decay, 0.6),
    SV(kOp2Sustain, 0.7),
    SV(kOp2Release, 0.25),
    SV(kOp2Velocity, 0.5),
    SV(kOp2KeyScale, 0.1),
    SV(kOp3Ratio, 1),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 3),
    SV(kOp3Level, 96),
    SV(kOp3Attack, 0.07),
    SV(kOp3Decay, 0.6),
    SV(kOp3Sustain, 0.85),
    SV(kOp3Release, 0.25),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.1),
    SV(kOp4Ratio, 1),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, -3),
    SV(kOp4Level, 96),
    SV(kOp4Attack, 0.07),
    SV(kOp4Decay, 0.6),
    SV(kOp4Sustain, 0.85),
    SV(kOp4Release, 0.25),
    SV(kOp4Velocity, 0.3),
    SV(kOp4KeyScale, 0.1),
    SV(kOp5Ratio, 1),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 5),
    SV(kOp5Level, 92),
    SV(kOp5Attack, 0.08),
    SV(kOp5Decay, 0.6),
    SV(kOp5Sustain, 0.85),
    SV(kOp5Release, 0.25),
    SV(kOp5Velocity, 0.3),
    SV(kOp5KeyScale, 0.1),
    SV(kOp6Ratio, 1),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 85),
    SV(kOp6Attack, 0.12),
    SV(kOp6Decay, 0.8),
    SV(kOp6Sustain, 0.65),
    SV(kOp6Release, 0.3),
    SV(kOp6Velocity, 0.5),
    SV(kOp6KeyScale, 0.1),
    SV(kLfoPitch, 0.1),
    SV(kLfoRate, 5.5),
    SV(kLfoDelay, 0.6),
    SV(kPEnvDepth, -2),
    SV(kPEnvDecay, 0.1),
    SV(kChorus, 1),
    SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kTubularBell[] = {
    SV(kAlgorithm, 4),
    SV(kFeedback, 0),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 6.0),
    SV(kOp1Sustain, 0),
    SV(kOp1Release, 3.0),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.2),
    SV(kOp2Ratio, 3),
    SV(kOp2Fine, 0.5),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 78),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 4.0),
    SV(kOp2Sustain, 0),
    SV(kOp2Release, 2.5),
    SV(kOp2Velocity, 0.4),
    SV(kOp2KeyScale, 0.2),
    SV(kOp3Ratio, 2),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 4),
    SV(kOp3Level, 88),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 5.0),
    SV(kOp3Sustain, 0),
    SV(kOp3Release, 3.0),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.2),
    SV(kOp4Ratio, 7),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 62),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 3.0),
    SV(kOp4Sustain, 0),
    SV(kOp4Release, 2.0),
    SV(kOp4Velocity, 0.4),
    SV(kOp4KeyScale, 0.2),
    SV(kOp5Ratio, 0),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 80),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 7.0),
    SV(kOp5Sustain, 0),
    SV(kOp5Release, 3.0),
    SV(kOp5Velocity, 0.3),
    SV(kOp5KeyScale, 0.2),
    SV(kOp6Ratio, 1),
    SV(kOp6Fine, 0.41),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 70),
    SV(kOp6Attack, 0),
    SV(kOp6Decay, 3.5),
    SV(kOp6Sustain, 0),
    SV(kOp6Release, 2.0),
    SV(kOp6Velocity, 0.4),
    SV(kOp6KeyScale, 0.2),
};
constexpr EnginePresetValue kMarimba[] = {
    SV(kAlgorithm, 6),
    SV(kFeedback, 0),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 0.7),
    SV(kOp1Sustain, 0),
    SV(kOp1Release, 0.4),
    SV(kOp1Velocity, 0.4),
    SV(kOp1KeyScale, 0.5),
    SV(kOp2Ratio, 4),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 70),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 0.12),
    SV(kOp2Sustain, 0),
    SV(kOp2Release, 0.1),
    SV(kOp2Velocity, 0.7),
    SV(kOp2KeyScale, 0.5),
    SV(kOp3Ratio, 1),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 0),
    SV(kOp3Level, 82),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 0.5),
    SV(kOp3Sustain, 0),
    SV(kOp3Release, 0.3),
    SV(kOp3Velocity, 0.4),
    SV(kOp3KeyScale, 0.5),
    SV(kOp4Ratio, 10),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 60),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 0.05),
    SV(kOp4Sustain, 0),
    SV(kOp4Release, 0.05),
    SV(kOp4Velocity, 0.6),
    SV(kOp4KeyScale, 0.5),
    SV(kOp5Ratio, 3),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 64),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 0.15),
    SV(kOp5Sustain, 0),
    SV(kOp5Release, 0.1),
    SV(kOp5Velocity, 0.6),
    SV(kOp5KeyScale, 0.5),
    SV(kOp6Ratio, 1),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 0),
    SV(kOp6Attack, 0.0),
    SV(kOp6Decay, 1.0),
    SV(kOp6Sustain, 0.0),
    SV(kOp6Release, 0.3),
    SV(kOp6Velocity, 0.0),
    SV(kOp6KeyScale, 0.0),
};
constexpr EnginePresetValue kClaviPluck[] = {
    SV(kAlgorithm, 2),
    SV(kFeedback, 6),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 1.2),
    SV(kOp1Sustain, 0.25),
    SV(kOp1Release, 0.12),
    SV(kOp1Velocity, 0.5),
    SV(kOp1KeyScale, 0.3),
    SV(kOp2Ratio, 3),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 80),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 0.4),
    SV(kOp2Sustain, 0.1),
    SV(kOp2Release, 0.1),
    SV(kOp2Velocity, 0.6),
    SV(kOp2KeyScale, 0.3),
    SV(kOp3Ratio, 5),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 0),
    SV(kOp3Level, 70),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 0.25),
    SV(kOp3Sustain, 0),
    SV(kOp3Release, 0.1),
    SV(kOp3Velocity, 0.6),
    SV(kOp3KeyScale, 0.3),
    SV(kOp4Ratio, 1),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 3),
    SV(kOp4Level, 88),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 1.0),
    SV(kOp4Sustain, 0.2),
    SV(kOp4Release, 0.12),
    SV(kOp4Velocity, 0.5),
    SV(kOp4KeyScale, 0.3),
    SV(kOp5Ratio, 2),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 76),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 0.5),
    SV(kOp5Sustain, 0.1),
    SV(kOp5Release, 0.1),
    SV(kOp5Velocity, 0.6),
    SV(kOp5KeyScale, 0.3),
    SV(kOp6Ratio, 7),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 62),
    SV(kOp6Attack, 0),
    SV(kOp6Decay, 0.2),
    SV(kOp6Sustain, 0),
    SV(kOp6Release, 0.1),
    SV(kOp6Velocity, 0.6),
    SV(kOp6KeyScale, 0.3),
};
constexpr EnginePresetValue kFMStrings[] = {
    SV(kAlgorithm, 1),
    SV(kFeedback, 5),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0.45),
    SV(kOp1Decay, 1.5),
    SV(kOp1Sustain, 0.9),
    SV(kOp1Release, 1.0),
    SV(kOp1Velocity, 0.2),
    SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 85),
    SV(kOp2Attack, 0.6),
    SV(kOp2Decay, 2.0),
    SV(kOp2Sustain, 0.75),
    SV(kOp2Release, 1.0),
    SV(kOp2Velocity, 0.3),
    SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 5),
    SV(kOp3Level, 94),
    SV(kOp3Attack, 0.5),
    SV(kOp3Decay, 1.5),
    SV(kOp3Sustain, 0.9),
    SV(kOp3Release, 1.0),
    SV(kOp3Velocity, 0.2),
    SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, -4),
    SV(kOp4Level, 72),
    SV(kOp4Attack, 0.5),
    SV(kOp4Decay, 1.5),
    SV(kOp4Sustain, 0.8),
    SV(kOp4Release, 1.0),
    SV(kOp4Velocity, 0.3),
    SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 3),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 60),
    SV(kOp5Attack, 0.7),
    SV(kOp5Decay, 2.0),
    SV(kOp5Sustain, 0.6),
    SV(kOp5Release, 1.0),
    SV(kOp5Velocity, 0.3),
    SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 62),
    SV(kOp6Attack, 0.6),
    SV(kOp6Decay, 2.0),
    SV(kOp6Sustain, 0.7),
    SV(kOp6Release, 1.0),
    SV(kOp6Velocity, 0.3),
    SV(kOp6KeyScale, 0.0),
    SV(kLfoPitch, 0.12),
    SV(kLfoRate, 5.2),
    SV(kLfoDelay, 0.8),
    SV(kChorus, 2),
    SV(kChorusMix, 0.6),
};
constexpr EnginePresetValue kOrganTone[] = {
    // The DX7 organ recordings are chords, not single notes, so they cannot be fitted: drawbar-style
    // sine registration kept.
    SV(kAlgorithm, 31),
    SV(kFeedback, 3),
    SV(kOp1Ratio, 0),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 92),
    SV(kOp1Attack, 0),
    SV(kOp1Decay, 0.1),
    SV(kOp1Sustain, 1),
    SV(kOp1Release, 0.06),
    SV(kOp1Velocity, 0.0),
    SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 99),
    SV(kOp2Attack, 0),
    SV(kOp2Decay, 0.1),
    SV(kOp2Sustain, 1),
    SV(kOp2Release, 0.06),
    SV(kOp2Velocity, 0.0),
    SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 0),
    SV(kOp3Level, 88),
    SV(kOp3Attack, 0),
    SV(kOp3Decay, 0.1),
    SV(kOp3Sustain, 1),
    SV(kOp3Release, 0.06),
    SV(kOp3Velocity, 0.0),
    SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 3),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 80),
    SV(kOp4Attack, 0),
    SV(kOp4Decay, 0.1),
    SV(kOp4Sustain, 1),
    SV(kOp4Release, 0.06),
    SV(kOp4Velocity, 0.0),
    SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 4),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 76),
    SV(kOp5Attack, 0),
    SV(kOp5Decay, 0.1),
    SV(kOp5Sustain, 1),
    SV(kOp5Release, 0.06),
    SV(kOp5Velocity, 0.0),
    SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 6),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 70),
    SV(kOp6Attack, 0),
    SV(kOp6Decay, 0.1),
    SV(kOp6Sustain, 1),
    SV(kOp6Release, 0.06),
    SV(kOp6Velocity, 0.0),
    SV(kOp6KeyScale, 0.0),
    SV(kLfoPitch, 0.06),
    SV(kLfoRate, 6.5),
    SV(kLfoAmp, 0.1),
    SV(kVolume, 0.75),
    SV(kChorus, 3),
    SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kWoodFlute[] = {
    SV(kAlgorithm, 4),
    SV(kFeedback, 7),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0.06),
    SV(kOp1Decay, 0.8),
    SV(kOp1Sustain, 0.85),
    SV(kOp1Release, 0.2),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 62),
    SV(kOp2Attack, 0.05),
    SV(kOp2Decay, 0.5),
    SV(kOp2Sustain, 0.5),
    SV(kOp2Release, 0.2),
    SV(kOp2Velocity, 0.5),
    SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 0),
    SV(kOp3Level, 62),
    SV(kOp3Attack, 0.08),
    SV(kOp3Decay, 0.6),
    SV(kOp3Sustain, 0.6),
    SV(kOp3Release, 0.2),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 52),
    SV(kOp4Attack, 0.05),
    SV(kOp4Decay, 0.4),
    SV(kOp4Sustain, 0.4),
    SV(kOp4Release, 0.2),
    SV(kOp4Velocity, 0.4),
    SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 58),
    SV(kOp5Attack, 0.03),
    SV(kOp5Decay, 0.2),
    SV(kOp5Sustain, 0.4),
    SV(kOp5Release, 0.15),
    SV(kOp5Velocity, 0.3),
    SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 9),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 86),
    SV(kOp6Attack, 0.0),
    SV(kOp6Decay, 0.2),
    SV(kOp6Sustain, 0.6),
    SV(kOp6Release, 0.15),
    SV(kOp6Velocity, 0.3),
    SV(kOp6KeyScale, 0.0),
    SV(kLfoPitch, 0.09),
    SV(kLfoRate, 4.8),
    SV(kLfoDelay, 0.5),
};
constexpr EnginePresetValue kHarmonicLead[] = {
    SV(kAlgorithm, 0),
    SV(kFeedback, 6),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 0.01),
    SV(kOp1Decay, 0.8),
    SV(kOp1Sustain, 0.9),
    SV(kOp1Release, 0.25),
    SV(kOp1Velocity, 0.3),
    SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 2),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 82),
    SV(kOp2Attack, 0.0),
    SV(kOp2Decay, 0.8),
    SV(kOp2Sustain, 0.7),
    SV(kOp2Release, 0.25),
    SV(kOp2Velocity, 0.4),
    SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 4),
    SV(kOp3Level, 90),
    SV(kOp3Attack, 0.01),
    SV(kOp3Decay, 0.8),
    SV(kOp3Sustain, 0.9),
    SV(kOp3Release, 0.25),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 0),
    SV(kOp4Level, 78),
    SV(kOp4Attack, 0.0),
    SV(kOp4Decay, 0.6),
    SV(kOp4Sustain, 0.6),
    SV(kOp4Release, 0.25),
    SV(kOp4Velocity, 0.4),
    SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 3),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, 0),
    SV(kOp5Level, 66),
    SV(kOp5Attack, 0.0),
    SV(kOp5Decay, 0.5),
    SV(kOp5Sustain, 0.5),
    SV(kOp5Release, 0.25),
    SV(kOp5Velocity, 0.4),
    SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1),
    SV(kOp6Fine, 0.0),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 60),
    SV(kOp6Attack, 0.0),
    SV(kOp6Decay, 0.4),
    SV(kOp6Sustain, 0.5),
    SV(kOp6Release, 0.25),
    SV(kOp6Velocity, 0.3),
    SV(kOp6KeyScale, 0.0),
    SV(kPlayMode, 1),
    SV(kGlide, 0.07),
    SV(kLfoPitch, 0.11),
    SV(kLfoRate, 5.6),
    SV(kLfoDelay, 0.4),
    SV(kChorus, 1),
    SV(kChorusMix, 0.3),
};
constexpr EnginePresetValue kCrystalPad[] = {
    SV(kAlgorithm, 18),
    SV(kFeedback, 4),
    SV(kOp1Ratio, 1),
    SV(kOp1Fine, 0.0),
    SV(kOp1Detune, 0),
    SV(kOp1Level, 99),
    SV(kOp1Attack, 1.2),
    SV(kOp1Decay, 3.0),
    SV(kOp1Sustain, 0.85),
    SV(kOp1Release, 2.5),
    SV(kOp1Velocity, 0.2),
    SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 3),
    SV(kOp2Fine, 0.0),
    SV(kOp2Detune, 0),
    SV(kOp2Level, 64),
    SV(kOp2Attack, 1.5),
    SV(kOp2Decay, 3.0),
    SV(kOp2Sustain, 0.6),
    SV(kOp2Release, 2.5),
    SV(kOp2Velocity, 0.3),
    SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 7),
    SV(kOp3Fine, 0.0),
    SV(kOp3Detune, 0),
    SV(kOp3Level, 58),
    SV(kOp3Attack, 1.0),
    SV(kOp3Decay, 2.0),
    SV(kOp3Sustain, 0.5),
    SV(kOp3Release, 2.5),
    SV(kOp3Velocity, 0.3),
    SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 2),
    SV(kOp4Fine, 0.0),
    SV(kOp4Detune, 4),
    SV(kOp4Level, 86),
    SV(kOp4Attack, 1.4),
    SV(kOp4Decay, 3.0),
    SV(kOp4Sustain, 0.8),
    SV(kOp4Release, 2.5),
    SV(kOp4Velocity, 0.2),
    SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1),
    SV(kOp5Fine, 0.0),
    SV(kOp5Detune, -4),
    SV(kOp5Level, 86),
    SV(kOp5Attack, 1.3),
    SV(kOp5Decay, 3.0),
    SV(kOp5Sustain, 0.8),
    SV(kOp5Release, 2.5),
    SV(kOp5Velocity, 0.2),
    SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 5),
    SV(kOp6Fine, 0.02),
    SV(kOp6Detune, 0),
    SV(kOp6Level, 56),
    SV(kOp6Attack, 1.6),
    SV(kOp6Decay, 3.0),
    SV(kOp6Sustain, 0.5),
    SV(kOp6Release, 2.5),
    SV(kOp6Velocity, 0.3),
    SV(kOp6KeyScale, 0.0),
    SV(kLfoPitch, 0.05),
    SV(kLfoRate, 0.4),
    SV(kLfoAmp, 0.15),
    SV(kLfoWave, 4),
    SV(kChorus, 2),
    SV(kChorusMix, 0.6),
};
// ---- second batch ----
constexpr EnginePresetValue kBrightEP[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 3), SV(kOp1Sustain, 0), SV(kOp1Release, 0.6), SV(kOp1Velocity, 0.3), SV(kOp1KeyScale, 0.2),
    SV(kOp2Ratio, 14), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 58), SV(kOp2Attack, 0), SV(kOp2Decay, 0.3), SV(kOp2Sustain, 0), SV(kOp2Release, 0.3), SV(kOp2Velocity, 0.6), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 3), SV(kOp3Level, 95), SV(kOp3Attack, 0), SV(kOp3Decay, 2.5), SV(kOp3Sustain, 0), SV(kOp3Release, 0.6), SV(kOp3Velocity, 0.3), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 76), SV(kOp4Attack, 0), SV(kOp4Decay, 1.5), SV(kOp4Sustain, 0.1), SV(kOp4Release, 0.5), SV(kOp4Velocity, 0.5), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, -3), SV(kOp5Level, 80), SV(kOp5Attack, 0), SV(kOp5Decay, 2), SV(kOp5Sustain, 0), SV(kOp5Release, 0.6), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 3), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 52), SV(kOp6Attack, 0), SV(kOp6Decay, 0.6), SV(kOp6Sustain, 0), SV(kOp6Release, 0.4), SV(kOp6Velocity, 0.5), SV(kOp6KeyScale, 0.0),
    SV(kChorus, 1), SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kMellowEP[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 3.5), SV(kOp1Sustain, 0), SV(kOp1Release, 0.7), SV(kOp1Velocity, 0.3), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 68), SV(kOp2Attack, 0), SV(kOp2Decay, 1), SV(kOp2Sustain, 0.2), SV(kOp2Release, 0.5), SV(kOp2Velocity, 0.6), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 2), SV(kOp3Level, 92), SV(kOp3Attack, 0), SV(kOp3Decay, 3), SV(kOp3Sustain, 0), SV(kOp3Release, 0.7), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 55), SV(kOp4Attack, 0), SV(kOp4Decay, 1.2), SV(kOp4Sustain, 0.1), SV(kOp4Release, 0.5), SV(kOp4Velocity, 0.5), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kChorus, 1), SV(kChorusMix, 0.5), SV(kLfoAmp, 0.12), SV(kLfoRate, 4.5), SV(kLfoWave, 4),
};
constexpr EnginePresetValue kSlapBass[] = {
    SV(kAlgorithm, 15), SV(kFeedback, 5),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1.2), SV(kOp1Sustain, 0.4), SV(kOp1Release, 0.15), SV(kOp1Velocity, 0.3), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 84), SV(kOp2Attack, 0), SV(kOp2Decay, 0.25), SV(kOp2Sustain, 0.2), SV(kOp2Release, 0.15), SV(kOp2Velocity, 0.5), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 3), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 70), SV(kOp3Attack, 0), SV(kOp3Decay, 0.15), SV(kOp3Sustain, 0), SV(kOp3Release, 0.1), SV(kOp3Velocity, 0.6), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 60), SV(kOp4Attack, 0), SV(kOp4Decay, 0.3), SV(kOp4Sustain, 0.2), SV(kOp4Release, 0.1), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 0), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 62), SV(kOp5Attack, 0), SV(kOp5Decay, 0.3), SV(kOp5Sustain, 0), SV(kOp5Release, 0.1), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 7), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 48), SV(kOp6Attack, 0), SV(kOp6Decay, 0.08), SV(kOp6Sustain, 0), SV(kOp6Release, 0.05), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kTranspose, -12), SV(kPlayMode, 1),
};
constexpr EnginePresetValue kFMSynthBass[] = {
    SV(kAlgorithm, 0), SV(kFeedback, 4),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1), SV(kOp1Sustain, 1), SV(kOp1Release, 0.1), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 80), SV(kOp2Attack, 0), SV(kOp2Decay, 0.3), SV(kOp2Sustain, 0.3), SV(kOp2Release, 0.1), SV(kOp2Velocity, 0.4), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 0), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 88), SV(kOp3Attack, 0), SV(kOp3Decay, 1), SV(kOp3Sustain, 1), SV(kOp3Release, 0.1), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 58), SV(kOp4Attack, 0), SV(kOp4Decay, 0.2), SV(kOp4Sustain, 0.2), SV(kOp4Release, 0.1), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kTranspose, -12), SV(kPlayMode, 1), SV(kGlide, 0.03),
};
constexpr EnginePresetValue kChurchBells[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 6), SV(kOp1Sustain, 0), SV(kOp1Release, 5), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 3), SV(kOp2Fine, 0.5), SV(kOp2Detune, 0), SV(kOp2Level, 70), SV(kOp2Attack, 0), SV(kOp2Decay, 3), SV(kOp2Sustain, 0), SV(kOp2Release, 3), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2), SV(kOp3Fine, 0.02), SV(kOp3Detune, 0), SV(kOp3Level, 88), SV(kOp3Attack, 0), SV(kOp3Decay, 5), SV(kOp3Sustain, 0), SV(kOp3Release, 4), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 5), SV(kOp4Fine, 0.2), SV(kOp4Detune, 0), SV(kOp4Level, 55), SV(kOp4Attack, 0), SV(kOp4Decay, 2), SV(kOp4Sustain, 0), SV(kOp4Release, 2), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 0), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 80), SV(kOp5Attack, 0), SV(kOp5Decay, 6), SV(kOp5Sustain, 0), SV(kOp5Release, 5), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 4), SV(kOp6Fine, 0.07), SV(kOp6Detune, 0), SV(kOp6Level, 45), SV(kOp6Attack, 0), SV(kOp6Decay, 1.5), SV(kOp6Sustain, 0), SV(kOp6Release, 1.5), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kChorus, 1), SV(kChorusMix, 0.3),
};
constexpr EnginePresetValue kVibraphone[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 3.5), SV(kOp1Sustain, 0), SV(kOp1Release, 1), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 4), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 45), SV(kOp2Attack, 0), SV(kOp2Decay, 0.6), SV(kOp2Sustain, 0), SV(kOp2Release, 0.5), SV(kOp2Velocity, 0.5), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 2), SV(kOp3Level, 80), SV(kOp3Attack, 0), SV(kOp3Decay, 3), SV(kOp3Sustain, 0), SV(kOp3Release, 1), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 40), SV(kOp4Attack, 0), SV(kOp4Decay, 1), SV(kOp4Sustain, 0), SV(kOp4Release, 0.5), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kLfoAmp, 0.25), SV(kLfoRate, 5), SV(kLfoWave, 4), SV(kChorus, 1), SV(kChorusMix, 0.3),
};
constexpr EnginePresetValue kKalimbaFM[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 0.9), SV(kOp1Sustain, 0), SV(kOp1Release, 0.5), SV(kOp1Velocity, 0.4), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 7), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 50), SV(kOp2Attack, 0), SV(kOp2Decay, 0.15), SV(kOp2Sustain, 0), SV(kOp2Release, 0.1), SV(kOp2Velocity, 0.6), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 3), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 70), SV(kOp3Attack, 0), SV(kOp3Decay, 0.5), SV(kOp3Sustain, 0), SV(kOp3Release, 0.3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 40), SV(kOp4Attack, 0), SV(kOp4Decay, 0.2), SV(kOp4Sustain, 0), SV(kOp4Release, 0.1), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
};
constexpr EnginePresetValue kHarpsiPluck[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1.6), SV(kOp1Sustain, 0), SV(kOp1Release, 0.3), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 3), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 85), SV(kOp2Attack, 0), SV(kOp2Decay, 0.6), SV(kOp2Sustain, 0), SV(kOp2Release, 0.2), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.3),
    SV(kOp3Ratio, 2), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 80), SV(kOp3Attack, 0), SV(kOp3Decay, 1.2), SV(kOp3Sustain, 0), SV(kOp3Release, 0.3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 5), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 70), SV(kOp4Attack, 0), SV(kOp4Decay, 0.3), SV(kOp4Sustain, 0), SV(kOp4Release, 0.2), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 4), SV(kOp5Level, 85), SV(kOp5Attack, 0), SV(kOp5Decay, 1.4), SV(kOp5Sustain, 0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 60), SV(kOp6Attack, 0), SV(kOp6Decay, 0.4), SV(kOp6Sustain, 0), SV(kOp6Release, 0.2), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
};
constexpr EnginePresetValue kPipeOrgan[] = {
    SV(kAlgorithm, 31), SV(kFeedback, 0),
    SV(kOp1Ratio, 0), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 85), SV(kOp1Attack, 0.02), SV(kOp1Decay, 1), SV(kOp1Sustain, 1), SV(kOp1Release, 0.25), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 99), SV(kOp2Attack, 0.02), SV(kOp2Decay, 1), SV(kOp2Sustain, 1), SV(kOp2Release, 0.25), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 90), SV(kOp3Attack, 0.02), SV(kOp3Decay, 1), SV(kOp3Sustain, 1), SV(kOp3Release, 0.25), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 3), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 72), SV(kOp4Attack, 0.02), SV(kOp4Decay, 1), SV(kOp4Sustain, 1), SV(kOp4Release, 0.25), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 4), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 70), SV(kOp5Attack, 0.02), SV(kOp5Decay, 1), SV(kOp5Sustain, 1), SV(kOp5Release, 0.25), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 8), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 58), SV(kOp6Attack, 0.02), SV(kOp6Decay, 1), SV(kOp6Sustain, 1), SV(kOp6Release, 0.25), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kVolume, 0.7), SV(kChorus, 1), SV(kChorusMix, 0.3),
};
constexpr EnginePresetValue kJazzOrgan[] = {
    SV(kAlgorithm, 31), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1), SV(kOp1Sustain, 1), SV(kOp1Release, 0.08), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 2), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 85), SV(kOp2Attack, 0), SV(kOp2Decay, 1), SV(kOp2Sustain, 1), SV(kOp2Release, 0.08), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 3), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 80), SV(kOp3Attack, 0), SV(kOp3Decay, 1), SV(kOp3Sustain, 1), SV(kOp3Release, 0.08), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 4), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 60), SV(kOp4Attack, 0), SV(kOp4Decay, 1), SV(kOp4Sustain, 1), SV(kOp4Release, 0.08), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 0), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 82), SV(kOp5Attack, 0), SV(kOp5Decay, 1), SV(kOp5Sustain, 1), SV(kOp5Release, 0.08), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 8), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 48), SV(kOp6Attack, 0), SV(kOp6Decay, 0.25), SV(kOp6Sustain, 0), SV(kOp6Release, 0.05), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kVolume, 0.7), SV(kLfoAmp, 0.1), SV(kLfoRate, 6.5), SV(kChorus, 3), SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kBrassSwell[] = {
    SV(kAlgorithm, 21), SV(kFeedback, 2),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0.15), SV(kOp1Decay, 0.8), SV(kOp1Sustain, 0.8), SV(kOp1Release, 0.3), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 80), SV(kOp2Attack, 0.2), SV(kOp2Decay, 0.6), SV(kOp2Sustain, 0.6), SV(kOp2Release, 0.3), SV(kOp2Velocity, 0.4), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 3), SV(kOp3Level, 95), SV(kOp3Attack, 0.15), SV(kOp3Decay, 0.8), SV(kOp3Sustain, 0.8), SV(kOp3Release, 0.3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, -3), SV(kOp4Level, 90), SV(kOp4Attack, 0.15), SV(kOp4Decay, 0.8), SV(kOp4Sustain, 0.8), SV(kOp4Release, 0.3), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 2), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 68), SV(kOp5Attack, 0.2), SV(kOp5Decay, 0.8), SV(kOp5Sustain, 0.8), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 75), SV(kOp6Attack, 0.2), SV(kOp6Decay, 0.5), SV(kOp6Sustain, 0.5), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kVolume, 0.7), SV(kLfoPitch, 0.05), SV(kLfoDelay, 0.6),
};
constexpr EnginePresetValue kReedLead[] = {
    SV(kAlgorithm, 0), SV(kFeedback, 3),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0.05), SV(kOp1Decay, 1), SV(kOp1Sustain, 0.9), SV(kOp1Release, 0.2), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 3), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 62), SV(kOp2Attack, 0.08), SV(kOp2Decay, 1), SV(kOp2Sustain, 0.7), SV(kOp2Release, 0.2), SV(kOp2Velocity, 0.4), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 0), SV(kOp3Attack, 0.0), SV(kOp3Decay, 1.0), SV(kOp3Sustain, 1.0), SV(kOp3Release, 0.3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 0), SV(kOp4Attack, 0.0), SV(kOp4Decay, 1.0), SV(kOp4Sustain, 1.0), SV(kOp4Release, 0.3), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kLfoPitch, 0.08), SV(kLfoDelay, 0.5), SV(kLfoRate, 5.5), SV(kPlayMode, 1), SV(kGlide, 0.05),
};
constexpr EnginePresetValue kBowedPad[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 1), SV(kOp1Decay, 3), SV(kOp1Sustain, 0.9), SV(kOp1Release, 2), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 70), SV(kOp2Attack, 1.5), SV(kOp2Decay, 3), SV(kOp2Sustain, 0.6), SV(kOp2Release, 2), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 5), SV(kOp3Level, 95), SV(kOp3Attack, 1), SV(kOp3Decay, 3), SV(kOp3Sustain, 0.9), SV(kOp3Release, 2), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 2), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 58), SV(kOp4Attack, 1.5), SV(kOp4Decay, 3), SV(kOp4Sustain, 0.5), SV(kOp4Release, 2), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, -5), SV(kOp5Level, 90), SV(kOp5Attack, 1), SV(kOp5Decay, 3), SV(kOp5Sustain, 0.9), SV(kOp5Release, 2), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 3), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 50), SV(kOp6Attack, 1.5), SV(kOp6Decay, 3), SV(kOp6Sustain, 0.4), SV(kOp6Release, 2), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kVolume, 0.7), SV(kChorus, 2), SV(kChorusMix, 0.6),
};
constexpr EnginePresetValue kIcePad[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 1.5), SV(kOp1Decay, 4), SV(kOp1Sustain, 0.8), SV(kOp1Release, 3), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 7), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 52), SV(kOp2Attack, 2), SV(kOp2Decay, 4), SV(kOp2Sustain, 0.5), SV(kOp2Release, 3), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2), SV(kOp3Fine, 0.0), SV(kOp3Detune, 3), SV(kOp3Level, 85), SV(kOp3Attack, 1.2), SV(kOp3Decay, 4), SV(kOp3Sustain, 0.8), SV(kOp3Release, 3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 5), SV(kOp4Fine, 0.02), SV(kOp4Detune, 0), SV(kOp4Level, 45), SV(kOp4Attack, 2), SV(kOp4Decay, 3), SV(kOp4Sustain, 0.4), SV(kOp4Release, 3), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kChorus, 3), SV(kChorusMix, 0.5), SV(kLfoAmp, 0.1), SV(kLfoRate, 0.5), SV(kLfoWave, 4),
};
constexpr EnginePresetValue kMetalPluck[] = {
    SV(kAlgorithm, 0), SV(kFeedback, 7),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1.2), SV(kOp1Sustain, 0), SV(kOp1Release, 0.4), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 3), SV(kOp2Fine, 0.41), SV(kOp2Detune, 0), SV(kOp2Level, 85), SV(kOp2Attack, 0), SV(kOp2Decay, 0.4), SV(kOp2Sustain, 0), SV(kOp2Release, 0.3), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 80), SV(kOp3Attack, 0), SV(kOp3Decay, 1), SV(kOp3Sustain, 0), SV(kOp3Release, 0.4), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 5), SV(kOp4Fine, 0.2), SV(kOp4Detune, 0), SV(kOp4Level, 68), SV(kOp4Attack, 0), SV(kOp4Decay, 0.3), SV(kOp4Sustain, 0), SV(kOp4Release, 0.2), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
};
constexpr EnginePresetValue kHollowLead[] = {
    SV(kAlgorithm, 0), SV(kFeedback, 2),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0.01), SV(kOp1Decay, 1), SV(kOp1Sustain, 0.9), SV(kOp1Release, 0.2), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 2), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 76), SV(kOp2Attack, 0), SV(kOp2Decay, 1), SV(kOp2Sustain, 0.8), SV(kOp2Release, 0.2), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 0), SV(kOp3Attack, 0.0), SV(kOp3Decay, 1.0), SV(kOp3Sustain, 1.0), SV(kOp3Release, 0.3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 0), SV(kOp4Attack, 0.0), SV(kOp4Decay, 1.0), SV(kOp4Sustain, 1.0), SV(kOp4Release, 0.3), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kPlayMode, 1), SV(kGlide, 0.06), SV(kLfoPitch, 0.08), SV(kLfoDelay, 0.4),
};
constexpr EnginePresetValue kBrightLead[] = {
    SV(kAlgorithm, 0), SV(kFeedback, 6),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0.01), SV(kOp1Decay, 1), SV(kOp1Sustain, 0.9), SV(kOp1Release, 0.25), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 88), SV(kOp2Attack, 0), SV(kOp2Decay, 2), SV(kOp2Sustain, 0.8), SV(kOp2Release, 0.25), SV(kOp2Velocity, 0.3), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.0), SV(kOp3Detune, 3), SV(kOp3Level, 90), SV(kOp3Attack, 0.01), SV(kOp3Decay, 1), SV(kOp3Sustain, 0.9), SV(kOp3Release, 0.25), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 70), SV(kOp4Attack, 0), SV(kOp4Decay, 1), SV(kOp4Sustain, 0.7), SV(kOp4Release, 0.25), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 60), SV(kOp5Attack, 0), SV(kOp5Decay, 1), SV(kOp5Sustain, 0.6), SV(kOp5Release, 0.25), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 55), SV(kOp6Attack, 0), SV(kOp6Decay, 1), SV(kOp6Sustain, 0.6), SV(kOp6Release, 0.25), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kPlayMode, 1), SV(kGlide, 0.05), SV(kLfoPitch, 0.1), SV(kLfoDelay, 0.5), SV(kChorus, 1), SV(kChorusMix, 0.3), SV(kVolume, 0.8),
};
constexpr EnginePresetValue kLogDrum[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 0.4), SV(kOp1Sustain, 0), SV(kOp1Release, 0.3), SV(kOp1Velocity, 0.4), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 0), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 60), SV(kOp2Attack, 0), SV(kOp2Decay, 0.05), SV(kOp2Sustain, 0), SV(kOp2Release, 0.05), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 1), SV(kOp3Fine, 0.52), SV(kOp3Detune, 0), SV(kOp3Level, 70), SV(kOp3Attack, 0), SV(kOp3Decay, 0.25), SV(kOp3Sustain, 0), SV(kOp3Release, 0.2), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 0), SV(kOp4Attack, 0.0), SV(kOp4Decay, 1.0), SV(kOp4Sustain, 1.0), SV(kOp4Release, 0.3), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
};
constexpr EnginePresetValue kToyPiano[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1.2), SV(kOp1Sustain, 0), SV(kOp1Release, 0.4), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 9), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 60), SV(kOp2Attack, 0), SV(kOp2Decay, 0.1), SV(kOp2Sustain, 0), SV(kOp2Release, 0.1), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 4), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 62), SV(kOp3Attack, 0), SV(kOp3Decay, 0.6), SV(kOp3Sustain, 0), SV(kOp3Release, 0.3), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 0), SV(kOp4Attack, 0.0), SV(kOp4Decay, 1.0), SV(kOp4Sustain, 1.0), SV(kOp4Release, 0.3), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
};
constexpr EnginePresetValue kNylonPluck[] = {
    SV(kAlgorithm, 4), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 2), SV(kOp1Sustain, 0), SV(kOp1Release, 0.4), SV(kOp1Velocity, 0.4), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 74), SV(kOp2Attack, 0), SV(kOp2Decay, 0.4), SV(kOp2Sustain, 0), SV(kOp2Release, 0.3), SV(kOp2Velocity, 0.5), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 70), SV(kOp3Attack, 0), SV(kOp3Decay, 1), SV(kOp3Sustain, 0), SV(kOp3Release, 0.4), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 50), SV(kOp4Attack, 0), SV(kOp4Decay, 0.2), SV(kOp4Sustain, 0), SV(kOp4Release, 0.2), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kChorus, 1), SV(kChorusMix, 0.3),
};
constexpr EnginePresetValue kGrowlBass[] = {
    SV(kAlgorithm, 0), SV(kFeedback, 5),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0), SV(kOp1Decay, 1), SV(kOp1Sustain, 1), SV(kOp1Release, 0.1), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 2), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 88), SV(kOp2Attack, 0), SV(kOp2Decay, 0.5), SV(kOp2Sustain, 0.5), SV(kOp2Release, 0.1), SV(kOp2Velocity, 0.3), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 0), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 90), SV(kOp3Attack, 0), SV(kOp3Decay, 1), SV(kOp3Sustain, 1), SV(kOp3Release, 0.1), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 1), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 70), SV(kOp4Attack, 0), SV(kOp4Decay, 0.4), SV(kOp4Sustain, 0.4), SV(kOp4Release, 0.1), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 1), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 0), SV(kOp5Attack, 0.0), SV(kOp5Decay, 1.0), SV(kOp5Sustain, 1.0), SV(kOp5Release, 0.3), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 0), SV(kOp6Attack, 0.0), SV(kOp6Decay, 1.0), SV(kOp6Sustain, 1.0), SV(kOp6Release, 0.3), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kTranspose, -12), SV(kPlayMode, 1), SV(kGlide, 0.04),
};
constexpr EnginePresetValue kSpaceChoir[] = {
    SV(kAlgorithm, 21), SV(kFeedback, 0),
    SV(kOp1Ratio, 1), SV(kOp1Fine, 0.0), SV(kOp1Detune, 0), SV(kOp1Level, 99), SV(kOp1Attack, 0.6), SV(kOp1Decay, 2), SV(kOp1Sustain, 0.9), SV(kOp1Release, 2), SV(kOp1Velocity, 0.0), SV(kOp1KeyScale, 0.0),
    SV(kOp2Ratio, 1), SV(kOp2Fine, 0.0), SV(kOp2Detune, 0), SV(kOp2Level, 50), SV(kOp2Attack, 0.8), SV(kOp2Decay, 2), SV(kOp2Sustain, 0.6), SV(kOp2Release, 2), SV(kOp2Velocity, 0.0), SV(kOp2KeyScale, 0.0),
    SV(kOp3Ratio, 2), SV(kOp3Fine, 0.0), SV(kOp3Detune, 0), SV(kOp3Level, 80), SV(kOp3Attack, 0.7), SV(kOp3Decay, 2), SV(kOp3Sustain, 0.8), SV(kOp3Release, 2), SV(kOp3Velocity, 0.0), SV(kOp3KeyScale, 0.0),
    SV(kOp4Ratio, 3), SV(kOp4Fine, 0.0), SV(kOp4Detune, 0), SV(kOp4Level, 68), SV(kOp4Attack, 0.7), SV(kOp4Decay, 2), SV(kOp4Sustain, 0.7), SV(kOp4Release, 2), SV(kOp4Velocity, 0.0), SV(kOp4KeyScale, 0.0),
    SV(kOp5Ratio, 5), SV(kOp5Fine, 0.0), SV(kOp5Detune, 0), SV(kOp5Level, 58), SV(kOp5Attack, 0.8), SV(kOp5Decay, 2), SV(kOp5Sustain, 0.6), SV(kOp5Release, 2), SV(kOp5Velocity, 0.0), SV(kOp5KeyScale, 0.0),
    SV(kOp6Ratio, 1), SV(kOp6Fine, 0.0), SV(kOp6Detune, 0), SV(kOp6Level, 40), SV(kOp6Attack, 0.8), SV(kOp6Decay, 2), SV(kOp6Sustain, 0.5), SV(kOp6Release, 2), SV(kOp6Velocity, 0.0), SV(kOp6KeyScale, 0.0),
    SV(kVolume, 0.75), SV(kLfoPitch, 0.05), SV(kLfoRate, 4.8), SV(kChorus, 2), SV(kChorusMix, 0.7),
};
#undef SV
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kFm6Presets[] = {
    PRESET("Tine Piano", kTinePiano),
    PRESET("Glass Keys", kGlassKeys),
    PRESET("Solid Bass", kSolidBass),
    PRESET("Brass Section", kBrassSection),
    PRESET("Tubular Bell", kTubularBell),
    PRESET("Marimba", kMarimba),
    PRESET("Clavi Pluck", kClaviPluck),
    PRESET("FM Strings", kFMStrings),
    PRESET("Organ Tone", kOrganTone),
    PRESET("Wood Flute", kWoodFlute),
    PRESET("Harmonic Lead", kHarmonicLead),
    PRESET("Crystal Pad", kCrystalPad),
    PRESET("Bright EP", kBrightEP),
    PRESET("Mellow EP", kMellowEP),
    PRESET("Slap Bass", kSlapBass),
    PRESET("FM Synth Bass", kFMSynthBass),
    PRESET("Church Bells", kChurchBells),
    PRESET("Vibraphone", kVibraphone),
    PRESET("Kalimba FM", kKalimbaFM),
    PRESET("Harpsi Pluck", kHarpsiPluck),
    PRESET("Pipe Organ", kPipeOrgan),
    PRESET("Jazz Organ", kJazzOrgan),
    PRESET("Brass Swell", kBrassSwell),
    PRESET("Reed Lead", kReedLead),
    PRESET("Bowed Pad", kBowedPad),
    PRESET("Ice Pad", kIcePad),
    PRESET("Metal Pluck", kMetalPluck),
    PRESET("Hollow Lead", kHollowLead),
    PRESET("Bright Lead", kBrightLead),
    PRESET("Log Drum", kLogDrum),
    PRESET("Toy Piano", kToyPiano),
    PRESET("Nylon Pluck", kNylonPluck),
    PRESET("Growl Bass", kGrowlBass),
    PRESET("Space Choir", kSpaceChoir),
};
#undef PRESET
} // namespace

std::span<const EnginePreset> fm6Presets()
{
    return kFm6Presets;
}

std::unique_ptr<InstrumentType> createFm6Synth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "FM6",
                      .createMetadata = &Fm6SynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<Fm6SynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
