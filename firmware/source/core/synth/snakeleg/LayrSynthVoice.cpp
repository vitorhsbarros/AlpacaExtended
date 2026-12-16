// Snake Leg: LAYR, a layered partial synth engine.
//
// Original design in the late-80s "synth partials + short attacks" style. A voice has two
// Tones (Upper, Lower) of two Partials each. A partial plays a synth wave (Saw, Square, Sine,
// Tri), a short attack one-shot (Strike, Glass, ...) or a pitched loop (Air, Vox, ...), through
// its own 12 dB low-pass and envelope. Each Tone joins its two partials with a Structure
// (mix, ring modulation, or both) and can add an extra attack one-shot on top, so a soft
// synth sustain gets a sharp, detailed start. All one-shots and loops are synthesized by
// tests/synthEngines/make_layr_tables.py (LayrTables.h, 303 KB in flash): no sampled or ROM data.
// Stereo: each Tone has its own pan; the shared chorus runs once per instrument on the mixdown.
//
// Cost notes: per sample, one oscillator or table read and (unless bypassed) one SVF per
// active partial; envelopes, LFO and filter coefficients run every kChunk samples. Partials
// with Level 0 or a finished envelope are skipped.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "LayrSynthVoice.h"
#include "EngineChorus.h"
#include "EngineDsp.h"
#include "LayrTables.h"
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

// Per partial: Wave, Pitch, Fine, Level, Cutoff, Resonance, Env>Cut, Attack, Decay, Sustain, Release.
constexpr int kPartialParams = 11;
#define LAYR_PARTIAL(n)                                                                                    \
    kP##n##Wave, kP##n##Pitch, kP##n##Fine, kP##n##Level, kP##n##Cutoff, kP##n##Reso, kP##n##EnvCut,      \
      kP##n##Attack, kP##n##Decay, kP##n##Sustain, kP##n##Release
enum class LyParamId : int
{
    LAYR_PARTIAL(1), LAYR_PARTIAL(2), LAYR_PARTIAL(3), LAYR_PARTIAL(4),
    kUStruct, kUAttack, kUAttackLvl, kUPan, kLStruct, kLAttack, kLAttackLvl, kLPan, kBalance,
    kLfoRate, kVibrato, kLfoDelay, kLfoBright,
    kChorusMode, kChorusMix,
    kPlayMode, kGlide, kBendRange, kTranspose, kVelocity, kBrightVel, kVolume,
};
#undef LAYR_PARTIAL

constexpr int kChunk = 16;
constexpr int kSynthWaves = 4;
constexpr int kWaveCount = kSynthWaves + layr::kShots + layr::kLoops;
constexpr std::array<const char*, kWaveCount> kWaveNames = {
    "Saw", "Square", "Sine", "Tri",
    "Strike", "Glass", "Chime", "Breath", "Chiff", "Pluck", "Mallet", "Spark",
    "Air", "Vox", "Shimmer", "Noise",
};
constexpr std::array<const char*, 3> kStructNames = { "1 + 2", "1 + Ring", "Ring" };
constexpr std::array<const char*, layr::kShots + 1> kAttackNames = {
    "Off", "Strike", "Glass", "Chime", "Breath", "Chiff", "Pluck", "Mallet", "Spark",
};
constexpr std::array<const char*, 2> kPlayModeNames = { "Retrig", "Legato" };

inline int enumIdx(Patch::optional_paramvalue_t v, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*v)), 0, maxIdx);
}

inline float blep(float t, float dt)
{
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.f;
    }
    if (t > 1.f - dt)
    {
        t = (t - 1.f) / dt;
        return t * t + t + t + 1.f;
    }
    return 0.f;
}
inline float fracf(float x) { return x - static_cast<float>(static_cast<int>(x)); }

struct Partial
{
    // settings
    int wave = 0;
    float pitchSt = 0.f, fineSt = 0.f, level = 0.f;
    float cutoff = 1.f, reso = 0.f, envCut = 0.f;
    Adsr env;
    // state
    float phase = 0.f, inc = 0.f;
    float pos = 0.f;
    Svf svf;
    float g = 0.5f, k = 2.f, a1 = 0.5f;
    bool filterOn = false;
    float amp = 0.f, ampStep = 0.f;
    bool shotDone = false;

    bool silent() const { return level <= 0.f || env.stage == Adsr::Stage::kIdle || shotDone; }

    void start(bool hard)
    {
        if (hard)
        {
            phase = 0.f;
            svf.reset();
            amp = 0.f;
            env.level = 0.f;
        }
        pos = 0.f;
        shotDone = false;
        env.gateOn();
    }

    // One sample of the raw source (no envelope).
    inline float source()
    {
        if (wave < kSynthWaves)
        {
            phase += inc;
            if (phase >= 1.f) phase -= 1.f;
            switch (wave)
            {
                case 0: return 2.f * phase - 1.f - blep(phase, inc);
                case 1:
                {
                    const float p2 = fracf(phase + 0.5f);
                    return (phase < 0.5f ? 1.f : -1.f) + blep(phase, inc) - blep(p2, inc);
                }
                case 2: return sin2pi(phase);
                default: return phase < 0.5f ? 4.f * phase - 1.f : 3.f - 4.f * phase;
            }
        }
        if (wave < kSynthWaves + layr::kShots)
        {
            const int i = static_cast<int>(pos);
            if (i >= layr::kShotLen - 1)
            {
                shotDone = true;
                return 0.f;
            }
            const int16_t* d = layr::kShotData[wave - kSynthWaves];
            const float f = pos - static_cast<float>(i);
            pos += inc;
            return (d[i] + f * (d[i + 1] - d[i])) * (1.f / 32768.f);
        }
        const int16_t* d = layr::kLoopData[wave - kSynthWaves - layr::kShots];
        const int i = static_cast<int>(pos);
        const int j = i + 1 < layr::kLoopLen ? i + 1 : 0;
        const float f = pos - static_cast<float>(i);
        pos += inc;
        if (pos >= static_cast<float>(layr::kLoopLen)) pos -= static_cast<float>(layr::kLoopLen);
        return (d[i] + f * (d[j] - d[i])) * (1.f / 32768.f);
    }

    inline float tick()
    {
        float s = source();
        if (filterOn)
        {
            float bp, hp;
            s = svf.tick(s, g, k, a1, bp, hp);
        }
        amp += ampStep;
        return s * amp;
    }
};

// A one-shot attack layered on top of a Tone.
struct AttackLayer
{
    int shot = -1; // -1 = off
    float level = 0.f;
    float pos = 0.f, inc = 1.f;
    bool running = false;
    inline float tick()
    {
        const int i = static_cast<int>(pos);
        if (i >= layr::kShotLen - 1)
        {
            running = false;
            return 0.f;
        }
        const int16_t* d = layr::kShotData[shot];
        const float f = pos - static_cast<float>(i);
        pos += inc;
        return (d[i] + f * (d[i + 1] - d[i])) * (1.f / 32768.f) * level;
    }
};

class LayrSynthVoice : public sdk::CustomSynthVoice<LayrSynthVoice, LyParamId>
{
  public:
    explicit LayrSynthVoice(int /*voiceIdx*/)
    {
        for (auto& p : part)
        {
            p.env.setAttack(0.005f); p.env.setDecay(1.f); p.env.sustain = 0.7f; p.env.setRelease(0.8f);
        }
        part[0].level = 0.8f;
        part[2].level = 0.8f;
        updatePan();
    }

