// Snake Leg: STRG, a string machine synth engine.
//
// Original design in the style of the 70s divide-down string machines. Each voice runs one
// phase counter at the 16' pitch; the 8' and 4' registers are derived from it by doubling,
// so the registers are phase-locked octaves of one another, and every note starts in phase
// with one free-running instrument clock (as if all notes were always running underneath the
// keys). Registers: Violin (8' saw), Viola (4' saw), Cello (16' saw), Horn (8' pulse) and
// Bow noise, then a 12 dB state-variable low-pass with its own envelope and a low cut.
// Mono voices; the stereo picture comes from the shared Ensemble and Phaser
// (EngineEnsemble, once per instrument on the mixdown).
//
// Cost notes: four polyBLEP edges and one SVF per sample; envelopes, vibrato and filter
// coefficients run every kChunk samples.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "StrgSynthVoice.h"
#include "EngineDsp.h"
#include "EngineEnsemble.h"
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

enum class StParamId : int
{
    kViolin = 0, kViola, kCello, kHorn, kHornWidth, kBow, kOctave,
    kCutoff, kResonance, kEnvAmount, kKeyTrack, kFilterVel, kLowCut,
    kAAttack, kADecay, kASustain, kARelease, kAVel,
    kFAttack, kFDecay, kFSustain, kFRelease,
    kEnsMode, kEnsDepth, kEnsSpeed, kEnsMix, kEnsTone,
    kPhMode, kPhRate, kPhDepth, kPhFeedback, kPhMix,
    kVibRate, kVibDepth, kVibDelay, kDrift,
    kPlayMode, kGlide, kBendRange, kTranspose, kVolume,
};

constexpr int kChunk = 16;
constexpr std::array<const char*, 2> kPlayModeNames = { "Retrig", "Legato" };

inline int enumIdx(Patch::optional_paramvalue_t v, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*v)), 0, maxIdx);
}

// polyBLEP residual for a falling edge at t = 0 (t: phase 0..1, dt: phase step).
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
inline float saw(float t, float dt) { return 2.f * t - 1.f - blep(t, dt); }
inline float frac(float x) { return x - static_cast<float>(static_cast<int>(x)); }

class StrgSynthVoice : public sdk::CustomSynthVoice<StrgSynthVoice, StParamId>
{
  public:
    explicit StrgSynthVoice(int voiceIdx)
    {
        rng = 0x2545F491u * static_cast<uint32_t>(voiceIdx + 1);
        drift = 0.f;
        // Each voice is a few cents off, like hand-trimmed analog dividers.
        voiceDetuneSt = randBipolar() * 0.04f;
        ampEnv.setAttack(0.35f); ampEnv.setDecay(1.f); ampEnv.setRelease(1.2f); ampEnv.sustain = 1.f;
        fltEnv.setAttack(0.5f); fltEnv.setDecay(1.5f); fltEnv.setRelease(1.2f); fltEnv.sustain = 0.6f;
    }

    bool isActive() final { return ampEnv.stage != Adsr::Stage::kIdle; }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/, note_t note, float vel, bool isLegatoStep) final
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
        velocity = vel;
        if (wasIdle)
        {
            // Start in phase with the instrument's free-running clock (divide-down feel).
            const double t = ensembleClock(owner());
            const double f16 = 0.5 * sdk::kNoteA4Freq *
                               std::exp2((currentNote + transposeSt + octaveSt - kNoteA4) / 12.0);
            const double ph = f16 * t;
            p16 = static_cast<float>(ph - std::floor(ph));
            ampEnv.level = 0.f;
            svf.reset();
            lowCutZ = 0.f;
            warmZ = 0.f;
        }
        ampEnv.gateOn();
        fltEnv.gateOn();
        velGain = 1.f - ampVel * (1.f - vel);
        vibPhase = 0.f;
        vibDelayLevel = vibDelayInc >= 1.f ? 1.f : 0.f;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        ampEnv.gateOff();
        fltEnv.gateOff();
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
        const bool useCello = cello > 0.001f, useViola = viola > 0.001f, useViolin = violin > 0.001f;
        const bool useHorn = horn > 0.001f, useBow = bow > 0.001f;
        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick();
            for (int n = c0; n < c0 + kChunk; ++n)
            {
                p16 += inc16;
                if (p16 >= 1.f) p16 -= 1.f;
                const float p8 = frac(2.f * p16);
                const float dt8 = 2.f * inc16;
                float s = 0.f;
                if (useCello) s += cello * saw(p16, inc16);
                if (useViolin) s += violin * saw(p8, dt8);
                if (useViola) s += viola * saw(frac(4.f * p16), 4.f * inc16);
                if (useHorn) s += horn * (saw(p8, dt8) - saw(frac(p8 + hornWidth), dt8));
                if (useBow) s += bow * randBipolar();
                // Gentle saturation of the register mix (rounds the saw edges like a tired
                // analog mixer stage), then the filter and a fixed output low-pass.
                s = softClip(s * 0.7f) * (1.f / 0.7f);
                float bp, hp;
                float y = svf.tick(s, g, k, a1, bp, hp);
                warmZ += kWarmCoef * (y - warmZ);
                y = warmZ;
                lowCutZ += lowCutK * (y - lowCutZ);
                y -= lowCutZ;
                amp += ampStep;
                out[n] = y * amp;
            }
        }
        std::copy(out.begin(), out.end(), outR.begin());
    }

    void renderPostProcessAudio(const InstrumentVoiceContext& /*ctx*/, AudioBufferStereoRef outputBuffer) final
    {
        ensembleProcess(owner(), ens, outputBuffer);
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  public:
    // Fixed output low-pass (~6 kHz, 6 dB/oct): takes the edge off the top like the
    // output stages of 70s string machines.
    static constexpr float kWarmCoef = 1.f - 0.4245f; // exp(-2 pi 6000 / 44100)
    const void* owner() { return getPatch() != nullptr ? static_cast<const void*>(getPatch()) : this; }

    inline float randBipolar()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    void controlTick()
    {
        const float dt = kChunk * kInvSr;
        vibPhase += vibRateHz * dt;
        vibPhase -= std::floor(vibPhase);
        vibDelayLevel = std::min(1.f, vibDelayLevel + vibDelayInc * kChunk);
        const float vib = sin2pi(vibPhase) * vibDelayLevel * vibDepthSt;
        // Drift: a slow random walk per voice (tape/organ-style pitch wander), in semitones.
        drift += 0.02f * (randBipolar() * driftSt - drift);

        currentNote = targetNote + (currentNote - targetNote) * glideChunk;
        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float note = currentNote + transposeSt + octaveSt + bend + vib + drift + voiceDetuneSt;
        const float f16 = 0.5f * sdk::kNoteA4Freq * std::exp2((note - kNoteA4) / 12.f);
        inc16 = std::min(0.11f, f16 * kInvSr); // 4' stays below Nyquist

        const float ae = ampEnv.tickChunk();
        const float fe = fltEnv.tickChunk();
        // Cutoff in octaves above 40 Hz: base + env + key + velocity.
        float oct = cutoff * 9.f + envAmount * 6.f * fe + keyTrack * (currentNote - 60.f) / 12.f +
                    filterVel * 3.f * (velocity - 0.7f);
        oct = std::clamp(oct, 0.f, 9.2f);
        const float fc = std::min(40.f * std::exp2(oct), 0.45f * kSr);
        g = std::tan(kPi * fc * kInvSr);
        k = 2.f - 1.9f * resonance;
        a1 = 1.f / (1.f + g * (g + k));
        const float ampT = ae * velGain * volume * 0.22f;
        ampStep = (ampT - amp) * (1.f / kChunk);
    }

    // ---- parameters ----
    float violin = 0.8f, viola = 0.5f, cello = 0.f, horn = 0.f, hornWidth = 0.3f, bow = 0.f;
    float octaveSt = 0.f;
    float cutoff = 0.7f, resonance = 0.1f, envAmount = 0.1f, keyTrack = 0.5f, filterVel = 0.f;
    float lowCutK = 0.f;
    float ampVel = 0.2f;
    float vibRateHz = 5.5f, vibDepthSt = 0.f, vibDelayInc = 1.f, driftSt = 0.f;
    float glideSec = 0.f, glideChunk = 0.f;
    float bendRange = 2.f;
    float transposeSt = 0.f;
    float volume = 1.f;
    EnsembleSettings ens{};

    // ---- state ----
    Adsr ampEnv, fltEnv;
    Svf svf;
    float g = 0.5f, k = 1.8f, a1 = 0.5f;
    float p16 = 0.f, inc16 = 0.f;
    float amp = 0.f, ampStep = 0.f;
    float lowCutZ = 0.f;
    float warmZ = 0.f;
    float voiceDetuneSt = 0.f;
    float velocity = 1.f, velGain = 1.f;
    float vibPhase = 0.f, vibDelayLevel = 1.f;
    float drift = 0.f;
    float currentNote = 60.f, targetNote = 60.f;
    uint32_t rng = 1;
};

using PH = sdk::ParamHelper<StrgSynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createFrequencyFormatter;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;
using V = StrgSynthVoice;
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