    bool isActive() final
    {
        for (const auto& p : part)
            if (!p.silent()) return true;
        return atk[0].running || atk[1].running;
    }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/, note_t note, float vel, bool isLegatoStep) final
    {
        targetNote = static_cast<float>(note);
        const bool wasIdle = !isActive();
        if (wasIdle || glideSec <= 0.001f) currentNote = targetNote;
        if (isLegatoStep && !wasIdle) return;
        velocity = vel;
        velGain = 1.f - velAmt * (1.f - vel);
        for (auto& p : part) p.start(wasIdle);
        for (auto& a : atk)
        {
            a.pos = 0.f;
            a.running = a.shot >= 0 && a.level > 0.f;
        }
        lfoDelayLevel = lfoDelayInc >= 1.f ? 1.f : 0.f;
        if (wasIdle) lfoPhase = 0.f;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        for (auto& p : part) p.env.gateOff();
    }

    void renderVoiceAudio(const InstrumentVoiceContext& /*ctx*/,
                          [[maybe_unused]] std::optional<AudioBufferStereoRef> inputBuffer,
                          AudioBufferStereoRef outputBuffer,
                          std::span<AudioBufferRef> /*auxOutBuffer*/) final
    {
        auto outL = outputBuffer[0];
        auto outR = outputBuffer[1];
        if (!isActive())
        {
            std::fill(outL.begin(), outL.end(), 0.0f);
            std::fill(outR.begin(), outR.end(), 0.0f);
            return;
        }
        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick();
            for (int t = 0; t < 2; ++t)
            {
                Partial& p1 = part[2 * t];
                Partial& p2 = part[2 * t + 1];
                const bool on1 = !p1.silent(), on2 = !p2.silent();
                const int st = structure[t];
                const bool atkOn = atk[t].running;
                float* buf = toneBuf[t];
                for (int n = 0; n < kChunk; ++n)
                {
                    const float a = on1 ? p1.tick() : 0.f;
                    const float b = on2 ? p2.tick() : 0.f;
                    float y;
                    if (st == 0) y = a + b;
                    else if (st == 1) y = a + 2.f * a * b;
                    else y = 2.f * a * b;
                    if (atkOn) y += atk[t].tick();
                    buf[n] = y;
                }
            }
            // Output band limit like a 32 kHz-rate late-80s synth's converter: flat to about
            // 10 kHz, -3 dB at 15 kHz, nothing left above 20 kHz (2-pole Butterworth per Tone).
            for (int t = 0; t < 2; ++t)
            {
                float* buf = toneBuf[t];
                float z1 = bandZ[t][0], z2 = bandZ[t][1];
                for (int n = 0; n < kChunk; ++n)
                {
                    const float x = buf[n];
                    const float y = kBandB0 * x + z1;
                    z1 = kBandB1 * x - kBandA1 * y + z2;
                    z2 = kBandB0 * x - kBandA2 * y;
                    buf[n] = y;
                }
                bandZ[t][0] = z1;
                bandZ[t][1] = z2;
            }
            for (int n = 0; n < kChunk; ++n)
            {
                outL[c0 + n] = toneBuf[0][n] * gainL[0] + toneBuf[1][n] * gainL[1];
                outR[c0 + n] = toneBuf[0][n] * gainR[0] + toneBuf[1][n] * gainR[1];
            }
        }
    }

    void renderPostProcessAudio(const InstrumentVoiceContext& /*ctx*/, AudioBufferStereoRef outputBuffer) final
    {
        chorusProcess(getPatch() != nullptr ? static_cast<const void*>(getPatch()) : this, chorusMode, chorusMix,
                      outputBuffer);
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  public:
    static constexpr float kBandB0 = 0.481160f, kBandB1 = 0.962321f, kBandA1 = 0.672067f, kBandA2 = 0.252574f;
    float bandZ[2][2] = { { 0.f, 0.f }, { 0.f, 0.f } };

    void controlTick()
    {
        const float dt = kChunk * kInvSr;
        lfoPhase += lfoRateHz * dt;
        lfoPhase -= std::floor(lfoPhase);
        lfoDelayLevel = std::min(1.f, lfoDelayLevel + lfoDelayInc * kChunk);
        const float lfo = sin2pi(lfoPhase) * lfoDelayLevel;

        currentNote = targetNote + (currentNote - targetNote) * glideChunk;
        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float note = currentNote + transposeSt + bend + lfo * vibratoSt;
        const float keyOct = (currentNote - 60.f) / 12.f;
        for (int i = 0; i < 4; ++i)
        {
            Partial& p = part[i];
            if (p.silent())
            {
                p.amp = 0.f;
                p.ampStep = 0.f;
                continue;
            }
            const float f = sdk::kNoteA4Freq * std::exp2((note + p.pitchSt + p.fineSt - kNoteA4) / 12.f);
            if (p.wave < kSynthWaves) p.inc = std::min(0.45f, f * kInvSr);
            else p.inc = f * (1.f / layr::kRefHz);
            const float e = p.env.tickChunk();
            p.filterOn = p.cutoff < 0.995f || p.envCut != 0.f || lfoBright > 0.f;
            if (p.filterOn)
            {
                float oct = p.cutoff * 9.3f + p.envCut * 6.f * e + 0.5f * keyOct + lfo * lfoBright * 1.5f +
                            brightVel * 3.f * (velocity - 0.7f);
                oct = std::clamp(oct, 0.f, 9.3f);
                const float fc = std::min(40.f * std::exp2(oct), 0.45f * kSr);
                p.g = std::tan(kPi * fc * kInvSr);
                p.k = 2.f - 1.9f * p.reso;
                p.a1 = 1.f / (1.f + p.g * (p.g + p.k));
            }
            const float target = e * p.level * velGain;
            p.ampStep = (target - p.amp) * (1.f / kChunk);
        }
        for (auto& a : atk)
        {
            if (a.running) a.inc = sdk::kNoteA4Freq * std::exp2((note - kNoteA4) / 12.f) * (1.f / layr::kRefHz);
        }
    }

    void updatePan()
    {
        // Balance: -1 = Upper only, +1 = Lower only. Constant-power pan per Tone.
        const float bal[2] = { std::min(1.f, 1.f - balance), std::min(1.f, 1.f + balance) };
        for (int t = 0; t < 2; ++t)
        {
            const float a = (pan[t] + 1.f) * 0.125f; // 0..0.25 of a turn
            const float g = volume * bal[t] * 0.3f * 1.4142f;
            gainL[t] = g * sin2pi(a + 0.25f);
            gainR[t] = g * sin2pi(a);
        }
    }

    // ---- parameters ----
    std::array<Partial, 4> part;
    std::array<AttackLayer, 2> atk;
    int structure[2] = { 0, 0 };
    float pan[2] = { 0.f, 0.f };
    float balance = 0.f;
    float lfoRateHz = 5.f, vibratoSt = 0.f, lfoDelayInc = 1.f, lfoBright = 0.f;
    int chorusMode = 2;
    float chorusMix = 0.5f;
    float glideSec = 0.f, glideChunk = 0.f;
    float bendRange = 2.f, transposeSt = 0.f, velAmt = 0.5f, brightVel = 0.f, volume = 1.f;

    // ---- state ----
    float gainL[2] = { 0.3f, 0.3f }, gainR[2] = { 0.3f, 0.3f };
    float toneBuf[2][kChunk] = {};
    float velocity = 1.f, velGain = 1.f;
    float lfoPhase = 0.f, lfoDelayLevel = 1.f;
    float currentNote = 60.f, targetNote = 60.f;
};

using PH = sdk::ParamHelper<LayrSynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createFrequencyFormatter;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;
using V = LayrSynthVoice;
using X = Patch::optional_paramvalue_t;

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

template<size_t N>
Patch::Metadata::Param enumParam(const char* name, const std::array<const char*, N>& names, int def, CC cc = std::nullopt)
{
    return { .displayName = name, .defaultValue = static_cast<float>(def), .minValue = 0,
             .maxValue = static_cast<Patch::paramvalue_short_t>(N - 1), .isEnum = true, .midiCC = cc,
             .valueFormatter = [&names](const Patch&, Patch::paramvalue_t v)
             { return std::string(names[std::clamp<int>(static_cast<int>(std::lround(v)), 0, N - 1)]); } };
}

Patch::Metadata::Param intParam(const char* name, float def, float min, float max, const char* unit)
{
    return { .displayName = name, .defaultValue = def, .minValue = static_cast<Patch::paramvalue_short_t>(min),
             .maxValue = static_cast<Patch::paramvalue_short_t>(max),
             .valueFormatter = [unit](const Patch&, Patch::paramvalue_t v)
             {
                 const int i = static_cast<int>(std::lround(v));
                 return i > 0 ? fmt::format("+{}{}", i, unit) : fmt::format("{}{}", i, unit);
             } };
}

CC cc(MidiCCs c) { return CC(static_cast<uint8_t>(*c)); }

// Partials: defaults make Partial 1 (Upper) and Partial 3 (Lower) audible saws.
template<int I>
void addPartialParams(PH& h)
{
    constexpr int kDefaultWave[4] = { 0, 2, 0, 2 };
    constexpr float kDefaultLevel[4] = { 0.8f, 0.f, 0.8f, 0.f };
    constexpr int b = I * kPartialParams;
    h.addParam(b + 0, enumParam("Wave", kWaveNames, kDefaultWave[I]),
               [](V& v, X x) { v.part[I].wave = enumIdx(x, kWaveCount - 1); });
    h.addParam(b + 1, intParam("Pitch", 0.f, -24, 48, " st"), [](V& v, X x) { v.part[I].pitchSt = std::round(*x); });
    h.addParam(b + 2, intParam("Fine", 0.f, -50, 50, " ct"), [](V& v, X x) { v.part[I].fineSt = std::round(*x) * 0.01f; });
    h.addParam(b + 3, percentParam("Level", kDefaultLevel[I], 0, 1),
               [](V& v, X x) { const float l = std::clamp(*x, 0.f, 1.f); v.part[I].level = l * l; });
    h.addParam(b + 4, percentParam("Cutoff", 1.f, 0, 1, I == 0 ? cc(MidiCCs::kFilterCutoff) : CC{}),
               [](V& v, X x) { v.part[I].cutoff = std::clamp(*x, 0.f, 1.f); });
    h.addParam(b + 5, percentParam("Resonance", 0.f, 0, 1), [](V& v, X x) { v.part[I].reso = std::clamp(*x, 0.f, 1.f); });
    h.addParam(b + 6, percentParam("Env > Cut", 0.f, -1, 1), [](V& v, X x) { v.part[I].envCut = std::clamp(*x, -1.f, 1.f); });
    h.addParam(b + 7, timeParam("Attack", 0.005f, 10), [](V& v, X x) { v.part[I].env.setAttack(*x); });
    h.addParam(b + 8, timeParam("Decay", 1.f, 20), [](V& v, X x) { v.part[I].env.setDecay(*x); });
    h.addParam(b + 9, percentParam("Sustain", 0.7f, 0, 1), [](V& v, X x) { v.part[I].env.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(b + 10, timeParam("Release", 0.8f, 20), [](V& v, X x) { v.part[I].env.setRelease(*x); });
}

void LayrSynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<LyParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<LyParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    using P = LyParamId;

    addPartialParams<0>(h);
    addPartialParams<1>(h);
    addPartialParams<2>(h);
    addPartialParams<3>(h);

    // Tones
    h.addParam(*P::kUStruct, enumParam("Upper Struct", kStructNames, 0), [](V& v, X x) { v.structure[0] = enumIdx(x, 2); });
    h.addParam(*P::kUAttack, enumParam("Upper Attack", kAttackNames, 0), [](V& v, X x) { v.atk[0].shot = enumIdx(x, layr::kShots) - 1; });
    h.addParam(*P::kUAttackLvl, percentParam("Attack Level", 0.6f, 0, 1),
               [](V& v, X x) { const float l = std::clamp(*x, 0.f, 1.f); v.atk[0].level = l * l; });
    h.addParam(*P::kUPan, percentParam("Upper Pan", 0.f, -1, 1), [](V& v, X x) { v.pan[0] = std::clamp(*x, -1.f, 1.f); v.updatePan(); });
    h.addParam(*P::kLStruct, enumParam("Lower Struct", kStructNames, 0), [](V& v, X x) { v.structure[1] = enumIdx(x, 2); });
    h.addParam(*P::kLAttack, enumParam("Lower Attack", kAttackNames, 0), [](V& v, X x) { v.atk[1].shot = enumIdx(x, layr::kShots) - 1; });
    h.addParam(*P::kLAttackLvl, percentParam("Attack Level", 0.6f, 0, 1),
               [](V& v, X x) { const float l = std::clamp(*x, 0.f, 1.f); v.atk[1].level = l * l; });
    h.addParam(*P::kLPan, percentParam("Lower Pan", 0.f, -1, 1), [](V& v, X x) { v.pan[1] = std::clamp(*x, -1.f, 1.f); v.updatePan(); });
    h.addParam(*P::kBalance, percentParam("Balance", 0.f, -1, 1, cc(MidiCCs::kOscParam0)),
               [](V& v, X x) { v.balance = std::clamp(*x, -1.f, 1.f); v.updatePan(); });

    // LFO
    h.addParam(*P::kLfoRate,
               { .displayName = "Rate", .defaultValue = 5.f, .minValue = 0.05f, .maxValue = 12,
                 .editCurve = Curve::kExponential, .midiCC = cc(MidiCCs::kLfo1Frequency),
                 .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.lfoRateHz = std::max(0.02f, *x); });
    h.addParam(*P::kVibrato, percentParam("Vibrato", 0.f, 0, 1), [](V& v, X x) { v.vibratoSt = *x * *x * 1.f; });
    h.addParam(*P::kLfoDelay, timeParam("Delay", 0.f, 5), [](V& v, X x) { v.lfoDelayInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*P::kLfoBright, percentParam("Brightness", 0.f, 0, 1), [](V& v, X x) { v.lfoBright = std::clamp(*x, 0.f, 1.f); });

    // Chorus
    h.addParam(*P::kChorusMode, enumParam("Chorus", kChorusNames, 2), [](V& v, X x) { v.chorusMode = enumIdx(x, 3); });
    h.addParam(*P::kChorusMix, percentParam("Mix", 0.5f, 0, 1), [](V& v, X x) { v.chorusMix = std::clamp(*x, 0.f, 1.f); });

    // Voice
    h.addParam(*P::kPlayMode, enumParam("Play Mode", kPlayModeNames, 0),
               [](V& v, X x) { v.playMode = enumIdx(x, 1) == 1 ? PlayMode::kLegato : PlayMode::kAlways; });
    h.addParam(*P::kGlide, timeParam("Glide", 0.f, 5),
               [](V& v, X x)
               {
                   v.glideSec = *x;
                   v.glideChunk = *x <= 0.001f ? 0.f : std::exp(-4.6f * kChunk / (*x * kSr));
               });
    h.addParam(*P::kBendRange,
               { .displayName = "Bend Range", .defaultValue = 2.f, .minValue = 1, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.bendRange = std::round(*x); });
    h.addParam(*P::kTranspose,
               { .displayName = "Transpose", .defaultValue = 0.f, .minValue = -24, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.transposeSt = std::round(*x); });
    h.addParam(*P::kVelocity, percentParam("Velocity", 0.5f, 0, 1), [](V& v, X x) { v.velAmt = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kBrightVel, percentParam("Bright Vel", 0.f, 0, 1), [](V& v, X x) { v.brightVel = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](V& v, X x) { v.volume = std::max(0.f, *x); v.updatePan(); });

    auto el = [](int id) { return E{ .type = E::Type::kParam, .id = id }; };
    auto range = [&](int from, int to)
    {
        std::vector<E> v;
        for (int i = from; i <= to; ++i) v.push_back(el(i));
        return v;
    };
    auto partial = [&](int i) { return range(i * kPartialParams, i * kPartialParams + kPartialParams - 1); };
    metadata.layoutFlat = Patch::Metadata::EditorLayout{
        .sections = {
          { .name = "Upper 1", .shortName = "Upper 1", .elements = partial(0) },
          { .name = "Upper 2", .shortName = "Upper 2", .elements = partial(1) },
          { .name = "Lower 1", .shortName = "Lower 1", .elements = partial(2) },
          { .name = "Lower 2", .shortName = "Lower 2", .elements = partial(3) },
          { .name = "Tones", .shortName = "Tones", .elements = range(*P::kUStruct, *P::kBalance) },
          { .name = "LFO", .shortName = "LFO", .elements = range(*P::kLfoRate, *P::kLfoBright) },
          { .name = "Chorus", .shortName = "Chorus", .elements = range(*P::kChorusMode, *P::kChorusMix) },
          { .name = "Voice", .shortName = "Voice", .elements = range(*P::kPlayMode, *P::kVolume) },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Balance", .modifiers = { { *P::kBalance, 1.f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Bright",
                       .modifiers = { { *P::kP1Cutoff, 0.4f }, { *P::kP2Cutoff, 0.4f }, { *P::kP3Cutoff, 0.4f }, { *P::kP4Cutoff, 0.4f } },
                       .bipolar = true };
        macros[2] = M{ .displayName = "Attack",
                       .modifiers = { { *P::kP3Attack, 0.5f }, { *P::kP4Attack, 0.5f } }, .bipolar = true };
        macros[3] = M{ .displayName = "Release",
                       .modifiers = { { *P::kP1Release, 0.4f }, { *P::kP2Release, 0.4f }, { *P::kP3Release, 0.4f }, { *P::kP4Release, 0.4f } },
                       .bipolar = true };
        macros[4] = M{ .displayName = "Sparkle",
                       .modifiers = { { *P::kUAttackLvl, 0.5f }, { *P::kLAttackLvl, 0.5f } }, .bipolar = true };
        macros[5] = M{ .displayName = "Chorus", .modifiers = { { *P::kChorusMix, 0.5f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kLayrSynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = LyParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
// Wave ids: 0 Saw, 1 Square, 2 Sine, 3 Tri, 4 Strike, 5 Glass, 6 Chime, 7 Breath, 8 Chiff,
// 9 Pluck, 10 Mallet, 11 Spark, 12 Air, 13 Vox, 14 Shimmer, 15 Noise.
// Attack ids: 0 Off, 1 Strike, 2 Glass, 3 Chime, 4 Breath, 5 Chiff, 6 Pluck, 7 Mallet, 8 Spark.
// Structures: 0 "1 + 2", 1 "1 + Ring", 2 "Ring".

// The signature sound: a glassy ring-modulated bell (Upper) over a breathy, slow pad (Lower).
constexpr EnginePresetValue kCrystalHalo[] = {
    // Built from measurements of a D-50 bell pad: an inharmonic bell (partials at 5.33x and
    // 14.3x the note, decaying ~15 dB/s) over a soft pad (sine + a quiet saw) that swells in.
    SV(kP1Wave, 2), SV(kP1Pitch, 29), SV(kP1Level, 0.8), SV(kP1Attack, 0.001), SV(kP1Decay, 4.0), SV(kP1Sustain, 0), SV(kP1Release, 2.5),
    SV(kP2Wave, 2), SV(kP2Pitch, 46), SV(kP2Level, 0.35), SV(kP2Attack, 0.001), SV(kP2Decay, 4.0), SV(kP2Sustain, 0), SV(kP2Release, 2.0),
    SV(kUStruct, 0), SV(kUAttack, 4), SV(kUAttackLvl, 0.75), SV(kUPan, -0.3),
    SV(kP3Wave, 2), SV(kP3Level, 0.9), SV(kP3Attack, 0.3), SV(kP3Decay, 6), SV(kP3Sustain, 1), SV(kP3Release, 2.8),
    SV(kP4Wave, 0), SV(kP4Pitch, 0), SV(kP4Fine, 6), SV(kP4Level, 0.72), SV(kP4Cutoff, 0.52), SV(kP4Attack, 0.6), SV(kP4Decay, 6), SV(kP4Sustain, 1), SV(kP4Release, 2.8),
    SV(kLStruct, 0), SV(kLAttack, 0), SV(kLPan, 0.3),
    SV(kLfoRate, 4.8), SV(kVibrato, 0.06), SV(kLfoDelay, 1.2),
    SV(kChorusMode, 2), SV(kChorusMix, 0.6), SV(kVelocity, 0.35),
    SV(kVolume, 0.49),
};
constexpr EnginePresetValue kGlassPad[] = {
    SV(kP1Wave, 14), SV(kP1Level, 0.6), SV(kP1Attack, 0.4), SV(kP1Decay, 4), SV(kP1Sustain, 0.6), SV(kP1Release, 2.5),
    SV(kP2Wave, 3), SV(kP2Pitch, 12), SV(kP2Level, 0.4), SV(kP2Attack, 0.6), SV(kP2Sustain, 0.8), SV(kP2Release, 2.5),
    SV(kUAttack, 4), SV(kUAttackLvl, 0.75), SV(kUPan, -0.4),
    SV(kP3Wave, 0), SV(kP3Level, 0.6), SV(kP3Cutoff, 0.55), SV(kP3Attack, 0.8), SV(kP3Sustain, 0.9), SV(kP3Release, 2.5),
    SV(kP4Wave, 0), SV(kP4Fine, 9), SV(kP4Level, 0.6), SV(kP4Cutoff, 0.55), SV(kP4Attack, 0.8), SV(kP4Sustain, 0.9), SV(kP4Release, 2.5),
    SV(kLPan, 0.4), SV(kChorusMode, 2), SV(kChorusMix, 0.7),
};
constexpr EnginePresetValue kBreathChoir[] = {
    SV(kP1Wave, 13), SV(kP1Level, 0.8), SV(kP1Attack, 0.5), SV(kP1Sustain, 0.9), SV(kP1Release, 1.8),
    SV(kP2Wave, 12), SV(kP2Pitch, 12), SV(kP2Level, 0.4), SV(kP2Attack, 0.7), SV(kP2Sustain, 0.8), SV(kP2Release, 1.8),
    SV(kUAttack, 4), SV(kUAttackLvl, 0.4), SV(kUPan, -0.25),
    SV(kP3Wave, 13), SV(kP3Fine, 7), SV(kP3Level, 0.7), SV(kP3Attack, 0.6), SV(kP3Sustain, 0.9), SV(kP3Release, 1.8),
    SV(kP4Level, 0), SV(kLPan, 0.25), SV(kVibrato, 0.1), SV(kLfoDelay, 0.8), SV(kChorusMix, 0.6),
};
constexpr EnginePresetValue kDigitalPiano[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 12), SV(kP1Pitch, 12), SV(kP1Fine, 0), SV(kP1Level, 0.533), SV(kP1Cutoff, 1), SV(kP1Reso, 0.45), SV(kP1EnvCut, -0.05), SV(kP1Attack, 0.008), SV(kP1Decay, 4.896), SV(kP1Sustain, 0),
    SV(kP2Wave, 4), SV(kP2Pitch, 19), SV(kP2Fine, 0), SV(kP2Level, 0.849), SV(kP2Cutoff, 1), SV(kP2Reso, 0), SV(kP2EnvCut, 0), SV(kP2Attack, 0.019), SV(kP2Decay, 20), SV(kP2Sustain, 0),
    SV(kP3Wave, 13), SV(kP3Pitch, 0), SV(kP3Fine, 0), SV(kP3Level, 0.667), SV(kP3Cutoff, 1), SV(kP3Reso, 0), SV(kP3EnvCut, 0), SV(kP3Attack, 0.027), SV(kP3Decay, 3.917), SV(kP3Sustain, 0),
    SV(kP4Wave, 2), SV(kP4Pitch, 0), SV(kP4Fine, 0), SV(kP4Level, 0), SV(kP4Cutoff, 1), SV(kP4Reso, 0), SV(kP4EnvCut, 0), SV(kP4Attack, 0.005), SV(kP4Decay, 1), SV(kP4Sustain, 0.7),
    SV(kUStruct, 0), SV(kUAttack, 8), SV(kUAttackLvl, 0.67), SV(kLStruct, 0), SV(kLAttack, 4), SV(kLAttackLvl, 0.44), SV(kBalance, 0.4),
    SV(kP1Release, 0.6),
    SV(kP2Release, 0.5),
    SV(kP3Release, 0.6),
    SV(kChorusMode, 1), SV(kChorusMix, 0.4), SV(kVelocity, 0.7), SV(kBrightVel, 0.3),
    SV(kVolume, 2.0),
};
constexpr EnginePresetValue kRingBells[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 3), SV(kP1Pitch, 24), SV(kP1Fine, 10), SV(kP1Level, 0.967), SV(kP1Cutoff, 0.8), SV(kP1Reso, 0.15), SV(kP1EnvCut, -0.25), SV(kP1Attack, 0.014), SV(kP1Decay, 11.623), SV(kP1Sustain, 0.08),
    SV(kP2Wave, 2), SV(kP2Pitch, 12), SV(kP2Fine, 43), SV(kP2Level, 0.834), SV(kP2Cutoff, 0.667), SV(kP2Reso, 0), SV(kP2EnvCut, 0.2), SV(kP2Attack, 0.001), SV(kP2Decay, 2), SV(kP2Sustain, 0.04),
    SV(kP3Wave, 9), SV(kP3Pitch, -12), SV(kP3Fine, -4), SV(kP3Level, 0.3), SV(kP3Cutoff, 0.867), SV(kP3Reso, 0), SV(kP3EnvCut, 0), SV(kP3Attack, 0.003), SV(kP3Decay, 1), SV(kP3Sustain, 1),
    SV(kP4Wave, 3), SV(kP4Pitch, 0), SV(kP4Fine, 3), SV(kP4Level, 0.1), SV(kP4Cutoff, 1), SV(kP4Reso, 0), SV(kP4EnvCut, 0), SV(kP4Attack, 0.037), SV(kP4Decay, 6.467), SV(kP4Sustain, 0.34),
    SV(kUStruct, 2), SV(kUAttack, 7), SV(kUAttackLvl, 0.56), SV(kLStruct, 0), SV(kLAttack, 4), SV(kLAttackLvl, 0.44), SV(kBalance, -0.2),
    SV(kP1Release, 3),
    SV(kP2Release, 2), SV(kUPan, -0.3),
    SV(kP3Release, 3),
    SV(kLPan, 0.3), SV(kChorusMode, 1), SV(kChorusMix, 0.5),
    SV(kVolume, 1.4),
};
constexpr EnginePresetValue kPluckedAir[] = {
    SV(kP1Wave, 9), SV(kP1Level, 0.8), SV(kP1Attack, 0.001), SV(kP1Sustain, 1), SV(kP1Release, 0.5),
    SV(kP2Level, 0), SV(kUPan, -0.3),
    SV(kP3Wave, 12), SV(kP3Level, 0.55), SV(kP3Attack, 0.25), SV(kP3Decay, 1.5), SV(kP3Sustain, 0.3), SV(kP3Release, 1.2),
    SV(kP4Level, 0), SV(kLPan, 0.3), SV(kChorusMix, 0.5),
    SV(kVolume, 2.0),
};
constexpr EnginePresetValue kSoftBrass[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 2), SV(kP1Pitch, 0), SV(kP1Fine, 3), SV(kP1Level, 0.667), SV(kP1Cutoff, 0.383), SV(kP1Reso, 0), SV(kP1EnvCut, 0.35), SV(kP1Attack, 0.021), SV(kP1Decay, 1.363), SV(kP1Sustain, 0.54),
    SV(kP2Wave, 0), SV(kP2Pitch, 0), SV(kP2Fine, 10), SV(kP2Level, 0.667), SV(kP2Cutoff, 0.417), SV(kP2Reso, 0.25), SV(kP2EnvCut, 0.45), SV(kP2Attack, 0.011), SV(kP2Decay, 3.036), SV(kP2Sustain, 0.5),
    SV(kP3Wave, 0), SV(kP3Pitch, 0), SV(kP3Fine, 0), SV(kP3Level, 0), SV(kP3Cutoff, 1), SV(kP3Reso, 0), SV(kP3EnvCut, 0), SV(kP3Attack, 0.005), SV(kP3Decay, 1), SV(kP3Sustain, 0.7),
    SV(kP4Wave, 2), SV(kP4Pitch, 0), SV(kP4Fine, 0), SV(kP4Level, 0), SV(kP4Cutoff, 1), SV(kP4Reso, 0), SV(kP4EnvCut, 0), SV(kP4Attack, 0.005), SV(kP4Decay, 1), SV(kP4Sustain, 0.7),
    SV(kUStruct, 0), SV(kUAttack, 6), SV(kUAttackLvl, 0.26), SV(kLStruct, 0), SV(kLAttack, 0), SV(kLAttackLvl, 0.6), SV(kBalance, -1),
    SV(kP1Release, 0.4),
    SV(kP2Release, 0.4),
    SV(kChorusMode, 1), SV(kChorusMix, 0.4), SV(kBrightVel, 0.5),
    SV(kVolume, 0.94),
};
constexpr EnginePresetValue kMalletTines[] = {
    SV(kP1Wave, 10), SV(kP1Level, 0.85), SV(kP1Attack, 0.001), SV(kP1Sustain, 1), SV(kP1Release, 0.5),
    SV(kP2Wave, 2), SV(kP2Pitch, 24), SV(kP2Level, 0.3), SV(kP2Attack, 0.001), SV(kP2Decay, 0.5), SV(kP2Sustain, 0), SV(kP2Release, 0.4),
    SV(kP3Wave, 2), SV(kP3Level, 0.6), SV(kP3Attack, 0.001), SV(kP3Decay, 1.6), SV(kP3Sustain, 0), SV(kP3Release, 0.6),
    SV(kP4Level, 0), SV(kChorusMode, 1), SV(kChorusMix, 0.35), SV(kVelocity, 0.7),
    SV(kVolume, 1.7),
};
constexpr EnginePresetValue kNightShimmer[] = {
    SV(kP1Wave, 14), SV(kP1Pitch, 12), SV(kP1Level, 0.5), SV(kP1Attack, 1.5), SV(kP1Sustain, 0.8), SV(kP1Release, 4),
    SV(kP2Wave, 2), SV(kP2Pitch, 19), SV(kP2Level, 0.5), SV(kP2Attack, 1.5), SV(kP2Sustain, 0.8), SV(kP2Release, 4),
    SV(kUStruct, 1), SV(kUPan, -0.5),
    SV(kP3Wave, 12), SV(kP3Level, 0.7), SV(kP3Attack, 2.0), SV(kP3Sustain, 0.9), SV(kP3Release, 4),
    SV(kP4Wave, 0), SV(kP4Level, 0.45), SV(kP4Cutoff, 0.4), SV(kP4Attack, 2.0), SV(kP4Sustain, 0.9), SV(kP4Release, 4),
    SV(kLPan, 0.5), SV(kLfoRate, 0.3), SV(kLfoBright, 0.3), SV(kChorusMode, 2), SV(kChorusMix, 0.8),
    SV(kVolume, 1.8),
};
constexpr EnginePresetValue kOrganChiff[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 3), SV(kP1Pitch, 0), SV(kP1Fine, 4), SV(kP1Level, 0.9), SV(kP1Cutoff, 0.967), SV(kP1Reso, 0.15), SV(kP1EnvCut, -0.05), SV(kP1Attack, 0.004), SV(kP1Decay, 2.906), SV(kP1Sustain, 0.84),
    SV(kP2Wave, 10), SV(kP2Pitch, 19), SV(kP2Fine, 6), SV(kP2Level, 0.767), SV(kP2Cutoff, 1), SV(kP2Reso, 0), SV(kP2EnvCut, -0.05), SV(kP2Attack, 0.038), SV(kP2Decay, 1), SV(kP2Sustain, 0.88),
    SV(kP3Wave, 12), SV(kP3Pitch, 36), SV(kP3Fine, -12), SV(kP3Level, 0.35), SV(kP3Cutoff, 0.933), SV(kP3Reso, 0), SV(kP3EnvCut, -0.05), SV(kP3Attack, 0.01), SV(kP3Decay, 4.953), SV(kP3Sustain, 0.4),
    SV(kP4Wave, 1), SV(kP4Pitch, 0), SV(kP4Fine, -3), SV(kP4Level, 0.233), SV(kP4Cutoff, 1), SV(kP4Reso, 0), SV(kP4EnvCut, 0), SV(kP4Attack, 0.01), SV(kP4Decay, 4.953), SV(kP4Sustain, 0.34),
    SV(kUStruct, 0), SV(kUAttack, 2), SV(kUAttackLvl, 0.38), SV(kLStruct, 0), SV(kLAttack, 2), SV(kLAttackLvl, 0.68), SV(kBalance, 0.3),
    SV(kP1Release, 0.15),
    SV(kP2Release, 0.15),
    SV(kP3Release, 0.15),
    SV(kChorusMode, 3), SV(kChorusMix, 0.4),
    SV(kVolume, 0.81),
};
constexpr EnginePresetValue kSparkBass[] = {
    SV(kP1Wave, 0), SV(kP1Pitch, -12), SV(kP1Level, 0.85), SV(kP1Cutoff, 0.3), SV(kP1Reso, 0.3), SV(kP1EnvCut, 0.5),
    SV(kP1Attack, 0.001), SV(kP1Decay, 0.35), SV(kP1Sustain, 0.4), SV(kP1Release, 0.15),
    SV(kP2Wave, 1), SV(kP2Pitch, -12), SV(kP2Level, 0.5), SV(kP2Cutoff, 0.35), SV(kP2Attack, 0.001), SV(kP2Sustain, 0.6), SV(kP2Release, 0.15),
    SV(kUAttack, 8), SV(kUAttackLvl, 0.4), SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 0),
    SV(kPlayMode, 1), SV(kGlide, 0.03), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kVoxStrings[] = {
    SV(kP1Wave, 0), SV(kP1Level, 0.55), SV(kP1Cutoff, 0.6), SV(kP1Attack, 0.5), SV(kP1Sustain, 0.9), SV(kP1Release, 1.5),
    SV(kP2Wave, 0), SV(kP2Fine, 12), SV(kP2Level, 0.55), SV(kP2Cutoff, 0.6), SV(kP2Attack, 0.5), SV(kP2Sustain, 0.9), SV(kP2Release, 1.5),
    SV(kUPan, -0.4),
    SV(kP3Wave, 13), SV(kP3Level, 0.6), SV(kP3Attack, 0.7), SV(kP3Sustain, 0.9), SV(kP3Release, 1.5),
    SV(kP4Level, 0), SV(kLPan, 0.4), SV(kVibrato, 0.1), SV(kLfoDelay, 0.6), SV(kChorusMode, 2), SV(kChorusMix, 0.6),
};

// ---- second batch ----
// Pizzicato synth: plucked one-shot + short sine octave (Upper), a snappy filtered square body
// with a quick tri octave (Lower). Short releases; made to sit in a big reverb send.
constexpr EnginePresetValue kPizzCascade[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 12), SV(kP1Pitch, -12), SV(kP1Fine, 12), SV(kP1Level, 0.967), SV(kP1Cutoff, 0.667), SV(kP1Reso, 0.1), SV(kP1EnvCut, 0.55), SV(kP1Attack, 0.001), SV(kP1Decay, 3.234), SV(kP1Sustain, 0),
    SV(kP2Wave, 6), SV(kP2Pitch, -12), SV(kP2Fine, -10), SV(kP2Level, 1), SV(kP2Cutoff, 0.9), SV(kP2Reso, 0), SV(kP2EnvCut, 0.15), SV(kP2Attack, 0.001), SV(kP2Decay, 8.987), SV(kP2Sustain, 0.12),
    SV(kP3Wave, 3), SV(kP3Pitch, 0), SV(kP3Fine, -12), SV(kP3Level, 0.95), SV(kP3Cutoff, 0.187), SV(kP3Reso, 0.15), SV(kP3EnvCut, 0.35), SV(kP3Attack, 0.001), SV(kP3Decay, 0.623), SV(kP3Sustain, 0),
    SV(kP4Wave, 3), SV(kP4Pitch, 0), SV(kP4Fine, 12), SV(kP4Level, 0.833), SV(kP4Cutoff, 1), SV(kP4Reso, 0.3), SV(kP4EnvCut, 0), SV(kP4Attack, 0.031), SV(kP4Decay, 1.486), SV(kP4Sustain, 0),
    SV(kUStruct, 1), SV(kUAttack, 6), SV(kUAttackLvl, 0.46), SV(kLStruct, 0), SV(kLAttack, 5), SV(kLAttackLvl, 0.84), SV(kBalance, 0.3),
    SV(kP1Release, 0.3),
    SV(kP2Release, 0.25),
    SV(kUPan, -0.2),
    SV(kP3Release, 0.22),
    SV(kP4Release, 0.2),
    SV(kLPan, 0.2), SV(kChorusMode, 1), SV(kChorusMix, 0.45), SV(kVelocity, 0.55), SV(kBrightVel, 0.3), SV(kVolume, 1.19),
};
constexpr EnginePresetValue kPizzGlass[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 3), SV(kP1Pitch, 0), SV(kP1Fine, 12), SV(kP1Level, 0.767), SV(kP1Cutoff, 0.667), SV(kP1Reso, 0), SV(kP1EnvCut, -0.45), SV(kP1Attack, 0.005), SV(kP1Decay, 3.88), SV(kP1Sustain, 0),
    SV(kP2Wave, 12), SV(kP2Pitch, 7), SV(kP2Fine, 6), SV(kP2Level, 0.933), SV(kP2Cutoff, 1), SV(kP2Reso, 0.15), SV(kP2EnvCut, 0), SV(kP2Attack, 0.001), SV(kP2Decay, 3.233), SV(kP2Sustain, 0.24),
    SV(kP3Wave, 15), SV(kP3Pitch, 0), SV(kP3Fine, 6), SV(kP3Level, 0.9), SV(kP3Cutoff, 0.25), SV(kP3Reso, 0.65), SV(kP3EnvCut, 0.25), SV(kP3Attack, 0.007), SV(kP3Decay, 4.321), SV(kP3Sustain, 0.08),
    SV(kP4Wave, 11), SV(kP4Pitch, -12), SV(kP4Fine, -9), SV(kP4Level, 0.267), SV(kP4Cutoff, 0.9), SV(kP4Reso, 0.3), SV(kP4EnvCut, 0.05), SV(kP4Attack, 0.005), SV(kP4Decay, 0.45), SV(kP4Sustain, 0.94),
    SV(kUStruct, 1), SV(kUAttack, 3), SV(kUAttackLvl, 0.59), SV(kLStruct, 0), SV(kLAttack, 5), SV(kLAttackLvl, 0.6), SV(kBalance, 0.45),
    SV(kP1Release, 0.35),
    SV(kP2Release, 0.3),
    SV(kUPan, -0.25),
    SV(kP3Release, 0.25),
    SV(kLPan, 0.25), SV(kChorusMode, 2), SV(kChorusMix, 0.45), SV(kVelocity, 0.55), SV(kVolume, 1.26),
};
constexpr EnginePresetValue kHarpRain[] = {
    SV(kP1Wave, 9), SV(kP1Level, 0.85), SV(kP1Attack, 0.001), SV(kP1Sustain, 1), SV(kP1Release, 1.2),
    SV(kP2Wave, 3), SV(kP2Level, 0.35), SV(kP2Attack, 0.001), SV(kP2Decay, 1.8), SV(kP2Sustain, 0), SV(kP2Release, 1.2), SV(kUPan, -0.3),
    SV(kP3Wave, 12), SV(kP3Pitch, 12), SV(kP3Level, 0.4), SV(kP3Attack, 0.05), SV(kP3Decay, 1.2), SV(kP3Sustain, 0.1), SV(kP3Release, 1.2),
    SV(kP4Level, 0), SV(kLPan, 0.3), SV(kChorusMode, 1), SV(kChorusMix, 0.4), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kKalimbaDrops[] = {
    SV(kP1Wave, 2), SV(kP1Level, 0.8), SV(kP1Attack, 0.001), SV(kP1Decay, 0.9), SV(kP1Sustain, 0), SV(kP1Release, 0.6),
    SV(kP2Wave, 2), SV(kP2Pitch, 28), SV(kP2Fine, -12), SV(kP2Level, 0.5), SV(kP2Attack, 0.001), SV(kP2Decay, 0.12), SV(kP2Sustain, 0), SV(kP2Release, 0.1),
    SV(kUStruct, 1), SV(kUAttack, 7), SV(kUAttackLvl, 0.45),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 1), SV(kChorusMix, 0.3), SV(kVelocity, 0.7), SV(kVolume, 1.6),
};
constexpr EnginePresetValue kCelesta[] = {
    SV(kP1Wave, 6), SV(kP1Pitch, 12), SV(kP1Level, 1.0), SV(kP1Attack, 0.001), SV(kP1Sustain, 1), SV(kP1Release, 0.8),
    SV(kP2Wave, 2), SV(kP2Pitch, 12), SV(kP2Level, 0.5), SV(kP2Attack, 0.001), SV(kP2Decay, 1.5), SV(kP2Sustain, 0), SV(kP2Release, 0.8),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 1), SV(kChorusMix, 0.35), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kMusicBox[] = {
    SV(kP1Wave, 2), SV(kP1Pitch, 24), SV(kP1Level, 0.8), SV(kP1Attack, 0.001), SV(kP1Decay, 1.6), SV(kP1Sustain, 0), SV(kP1Release, 1.0),
    SV(kP2Wave, 2), SV(kP2Pitch, 31), SV(kP2Fine, 20), SV(kP2Level, 0.35), SV(kP2Attack, 0.001), SV(kP2Decay, 0.4), SV(kP2Sustain, 0), SV(kP2Release, 0.3),
    SV(kUStruct, 1), SV(kUAttack, 2), SV(kUAttackLvl, 0.25),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 3), SV(kChorusMix, 0.3), SV(kVolume, 1.5),
};
constexpr EnginePresetValue kHollowFlute[] = {
    SV(kP1Wave, 2), SV(kP1Level, 0.7), SV(kP1Attack, 0.08), SV(kP1Sustain, 1), SV(kP1Release, 0.3),
    SV(kP2Wave, 12), SV(kP2Level, 0.4), SV(kP2Cutoff, 0.75), SV(kP2Attack, 0.05), SV(kP2Sustain, 0.8), SV(kP2Release, 0.3),
    SV(kUAttack, 5), SV(kUAttackLvl, 0.45),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kVibrato, 0.1), SV(kLfoDelay, 0.5), SV(kChorusMode, 1), SV(kChorusMix, 0.3),
    SV(kVolume, 1.6),
};
constexpr EnginePresetValue kPanBreath[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 2), SV(kP1Pitch, 12), SV(kP1Fine, 3), SV(kP1Level, 0.8), SV(kP1Cutoff, 0.867), SV(kP1Reso, 0.45), SV(kP1EnvCut, -0.45), SV(kP1Attack, 0.326), SV(kP1Decay, 2.906), SV(kP1Sustain, 0.25),
    SV(kP2Wave, 3), SV(kP2Pitch, 0), SV(kP2Fine, 6), SV(kP2Level, 0.733), SV(kP2Cutoff, 0.634), SV(kP2Reso, 0.3), SV(kP2EnvCut, -0.45), SV(kP2Attack, 0.099), SV(kP2Decay, 20), SV(kP2Sustain, 1),
    SV(kP3Wave, 0), SV(kP3Pitch, 0), SV(kP3Fine, 0), SV(kP3Level, 0), SV(kP3Cutoff, 1), SV(kP3Reso, 0), SV(kP3EnvCut, 0), SV(kP3Attack, 0.005), SV(kP3Decay, 1), SV(kP3Sustain, 0.7),
    SV(kP4Wave, 2), SV(kP4Pitch, 0), SV(kP4Fine, 0), SV(kP4Level, 0), SV(kP4Cutoff, 1), SV(kP4Reso, 0), SV(kP4EnvCut, 0), SV(kP4Attack, 0.005), SV(kP4Decay, 1), SV(kP4Sustain, 0.7),
    SV(kUStruct, 0), SV(kUAttack, 6), SV(kUAttackLvl, 0.54), SV(kLStruct, 0), SV(kLAttack, 0), SV(kLAttackLvl, 0.6), SV(kBalance, -1),
    SV(kP1Release, 0.6),
    SV(kP2Release, 0.6),
    SV(kVibrato, 0.14), SV(kLfoDelay, 0.7), SV(kLfoRate, 5.2), SV(kChorusMode, 2), SV(kChorusMix, 0.4),
    SV(kVolume, 0.95),
};
constexpr EnginePresetValue kWarmStrings[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 8), SV(kP1Pitch, -12), SV(kP1Fine, -3), SV(kP1Level, 0.767), SV(kP1Cutoff, 0.783), SV(kP1Reso, 0), SV(kP1EnvCut, 0.45), SV(kP1Attack, 0.6), SV(kP1Decay, 2.226), SV(kP1Sustain, 1),
    SV(kP2Wave, 0), SV(kP2Pitch, 0), SV(kP2Fine, 1), SV(kP2Level, 0.534), SV(kP2Cutoff, 0.65), SV(kP2Reso, 0.25), SV(kP2EnvCut, 0), SV(kP2Attack, 0.308), SV(kP2Decay, 0.05), SV(kP2Sustain, 0.86),
    SV(kP3Wave, 0), SV(kP3Pitch, 0), SV(kP3Fine, -9), SV(kP3Level, 0.583), SV(kP3Cutoff, 0.367), SV(kP3Reso, 0), SV(kP3EnvCut, -0.05), SV(kP3Attack, 0.7), SV(kP3Decay, 11.023), SV(kP3Sustain, 1),
    SV(kP4Wave, 0), SV(kP4Pitch, 0), SV(kP4Fine, 0), SV(kP4Level, 0.433), SV(kP4Cutoff, 0.4), SV(kP4Reso, 0.05), SV(kP4EnvCut, 0.05), SV(kP4Attack, 0.977), SV(kP4Decay, 2.226), SV(kP4Sustain, 0.3),
    SV(kUStruct, 0), SV(kUAttack, 0), SV(kUAttackLvl, 0.6), SV(kLStruct, 0), SV(kLAttack, 0), SV(kLAttackLvl, 0.6), SV(kBalance, 0.25),
    SV(kP1Release, 1.4),
    SV(kP2Release, 1.4), SV(kUPan, -0.5),
    SV(kP3Release, 1.4),
    SV(kP4Release, 1.4),
    SV(kLPan, 0.5), SV(kChorusMode, 2), SV(kChorusMix, 0.6), SV(kVolume, 1.67),
};
constexpr EnginePresetValue kShimmerEnsemble[] = {
    SV(kP1Wave, 0), SV(kP1Level, 0.55), SV(kP1Cutoff, 0.62), SV(kP1Attack, 0.4), SV(kP1Sustain, 0.9), SV(kP1Release, 2.0),
    SV(kP2Wave, 14), SV(kP2Pitch, 12), SV(kP2Level, 0.45), SV(kP2Attack, 0.8), SV(kP2Sustain, 0.8), SV(kP2Release, 2.5), SV(kUPan, -0.4),
    SV(kP3Wave, 0), SV(kP3Fine, 9), SV(kP3Level, 0.55), SV(kP3Cutoff, 0.62), SV(kP3Attack, 0.4), SV(kP3Sustain, 0.9), SV(kP3Release, 2.0),
    SV(kP4Level, 0), SV(kLPan, 0.4), SV(kChorusMode, 2), SV(kChorusMix, 0.7), SV(kVolume, 0.9),
};
constexpr EnginePresetValue kChoirHalo[] = {
    // Partials fitted to a D-50 reference recording (bands over time + harmonics).
    SV(kP1Wave, 0), SV(kP1Pitch, 0), SV(kP1Fine, 3), SV(kP1Level, 0.816), SV(kP1Cutoff, 0.9), SV(kP1Reso, 0), SV(kP1EnvCut, -0.05), SV(kP1Attack, 1.631), SV(kP1Decay, 2.226), SV(kP1Sustain, 1),
    SV(kP2Wave, 0), SV(kP2Pitch, 12), SV(kP2Fine, -5), SV(kP2Level, 0.45), SV(kP2Cutoff, 0.933), SV(kP2Reso, 0.15), SV(kP2EnvCut, -0.05), SV(kP2Attack, 0.462), SV(kP2Decay, 0.449), SV(kP2Sustain, 0.32),
    SV(kP3Wave, 13), SV(kP3Pitch, 0), SV(kP3Fine, 0), SV(kP3Level, 0.667), SV(kP3Cutoff, 0.567), SV(kP3Reso, 0), SV(kP3EnvCut, -0.15), SV(kP3Attack, 0.368), SV(kP3Decay, 1), SV(kP3Sustain, 0.8),
    SV(kP4Wave, 14), SV(kP4Pitch, 0), SV(kP4Fine, 12), SV(kP4Level, 0.2), SV(kP4Cutoff, 0.9), SV(kP4Reso, 0), SV(kP4EnvCut, 0), SV(kP4Attack, 0.01), SV(kP4Decay, 4.954), SV(kP4Sustain, 0.58),
    SV(kUStruct, 0), SV(kUAttack, 1), SV(kUAttackLvl, 0.26), SV(kLStruct, 0), SV(kLAttack, 0), SV(kLAttackLvl, 0.6), SV(kBalance, 0.35),
    SV(kP1Release, 2.2),
    SV(kP2Release, 2.2),
    SV(kUPan, -0.35),
    SV(kP3Release, 2.5),
    SV(kLPan, 0.35), SV(kVibrato, 0.08), SV(kLfoDelay, 1.0), SV(kChorusMode, 2), SV(kChorusMix, 0.65),
    SV(kVolume, 1.02),
};
constexpr EnginePresetValue kHornStab[] = {
    SV(kP1Wave, 0), SV(kP1Level, 0.75), SV(kP1Cutoff, 0.4), SV(kP1Reso, 0.2), SV(kP1EnvCut, 0.6), SV(kP1Attack, 0.02), SV(kP1Decay, 0.35), SV(kP1Sustain, 0.4), SV(kP1Release, 0.2),
    SV(kP2Wave, 0), SV(kP2Fine, -12), SV(kP2Level, 0.75), SV(kP2Cutoff, 0.4), SV(kP2EnvCut, 0.6), SV(kP2Attack, 0.02), SV(kP2Decay, 0.35), SV(kP2Sustain, 0.4), SV(kP2Release, 0.2),
    SV(kUAttack, 8), SV(kUAttackLvl, 0.25),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 1), SV(kChorusMix, 0.4), SV(kBrightVel, 0.6), SV(kVolume, 0.9),
};
constexpr EnginePresetValue kWideBellPad[] = {
    SV(kP1Wave, 2), SV(kP1Pitch, 12), SV(kP1Level, 0.7), SV(kP1Attack, 0.001), SV(kP1Decay, 2.5), SV(kP1Sustain, 0.1), SV(kP1Release, 2.5),
    SV(kP2Wave, 2), SV(kP2Pitch, 31), SV(kP2Fine, 5), SV(kP2Level, 0.7), SV(kP2Attack, 0.001), SV(kP2Decay, 1.2), SV(kP2Sustain, 0.05), SV(kP2Release, 2),
    SV(kUStruct, 1), SV(kUAttack, 3), SV(kUAttackLvl, 0.4), SV(kUPan, -0.7),
    SV(kP3Wave, 0), SV(kP3Level, 0.6), SV(kP3Cutoff, 0.5), SV(kP3Attack, 1.5), SV(kP3Sustain, 0.9), SV(kP3Release, 3),
    SV(kP4Wave, 0), SV(kP4Fine, 12), SV(kP4Level, 0.6), SV(kP4Cutoff, 0.5), SV(kP4Attack, 1.5), SV(kP4Sustain, 0.9), SV(kP4Release, 3),
    SV(kLPan, 0.7), SV(kChorusMode, 2), SV(kChorusMix, 0.7), SV(kVolume, 1.1),
};
constexpr EnginePresetValue kSteelPan[] = {
    SV(kP1Wave, 2), SV(kP1Level, 0.8), SV(kP1Attack, 0.001), SV(kP1Decay, 1.0), SV(kP1Sustain, 0), SV(kP1Release, 0.5),
    SV(kP2Wave, 2), SV(kP2Pitch, 12), SV(kP2Fine, 35), SV(kP2Level, 0.5), SV(kP2Attack, 0.001), SV(kP2Decay, 0.5), SV(kP2Sustain, 0), SV(kP2Release, 0.4),
    SV(kUStruct, 1), SV(kUAttack, 1), SV(kUAttackLvl, 0.3),
    SV(kP3Wave, 2), SV(kP3Pitch, 19), SV(kP3Level, 0.3), SV(kP3Attack, 0.001), SV(kP3Decay, 0.6), SV(kP3Sustain, 0), SV(kP3Release, 0.4),
    SV(kP4Level, 0), SV(kChorusMode, 1), SV(kChorusMix, 0.3), SV(kVelocity, 0.7), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kMarimbaBar[] = {
    SV(kP1Wave, 10), SV(kP1Level, 0.85), SV(kP1Attack, 0.001), SV(kP1Sustain, 1), SV(kP1Release, 0.4),
    SV(kP2Wave, 2), SV(kP2Level, 0.55), SV(kP2Attack, 0.001), SV(kP2Decay, 0.7), SV(kP2Sustain, 0), SV(kP2Release, 0.3),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 0), SV(kVelocity, 0.75), SV(kVolume, 1.8),
};
constexpr EnginePresetValue kWirePluck[] = {
    SV(kP1Wave, 9), SV(kP1Level, 0.7), SV(kP1Attack, 0.001), SV(kP1Sustain, 1), SV(kP1Release, 0.4),
    SV(kP2Wave, 1), SV(kP2Level, 0.55), SV(kP2Cutoff, 0.35), SV(kP2Reso, 0.6), SV(kP2EnvCut, 0.6), SV(kP2Attack, 0.001), SV(kP2Decay, 0.45), SV(kP2Sustain, 0), SV(kP2Release, 0.3),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 2), SV(kChorusMix, 0.4), SV(kBrightVel, 0.5), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kRoundBass[] = {
    SV(kP1Wave, 0), SV(kP1Pitch, -12), SV(kP1Level, 0.7), SV(kP1Cutoff, 0.35), SV(kP1EnvCut, 0.35), SV(kP1Attack, 0.002), SV(kP1Decay, 0.5), SV(kP1Sustain, 0.6), SV(kP1Release, 0.12),
    SV(kP2Wave, 2), SV(kP2Pitch, -24), SV(kP2Level, 0.75), SV(kP2Attack, 0.002), SV(kP2Sustain, 1), SV(kP2Release, 0.12),
    SV(kUAttack, 7), SV(kUAttackLvl, 0.3),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kChorusMode, 0), SV(kPlayMode, 1), SV(kVolume, 1.1),
};
constexpr EnginePresetValue kIceLead[] = {
    SV(kP1Wave, 1), SV(kP1Level, 0.6), SV(kP1Cutoff, 0.6), SV(kP1EnvCut, 0.2), SV(kP1Attack, 0.01), SV(kP1Sustain, 0.8), SV(kP1Release, 0.3),
    SV(kP2Wave, 2), SV(kP2Pitch, 12), SV(kP2Level, 0.5), SV(kP2Attack, 0.01), SV(kP2Sustain, 0.8), SV(kP2Release, 0.3),
    SV(kUAttack, 2), SV(kUAttackLvl, 0.3),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kVibrato, 0.15), SV(kLfoDelay, 0.4), SV(kPlayMode, 1), SV(kGlide, 0.06),
    SV(kChorusMode, 2), SV(kChorusMix, 0.4),
    SV(kVolume, 1.5),
};
constexpr EnginePresetValue kBellPiano[] = {
    SV(kP1Wave, 3), SV(kP1Level, 0.75), SV(kP1Attack, 0.001), SV(kP1Decay, 2.5), SV(kP1Sustain, 0), SV(kP1Release, 0.5),
    SV(kP2Wave, 2), SV(kP2Pitch, 24), SV(kP2Level, 0.45), SV(kP2Attack, 0.001), SV(kP2Decay, 0.8), SV(kP2Sustain, 0), SV(kP2Release, 0.4),
    SV(kUStruct, 1), SV(kUAttack, 7), SV(kUAttackLvl, 0.35), SV(kUPan, -0.2),
    SV(kP3Wave, 2), SV(kP3Pitch, 12), SV(kP3Level, 0.4), SV(kP3Attack, 0.001), SV(kP3Decay, 1.5), SV(kP3Sustain, 0), SV(kP3Release, 0.5),
    SV(kP4Level, 0), SV(kLPan, 0.2), SV(kChorusMode, 1), SV(kChorusMix, 0.5), SV(kVelocity, 0.7), SV(kBrightVel, 0.3), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kGhostPad[] = {
    SV(kP1Wave, 14), SV(kP1Level, 0.55), SV(kP1Cutoff, 0.7), SV(kP1Attack, 2.5), SV(kP1Sustain, 0.9), SV(kP1Release, 4),
    SV(kP2Wave, 15), SV(kP2Level, 0.25), SV(kP2Cutoff, 0.55), SV(kP2Reso, 0.5), SV(kP2Attack, 3), SV(kP2Sustain, 0.8), SV(kP2Release, 4), SV(kUPan, -0.6),
    SV(kP3Wave, 12), SV(kP3Pitch, -12), SV(kP3Level, 0.6), SV(kP3Cutoff, 0.6), SV(kP3Attack, 2.5), SV(kP3Sustain, 0.9), SV(kP3Release, 4),
    SV(kP4Level, 0), SV(kLPan, 0.6), SV(kLfoRate, 0.15), SV(kLfoBright, 0.4), SV(kChorusMode, 2), SV(kChorusMix, 0.8), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kSweepPad[] = {
    SV(kP1Wave, 0), SV(kP1Level, 0.6), SV(kP1Cutoff, 0.45), SV(kP1Reso, 0.45), SV(kP1Attack, 0.8), SV(kP1Sustain, 0.9), SV(kP1Release, 2.5),
    SV(kP2Wave, 1), SV(kP2Fine, 8), SV(kP2Level, 0.5), SV(kP2Cutoff, 0.45), SV(kP2Reso, 0.45), SV(kP2Attack, 0.8), SV(kP2Sustain, 0.9), SV(kP2Release, 2.5),
    SV(kP3Level, 0), SV(kBalance, -1), SV(kLfoRate, 0.12), SV(kLfoBright, 0.7), SV(kChorusMode, 2), SV(kChorusMix, 0.7), SV(kVolume, 0.9),
};
constexpr EnginePresetValue kIceBells[] = {
    SV(kP1Wave, 2), SV(kP1Pitch, 12), SV(kP1Level, 0.8), SV(kP1Attack, 0.001), SV(kP1Decay, 3.0), SV(kP1Sustain, 0), SV(kP1Release, 3),
    SV(kP2Wave, 2), SV(kP2Pitch, 22), SV(kP2Fine, 40), SV(kP2Level, 0.85), SV(kP2Attack, 0.001), SV(kP2Decay, 1.6), SV(kP2Sustain, 0), SV(kP2Release, 2),
    SV(kUStruct, 2), SV(kUAttack, 2), SV(kUAttackLvl, 0.45), SV(kUPan, -0.4),
    SV(kP3Wave, 5), SV(kP3Pitch, 12), SV(kP3Level, 0.5), SV(kP3Attack, 0.001), SV(kP3Sustain, 1), SV(kP3Release, 3),
    SV(kP4Level, 0), SV(kLPan, 0.4), SV(kChorusMode, 3), SV(kChorusMix, 0.4), SV(kVolume, 1.4),
};
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kLayrPresets[] = {
    PRESET("Crystal Halo", kCrystalHalo),
    PRESET("Glass Pad", kGlassPad),
    PRESET("Breath Choir", kBreathChoir),
    PRESET("Digital Piano", kDigitalPiano),
    PRESET("Ring Bells", kRingBells),
    PRESET("Plucked Air", kPluckedAir),
    PRESET("Soft Brass", kSoftBrass),
    PRESET("Mallet Tines", kMalletTines),
    PRESET("Night Shimmer", kNightShimmer),
    PRESET("Organ Chiff", kOrganChiff),
    PRESET("Spark Bass", kSparkBass),
    PRESET("Vox Strings", kVoxStrings),
    PRESET("Pizz Cascade", kPizzCascade),
    PRESET("Pizz Glass", kPizzGlass),
    PRESET("Harp Rain", kHarpRain),
    PRESET("Kalimba Drops", kKalimbaDrops),
    PRESET("Celesta", kCelesta),
    PRESET("Music Box", kMusicBox),
    PRESET("Hollow Flute", kHollowFlute),
    PRESET("Pan Breath", kPanBreath),
    PRESET("Warm Strings", kWarmStrings),
    PRESET("Shimmer Ensemble", kShimmerEnsemble),
    PRESET("Choir Halo", kChoirHalo),
    PRESET("Horn Stab", kHornStab),
    PRESET("Wide Bell Pad", kWideBellPad),
    PRESET("Steel Pan", kSteelPan),
    PRESET("Marimba Bar", kMarimbaBar),
    PRESET("Wire Pluck", kWirePluck),
    PRESET("Round Bass", kRoundBass),
    PRESET("Ice Lead", kIceLead),
    PRESET("Bell Piano", kBellPiano),
    PRESET("Ghost Pad", kGhostPad),
    PRESET("Sweep Pad", kSweepPad),
    PRESET("Ice Bells", kIceBells),
};
#undef PRESET
#undef SV
} // namespace

std::span<const EnginePreset> layrPresets()
{
    return kLayrPresets;
}

std::unique_ptr<InstrumentType> createLayrSynth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "LAYR",
                      .createMetadata = &LayrSynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<LayrSynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