CC cc(MidiCCs c) { return CC(static_cast<uint8_t>(*c)); }

void StrgSynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<StParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<StParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    using P = StParamId;

    // Registers
    h.addParam(*P::kViolin, percentParam("Violin 8'", 0.8f, 0, 1, cc(MidiCCs::kOscParam0)), [](V& v, X x) { v.violin = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kViola, percentParam("Viola 4'", 0.5f, 0, 1), [](V& v, X x) { v.viola = std::clamp(*x, 0.f, 1.f) * 0.8f; });
    h.addParam(*P::kCello, percentParam("Cello 16'", 0.f, 0, 1), [](V& v, X x) { v.cello = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kHorn, percentParam("Horn 8'", 0.f, 0, 1), [](V& v, X x) { v.horn = std::clamp(*x, 0.f, 1.f) * 0.7f; });
    h.addParam(*P::kHornWidth, percentParam("Horn Width", 0.3f, 0, 1),
               [](V& v, X x) { v.hornWidth = 0.5f - 0.45f * std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kBow, percentParam("Bow Noise", 0.f, 0, 1), [](V& v, X x) { const float b = std::clamp(*x, 0.f, 1.f); v.bow = b * b * 0.5f; });
    h.addParam(*P::kOctave,
               { .displayName = "Octave", .defaultValue = 0.f, .minValue = -2, .maxValue = 2,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { const int i = static_cast<int>(std::lround(v)); return i > 0 ? fmt::format("+{}", i) : fmt::format("{}", i); } },
               [](V& v, X x) { v.octaveSt = std::round(*x) * 12.f; });

    // Tone
    h.addParam(*P::kCutoff, percentParam("Cutoff", 0.7f, 0, 1, cc(MidiCCs::kFilterCutoff)), [](V& v, X x) { v.cutoff = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kResonance, percentParam("Resonance", 0.1f, 0, 1, cc(MidiCCs::kFilterResonance)),
               [](V& v, X x) { v.resonance = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kEnvAmount, percentParam("Env Amount", 0.1f, -1, 1), [](V& v, X x) { v.envAmount = std::clamp(*x, -1.f, 1.f); });
    h.addParam(*P::kKeyTrack, percentParam("Key Track", 0.5f, 0, 1), [](V& v, X x) { v.keyTrack = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFilterVel, percentParam("Velocity", 0.f, 0, 1), [](V& v, X x) { v.filterVel = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kLowCut,
               { .displayName = "Low Cut", .defaultValue = 60.f, .minValue = 20, .maxValue = 600,
                 .editCurve = Curve::kExponential, .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.lowCutK = std::min(1.f, 2.f * kPi * std::clamp(*x, 20.f, 600.f) * kInvSr); });

    // Amp envelope
    h.addParam(*P::kAAttack, timeParam("Attack", 0.35f, 10, cc(MidiCCs::kAmpEnvAttack)), [](V& v, X x) { v.ampEnv.setAttack(*x); });
    h.addParam(*P::kADecay, timeParam("Decay", 1.f, 20), [](V& v, X x) { v.ampEnv.setDecay(*x); });
    h.addParam(*P::kASustain, percentParam("Sustain", 1.f, 0, 1), [](V& v, X x) { v.ampEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kARelease, timeParam("Release", 1.2f, 20, cc(MidiCCs::kAmpEnvRelease)), [](V& v, X x) { v.ampEnv.setRelease(*x); });
    h.addParam(*P::kAVel, percentParam("Velocity", 0.2f, 0, 1), [](V& v, X x) { v.ampVel = std::clamp(*x, 0.f, 1.f); });

    // Filter envelope
    h.addParam(*P::kFAttack, timeParam("Attack", 0.5f, 10), [](V& v, X x) { v.fltEnv.setAttack(*x); });
    h.addParam(*P::kFDecay, timeParam("Decay", 1.5f, 20), [](V& v, X x) { v.fltEnv.setDecay(*x); });
    h.addParam(*P::kFSustain, percentParam("Sustain", 0.6f, 0, 1), [](V& v, X x) { v.fltEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFRelease, timeParam("Release", 1.2f, 20), [](V& v, X x) { v.fltEnv.setRelease(*x); });

    // Ensemble
    h.addParam(*P::kEnsMode, enumParam("Ensemble", kEnsembleNames, 1), [](V& v, X x) { v.ens.mode = enumIdx(x, 3); });
    h.addParam(*P::kEnsDepth, percentParam("Depth", 1.f, 0, 2), [](V& v, X x) { v.ens.depth = std::clamp(*x, 0.f, 2.f); });
    h.addParam(*P::kEnsSpeed, percentParam("Speed", 1.f, 0, 2), [](V& v, X x) { v.ens.speed = std::clamp(*x, 0.1f, 2.f); });
    h.addParam(*P::kEnsMix, percentParam("Mix", 0.7f, 0, 1), [](V& v, X x) { v.ens.mix = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kEnsTone, percentParam("Wet Tone", 0.45f, 0, 1), [](V& v, X x) { v.ens.tone = std::clamp(*x, 0.f, 1.f); });

    // Phaser
    h.addParam(*P::kPhMode, enumParam("Phaser", kPhaserNames, 0), [](V& v, X x) { v.ens.phaser = enumIdx(x, 2); });
    h.addParam(*P::kPhRate,
               { .displayName = "Rate", .defaultValue = 0.25f, .minValue = 0.02f, .maxValue = 8,
                 .editCurve = Curve::kExponential, .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.ens.phRate = std::max(0.01f, *x); });
    h.addParam(*P::kPhDepth, percentParam("Depth", 0.7f, 0, 1), [](V& v, X x) { v.ens.phDepth = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kPhFeedback, percentParam("Feedback", 0.4f, 0, 0.9f), [](V& v, X x) { v.ens.phFeedback = std::clamp(*x, 0.f, 0.9f); });
    h.addParam(*P::kPhMix, percentParam("Mix", 0.6f, 0, 1), [](V& v, X x) { v.ens.phMix = std::clamp(*x, 0.f, 1.f); });

    // Vibrato
    h.addParam(*P::kVibRate,
               { .displayName = "Rate", .defaultValue = 5.5f, .minValue = 0.1f, .maxValue = 12,
                 .editCurve = Curve::kExponential, .midiCC = cc(MidiCCs::kLfo1Frequency),
                 .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.vibRateHz = std::max(0.05f, *x); });
    h.addParam(*P::kVibDepth, percentParam("Depth", 0.f, 0, 1), [](V& v, X x) { v.vibDepthSt = *x * *x * 1.5f; });
    h.addParam(*P::kVibDelay, timeParam("Delay", 0.f, 5), [](V& v, X x) { v.vibDelayInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*P::kDrift, percentParam("Drift", 0.f, 0, 1), [](V& v, X x) { v.driftSt = *x * 0.35f; });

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
    h.addParam(*P::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](V& v, X x) { v.volume = std::max(0.f, *x); });

    auto el = [](int id) { return E{ .type = E::Type::kParam, .id = id }; };
    auto range = [&](P from, P to)
    {
        std::vector<E> v;
        for (int i = *from; i <= *to; ++i) v.push_back(el(i));
        return v;
    };
    metadata.layoutFlat = Patch::Metadata::EditorLayout{
        .sections = {
          { .name = "Registers", .shortName = "Regs", .elements = range(P::kViolin, P::kOctave) },
          { .name = "Tone", .shortName = "Tone", .elements = range(P::kCutoff, P::kLowCut) },
          { .name = "Amp Env", .shortName = "Amp Env", .elements = range(P::kAAttack, P::kAVel) },
          { .name = "Tone Env", .shortName = "Tone Env", .elements = range(P::kFAttack, P::kFRelease) },
          { .name = "Ensemble", .shortName = "Ensembl", .elements = range(P::kEnsMode, P::kEnsTone) },
          { .name = "Phaser", .shortName = "Phaser", .elements = range(P::kPhMode, P::kPhMix) },
          { .name = "Vibrato", .shortName = "Vibrato", .elements = range(P::kVibRate, P::kDrift) },
          { .name = "Voice", .shortName = "Voice", .elements = range(P::kPlayMode, P::kVolume) },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Ensemble",
                       .modifiers = { { *StParamId::kEnsDepth, 0.6f }, { *StParamId::kEnsMix, 0.3f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Bright", .modifiers = { { *StParamId::kCutoff, 0.5f } }, .bipolar = true };
        macros[2] = M{ .displayName = "Attack",
                       .modifiers = { { *StParamId::kAAttack, 0.5f }, { *StParamId::kFAttack, 0.4f } }, .bipolar = true };
        macros[3] = M{ .displayName = "Release",
                       .modifiers = { { *StParamId::kARelease, 0.5f }, { *StParamId::kFRelease, 0.4f } }, .bipolar = true };
        macros[4] = M{ .displayName = "Phaser", .modifiers = { { *StParamId::kPhMix, 0.5f } }, .bipolar = true };
        macros[5] = M{ .displayName = "Octaves",
                       .modifiers = { { *StParamId::kCello, 0.5f }, { *StParamId::kViola, 0.5f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kStrgSynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = StParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
// Defaults: Violin 80 %, Viola 50 %, Cutoff 70 %, Attack 0.35 s, Release 1.2 s, Classic ensemble.
constexpr EnginePresetValue kClassicEnsemble[] = {
    SV(kViolin, 0.8), SV(kViola, 0.5),
    // Tone measured against Solina recordings: darker, and the same shape at every pitch.
    SV(kCutoff, 0.5), SV(kKeyTrack, 1.0),
};
constexpr EnginePresetValue kPhasedStrings[] = {
    SV(kViolin, 0.85), SV(kViola, 0.6), SV(kCutoff, 0.75),
    SV(kPhMode, 1), SV(kPhRate, 0.18), SV(kPhDepth, 0.8), SV(kPhFeedback, 0.55), SV(kPhMix, 0.8),
    SV(kARelease, 1.8),
};
constexpr EnginePresetValue kCelloSwell[] = {
    SV(kViolin, 0.6), SV(kViola, 0.0), SV(kCello, 0.9), SV(kCutoff, 0.55), SV(kVolume, 0.85),
    SV(kEnvAmount, 0.3), SV(kFAttack, 1.2), SV(kFDecay, 2.5), SV(kFSustain, 0.5),
    SV(kAAttack, 0.9), SV(kARelease, 1.6), SV(kEnsMode, 2), SV(kEnsMix, 0.75),
};
constexpr EnginePresetValue kBrightBows[] = {
    SV(kViolin, 1.0), SV(kViola, 0.7), SV(kBow, 0.35), SV(kCutoff, 0.82), SV(kResonance, 0.25),
    SV(kAAttack, 0.18), SV(kARelease, 0.9), SV(kFilterVel, 0.4), SV(kAVel, 0.4), SV(kVolume, 0.85),
};
constexpr EnginePresetValue kHornSection[] = {
    SV(kViolin, 0.3), SV(kViola, 0.0), SV(kHorn, 0.9), SV(kHornWidth, 0.25), SV(kCutoff, 0.45),
    SV(kEnvAmount, 0.45), SV(kFAttack, 0.06), SV(kFDecay, 0.5), SV(kFSustain, 0.4), SV(kFilterVel, 0.5),
    SV(kAAttack, 0.05), SV(kARelease, 0.35), SV(kEnsMix, 0.4), SV(kVibDepth, 0.25), SV(kVibDelay, 0.4),
};
constexpr EnginePresetValue kOctaveWall[] = {
    SV(kViolin, 0.8), SV(kViola, 0.7), SV(kCello, 0.8), SV(kHorn, 0.25), SV(kCutoff, 0.72),
    SV(kAAttack, 0.5), SV(kARelease, 2.0), SV(kEnsMode, 3), SV(kEnsMix, 0.8), SV(kVolume, 0.6),
};
constexpr EnginePresetValue kDarkVelvet[] = {
    SV(kViolin, 0.7), SV(kViola, 0.3), SV(kCello, 0.5), SV(kCutoff, 0.42), SV(kKeyTrack, 0.3),
    SV(kAAttack, 0.8), SV(kARelease, 2.2), SV(kEnsMode, 3), SV(kEnsTone, 0.2), SV(kEnsMix, 0.85),
    SV(kVolume, 1.0),
};
constexpr EnginePresetValue kSpaceStrings[] = {
    SV(kViolin, 0.8), SV(kViola, 0.8), SV(kCutoff, 0.66), SV(kAAttack, 1.4), SV(kARelease, 3.5),
    SV(kEnsMode, 2), SV(kEnsDepth, 1.4), SV(kEnsSpeed, 0.6), SV(kEnsMix, 0.9),
    SV(kPhMode, 2), SV(kPhRate, 0.07), SV(kPhDepth, 0.9), SV(kPhFeedback, 0.3), SV(kPhMix, 0.6),
};
constexpr EnginePresetValue kPizzEnsemble[] = {
    SV(kViolin, 0.9), SV(kViola, 0.6), SV(kCutoff, 0.5), SV(kEnvAmount, 0.45),
    SV(kFAttack, 0), SV(kFDecay, 0.35), SV(kFSustain, 0),
    SV(kAAttack, 0.003), SV(kADecay, 0.6), SV(kASustain, 0), SV(kARelease, 0.4), SV(kAVel, 0.5),
    SV(kEnsMix, 0.6), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kStringBass[] = {
    SV(kViolin, 0.4), SV(kViola, 0), SV(kCello, 1.0), SV(kCutoff, 0.4), SV(kEnvAmount, 0.3),
    SV(kFAttack, 0.02), SV(kFDecay, 0.4), SV(kFSustain, 0.3), SV(kLowCut, 30),
    SV(kAAttack, 0.02), SV(kARelease, 0.25), SV(kEnsMode, 1), SV(kEnsMix, 0.35),
    SV(kPlayMode, 1), SV(kGlide, 0.03), SV(kOctave, -1), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kComboOrgan[] = {
    SV(kViolin, 0.3), SV(kViola, 0.6), SV(kCello, 0.3), SV(kHorn, 0.7), SV(kHornWidth, 0.0),
    SV(kCutoff, 0.68), SV(kAAttack, 0.008), SV(kARelease, 0.1), SV(kEnsMode, 1), SV(kEnsSpeed, 1.6),
    SV(kEnsMix, 0.5), SV(kVolume, 0.9),
};
constexpr EnginePresetValue kTapeStrings[] = {
    SV(kViolin, 0.8), SV(kViola, 0.4), SV(kCello, 0.3), SV(kCutoff, 0.52), SV(kAAttack, 0.6),
    SV(kARelease, 1.8), SV(kEnsMode, 1), SV(kEnsTone, 0.3), SV(kDrift, 0.6), SV(kVibRate, 0.7),
    SV(kVibDepth, 0.18), SV(kVolume, 1.2),
};
// ---- second batch ----
constexpr EnginePresetValue kVelvetStrings[] = {
    SV(kViolin, 0.75), SV(kViola, 0.45), SV(kCello, 0.3), SV(kCutoff, 0.55), SV(kAAttack, 0.6),
    SV(kARelease, 2.0), SV(kEnsMode, 3), SV(kEnsMix, 0.8), SV(kEnsTone, 0.3),
};
constexpr EnginePresetValue kWideStrings[] = {
    SV(kViolin, 0.85), SV(kViola, 0.6), SV(kCutoff, 0.7), SV(kAAttack, 0.4), SV(kARelease, 1.6),
    SV(kEnsMode, 2), SV(kEnsDepth, 1.3), SV(kEnsMix, 0.85),
};
constexpr EnginePresetValue kSlowAttackStrings[] = {
    SV(kViolin, 0.8), SV(kViola, 0.5), SV(kCello, 0.2), SV(kCutoff, 0.6), SV(kAAttack, 2.5), SV(kARelease, 3.0),
    SV(kEnsMode, 1), SV(kEnsMix, 0.75),
};
constexpr EnginePresetValue kPhaseSweepPad[] = {
    SV(kViolin, 0.8), SV(kViola, 0.7), SV(kCutoff, 0.68), SV(kAAttack, 0.8), SV(kARelease, 2.5), SV(kPhMode, 2),
    SV(kPhRate, 0.1), SV(kPhDepth, 0.9), SV(kPhFeedback, 0.6), SV(kPhMix, 0.8),
};
constexpr EnginePresetValue kFastPhase[] = {
    SV(kViolin, 0.85), SV(kViola, 0.5), SV(kCutoff, 0.72), SV(kAAttack, 0.25), SV(kARelease, 1.2),
    SV(kPhMode, 1), SV(kPhRate, 1.5), SV(kPhDepth, 0.6), SV(kPhFeedback, 0.4), SV(kPhMix, 0.6),
};
constexpr EnginePresetValue kCelloSection[] = {
    SV(kViolin, 0.2), SV(kViola, 0.0), SV(kCello, 1.0), SV(kCutoff, 0.45), SV(kAAttack, 0.5),
    SV(kARelease, 1.4), SV(kEnsMode, 3), SV(kEnsMix, 0.7), SV(kOctave, -1), SV(kVolume, 1.2),
};
constexpr EnginePresetValue kHighViolins[] = {
    SV(kViolin, 0.9), SV(kViola, 0.8), SV(kCutoff, 0.75), SV(kAAttack, 0.3), SV(kARelease, 1.4), SV(kOctave, 1),
    SV(kEnsMode, 2), SV(kEnsMix, 0.75), SV(kVolume, 0.8),
};
constexpr EnginePresetValue kBowedSwell[] = {
    SV(kViolin, 0.9), SV(kViola, 0.5), SV(kBow, 0.3), SV(kCutoff, 0.4), SV(kEnvAmount, 0.5), SV(kFAttack, 1.5),
    SV(kFDecay, 3), SV(kFSustain, 0.7), SV(kAAttack, 1.0), SV(kARelease, 2.0), SV(kEnsMix, 0.7),
};
constexpr EnginePresetValue kBrassEnsemble[] = {
    SV(kViolin, 0.4), SV(kViola, 0.0), SV(kHorn, 0.9), SV(kHornWidth, 0.2), SV(kCutoff, 0.42),
    SV(kEnvAmount, 0.5), SV(kFAttack, 0.1), SV(kFDecay, 0.8), SV(kFSustain, 0.5), SV(kAAttack, 0.08),
    SV(kARelease, 0.5), SV(kEnsMix, 0.5), SV(kFilterVel, 0.4),
};
constexpr EnginePresetValue kReedOrgan[] = {
    SV(kViolin, 0.2), SV(kViola, 0.5), SV(kCello, 0.2), SV(kHorn, 0.8), SV(kHornWidth, 0.6), SV(kCutoff, 0.55),
    SV(kAAttack, 0.03), SV(kARelease, 0.15), SV(kEnsMode, 1), SV(kEnsSpeed, 1.8), SV(kEnsMix, 0.5),
    SV(kVolume, 0.9),
};
constexpr EnginePresetValue kSynthChoir[] = {
    SV(kViolin, 0.7), SV(kViola, 0.6), SV(kBow, 0.4), SV(kCutoff, 0.5), SV(kResonance, 0.35), SV(kAAttack, 0.7),
    SV(kARelease, 2.0), SV(kEnsMode, 3), SV(kEnsMix, 0.8), SV(kVibDepth, 0.12), SV(kVibRate, 4.8),
    SV(kVibDelay, 0.6),
};
constexpr EnginePresetValue kPluckStrings[] = {
    SV(kViolin, 0.9), SV(kViola, 0.5), SV(kCutoff, 0.45), SV(kEnvAmount, 0.5), SV(kFAttack, 0),
    SV(kFDecay, 0.25), SV(kFSustain, 0), SV(kAAttack, 0.002), SV(kADecay, 0.9), SV(kASustain, 0),
    SV(kARelease, 0.5), SV(kEnsMix, 0.6), SV(kVolume, 1.8),
};
constexpr EnginePresetValue kDiscoStrings[] = {
    SV(kViolin, 0.95), SV(kViola, 0.7), SV(kBow, 0.2), SV(kCutoff, 0.8), SV(kAAttack, 0.15), SV(kARelease, 0.6),
    SV(kEnsMode, 2), SV(kEnsMix, 0.7), SV(kVolume, 0.9),
};
constexpr EnginePresetValue kMellowPad[] = {
    SV(kViolin, 0.6), SV(kViola, 0.3), SV(kCello, 0.4), SV(kCutoff, 0.35), SV(kKeyTrack, 0.3),
    SV(kAAttack, 1.2), SV(kARelease, 3.0), SV(kEnsMode, 3), SV(kEnsTone, 0.2), SV(kEnsMix, 0.85),
    SV(kVolume, 1.2),
};
constexpr EnginePresetValue kResonantStrings[] = {
    SV(kViolin, 0.8), SV(kViola, 0.5), SV(kCutoff, 0.5), SV(kResonance, 0.6), SV(kEnvAmount, 0.3),
    SV(kFAttack, 0.8), SV(kFDecay, 2), SV(kFSustain, 0.4), SV(kAAttack, 0.4), SV(kARelease, 1.5),
    SV(kEnsMix, 0.7), SV(kVolume, 0.9),
};
constexpr EnginePresetValue kOctaveBass[] = {
    SV(kViolin, 0.3), SV(kCello, 1.0), SV(kViola, 0), SV(kHorn, 0.4), SV(kHornWidth, 0.4), SV(kCutoff, 0.35),
    SV(kEnvAmount, 0.4), SV(kFDecay, 0.3), SV(kFSustain, 0.3), SV(kAAttack, 0.01), SV(kARelease, 0.15),
    SV(kOctave, -1), SV(kEnsMix, 0.3), SV(kPlayMode, 1), SV(kVolume, 2.0),
};
constexpr EnginePresetValue kGhostStrings[] = {
    SV(kViolin, 0.7), SV(kViola, 0.7), SV(kBow, 0.5), SV(kCutoff, 0.3), SV(kLowCut, 200), SV(kAAttack, 2.0),
    SV(kARelease, 4.0), SV(kEnsMode, 2), SV(kEnsDepth, 1.6), SV(kEnsSpeed, 0.5), SV(kEnsMix, 0.9),
    SV(kPhMode, 1), SV(kPhRate, 0.05), SV(kPhMix, 0.5), SV(kVolume, 1.4),
};
constexpr EnginePresetValue kVibratoStrings[] = {
    SV(kViolin, 0.85), SV(kViola, 0.5), SV(kCutoff, 0.65), SV(kAAttack, 0.35), SV(kARelease, 1.3),
    SV(kVibDepth, 0.25), SV(kVibRate, 5.8), SV(kVibDelay, 0.8), SV(kEnsMix, 0.6),
};
constexpr EnginePresetValue kThinStrings[] = {
    SV(kViolin, 0.9), SV(kViola, 0.0), SV(kCutoff, 0.8), SV(kLowCut, 300), SV(kAAttack, 0.4),
    SV(kARelease, 1.4), SV(kEnsMode, 2), SV(kEnsMix, 0.8), SV(kVolume, 1.1),
};
constexpr EnginePresetValue kWarmHorns[] = {
    SV(kViolin, 0.2), SV(kHorn, 0.9), SV(kHornWidth, 0.45), SV(kCello, 0.3), SV(kViola, 0), SV(kCutoff, 0.38),
    SV(kEnvAmount, 0.35), SV(kFAttack, 0.2), SV(kFDecay, 1), SV(kFSustain, 0.6), SV(kAAttack, 0.12),
    SV(kARelease, 0.6), SV(kEnsMode, 3), SV(kEnsMix, 0.5), SV(kVibDepth, 0.1), SV(kVibDelay, 0.7),
};
constexpr EnginePresetValue kDriftingTape[] = {
    SV(kViolin, 0.8), SV(kViola, 0.5), SV(kCello, 0.3), SV(kCutoff, 0.48), SV(kAAttack, 0.8),
    SV(kARelease, 2.2), SV(kDrift, 0.9), SV(kVibRate, 0.5), SV(kVibDepth, 0.25), SV(kEnsTone, 0.25),
    SV(kVolume, 1.2),
};
constexpr EnginePresetValue kFullOrchestra[] = {
    SV(kViolin, 0.9), SV(kViola, 0.7), SV(kCello, 0.8), SV(kHorn, 0.4), SV(kHornWidth, 0.3), SV(kCutoff, 0.7),
    SV(kAAttack, 0.4), SV(kARelease, 2.0), SV(kEnsMode, 3), SV(kEnsMix, 0.8), SV(kPhMode, 1), SV(kPhRate, 0.12),
    SV(kPhMix, 0.4), SV(kVolume, 0.6),
};
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kStrgPresets[] = {
    PRESET("Classic Ensemble", kClassicEnsemble),
    PRESET("Phased Strings", kPhasedStrings),
    PRESET("Cello Swell", kCelloSwell),
    PRESET("Bright Bows", kBrightBows),
    PRESET("Horn Section", kHornSection),
    PRESET("Octave Wall", kOctaveWall),
    PRESET("Dark Velvet", kDarkVelvet),
    PRESET("Space Strings", kSpaceStrings),
    PRESET("Pizz Ensemble", kPizzEnsemble),
    PRESET("String Bass", kStringBass),
    PRESET("Combo Organ", kComboOrgan),
    PRESET("Tape Strings", kTapeStrings),
    PRESET("Velvet Strings", kVelvetStrings),
    PRESET("Wide Strings", kWideStrings),
    PRESET("Slow Attack Strings", kSlowAttackStrings),
    PRESET("Phase Sweep Pad", kPhaseSweepPad),
    PRESET("Fast Phase", kFastPhase),
    PRESET("Cello Section", kCelloSection),
    PRESET("High Violins", kHighViolins),
    PRESET("Bowed Swell", kBowedSwell),
    PRESET("Brass Ensemble", kBrassEnsemble),
    PRESET("Reed Organ", kReedOrgan),
    PRESET("Synth Choir", kSynthChoir),
    PRESET("Pluck Strings", kPluckStrings),
    PRESET("Disco Strings", kDiscoStrings),
    PRESET("Mellow Pad", kMellowPad),
    PRESET("Resonant Strings", kResonantStrings),
    PRESET("Octave Bass", kOctaveBass),
    PRESET("Ghost Strings", kGhostStrings),
    PRESET("Vibrato Strings", kVibratoStrings),
    PRESET("Thin Strings", kThinStrings),
    PRESET("Warm Horns", kWarmHorns),
    PRESET("Drifting Tape", kDriftingTape),
    PRESET("Full Orchestra", kFullOrchestra),
};
#undef PRESET
#undef SV
} // namespace

std::span<const EnginePreset> strgPresets()
{
    return kStrgPresets;
}

std::unique_ptr<InstrumentType> createStrgSynth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "STRG",
                      .createMetadata = &StrgSynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<StrgSynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
