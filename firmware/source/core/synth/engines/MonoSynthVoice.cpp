// Snake Leg: MONO, a single-oscillator monosynth engine.
//
// Original design in the style of the early-80s one-VCO monosynths. One oscillator with a
// footage switch (16'/8'/4'/2') feeds a mixer of Saw, Pulse (with PWM from the LFO, the
// envelope or by hand), a Sub oscillator derived from the main phase (-1 oct square, -2 oct
// square or -2 oct narrow pulse) and Noise. Then an optional Drive stage, a 24 dB/oct
// ladder low-pass with a saturating feedback loop (self-oscillates at full Resonance), and
// one ADSR shared by filter, amp, PWM and pitch. The envelope can be triggered by the gate,
// by gate + every new note, or by the LFO. A built-in arpeggiator (tempo-synced, 1-3
// octaves) plays the held notes; glide can be off, always on, or only on legato notes.
// Monophonic by design: the voice keeps its own note stack (last-note priority); set the
// part's Polyphony to 1 to play it as a true monosynth.
//
// Cost notes: per sample one phase counter, up to four polyBLEP corrections, one LCG and a
// 4-pole zero-delay-feedback ladder with one tanh approximation; envelope, LFO, arp and the
// filter coefficients run every kChunk samples.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "MonoSynthVoice.h"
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

enum class MoParamId : int
{
    kRange = 0, kFine, kPulseWidth, kPwmSource, kPwmAmount, kVibrato, kPitchEnv, kDrift,
    kSaw, kPulse, kSub, kSubType, kNoise, kDrive,
    kCutoff, kResonance, kEnvAmount, kLfoAmount, kKeyTrack, kFilterVel,
    kAttack, kDecay, kSustain, kRelease, kTrigger, kAmpMode, kAmpVel,
    kLfoWave, kLfoRate, kLfoSync, kLfoDelay,
    kArpMode, kArpRate, kArpOctaves, kArpGate,
    kGlideMode, kGlideTime, kBendRange, kTranspose, kVolume,
};

constexpr int kChunk = 16;
constexpr std::array<const char*, 4> kRangeNames = { "16'", "8'", "4'", "2'" };
constexpr std::array<const char*, 3> kPwmSourceNames = { "LFO", "Env", "Manual" };
constexpr std::array<const char*, 3> kSubTypeNames = { "-1 Oct", "-2 Oct", "-2 Pulse" };
constexpr std::array<const char*, 3> kTriggerNames = { "Gate", "Gate+Trig", "LFO" };
constexpr std::array<const char*, 2> kAmpModeNames = { "Env", "Gate" };
constexpr std::array<const char*, 4> kLfoWaveNames = { "Triangle", "Square", "Random", "Noise" };
constexpr std::array<const char*, 8> kLfoSyncNames = { "Free", "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T" };
constexpr std::array<float, 8> kLfoSyncBeats = { 1.f, 4.f, 2.f, 1.f, 0.5f, 0.25f, 2.f / 3.f, 1.f / 3.f };
constexpr std::array<const char*, 6> kArpModeNames = { "Off", "Up", "Down", "Up-Down", "Random", "Played" };
constexpr std::array<const char*, 6> kArpRateNames = { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
constexpr std::array<float, 6> kArpRateBeats = { 1.f, 0.5f, 1.f / 3.f, 0.25f, 1.f / 6.f, 0.125f };
constexpr std::array<const char*, 3> kGlideModeNames = { "Off", "On", "Auto" };

enum class PwmSrc : uint8_t { kLfo, kEnv, kManual };
enum class Trig : uint8_t { kGate, kGateTrig, kLfo };
enum class Arp : uint8_t { kOff, kUp, kDown, kUpDown, kRandom, kPlayed };
enum class Glide : uint8_t { kOff, kOn, kAuto };

inline int enumIdx(Patch::optional_paramvalue_t v, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*v)), 0, maxIdx);
}

// polyBLEP residual for a falling step of 2 at t = 0 (t: phase 0..1, dt: phase step).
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

// Rational tanh approximation, exact at 0 and flat at +-3.
inline float fastTanh(float x)
{
    x = std::clamp(x, -3.f, 3.f);
    const float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}

// Sub oscillator level for main-cycle counter c (see kSubTypeNames).
inline float subLevel(int type, uint32_t c)
{
    switch (type)
    {
        case 0: return (c & 1u) ? -1.f : 1.f;
        case 1: return (c & 2u) ? -1.f : 1.f;
        default: return (c & 3u) == 0u ? 1.5f : -0.5f; // 25 % pulse, DC removed
    }
}

class MonoSynthVoice : public sdk::CustomSynthVoice<MonoSynthVoice, MoParamId>
{
  public:
    explicit MonoSynthVoice(int voiceIdx)
    {
        rng = 0x9E3779B9u * static_cast<uint32_t>(voiceIdx + 1);
        playMode = PlayMode::kLegato; // retrigger is decided here (Trigger param)
        env.rcAttack = true; // RC-style attack curve, like the analog monosynths
        env.setAttack(0.003f); env.setDecay(0.4f); env.setRelease(0.15f); env.sustain = 0.3f;
        gateEnv.setAttack(0.002f); gateEnv.setDecay(0.01f); gateEnv.setRelease(0.006f); gateEnv.sustain = 1.f;
    }

    bool isActive() final
    {
        return ampGate ? gateEnv.stage != Adsr::Stage::kIdle : env.stage != Adsr::Stage::kIdle;
    }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/, note_t note, float vel, bool isLegatoStep) final
    {
        if (arpMode != Arp::kOff)
        {
            if (!arpRunning)
            {
                arpRunning = true;
                arpPos = -1;
                arpDir = 1;
                arpCountdown = 0; // first step on the next control tick
                velocity = vel;
            }
            return;
        }
        velocity = isLegatoStep ? velocity : vel;
        playNote(static_cast<float>(note), isLegatoStep);
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        arpRunning = false;
        gateHeld = false;
        env.gateOff();
        gateEnv.gateOff();
    }

    void renderVoiceAudio(const InstrumentVoiceContext& ctx,
                          [[maybe_unused]] std::optional<AudioBufferStereoRef> inputBuffer,
                          AudioBufferStereoRef outputBuffer,
                          std::span<AudioBufferRef> /*auxOutBuffer*/) final
    {
        auto out = outputBuffer[0];
        auto outR = outputBuffer[1];
        tempo = ctx.tempo > 1.f ? ctx.tempo : 120.f;
        if (!isActive() && !arpRunning)
        {
            std::fill(out.begin(), out.end(), 0.0f);
            std::fill(outR.begin(), outR.end(), 0.0f);
            return;
        }
        const bool useSaw = sawLvl > 0.001f, usePulse = pulseLvl > 0.001f, useSub = subLvl > 0.001f;
        const bool useNoise = noiseLvl > 0.001f, useDrive = drive > 0.001f;
        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick();
            const float dt = inc;
            const float sqCoef = std::min(1.f, 1.f - std::exp(-6.2832f * 18.f * dt));
            for (int n = c0; n < c0 + kChunk; ++n)
            {
                ph += dt;
                if (ph >= 1.f)
                {
                    ph -= 1.f;
                    ++cycle;
                }
                float s = 0.f;
                if (useSaw) s += sawLvl * saw(ph, dt);
                float sq = 0.f;
                if (usePulse)
                {
                    duty += dutyStep;
                    sq += pulseLvl * (saw(ph, dt) - saw(frac(ph + duty), dt));
                }
                if (useSub)
                {
                    float v = subLevel(subType, cycle);
                    if (ph < dt) v += 0.5f * (v - subLevel(subType, cycle - 1u)) * blep(ph, dt);
                    else if (ph > 1.f - dt) v += 0.5f * (subLevel(subType, cycle + 1u) - v) * blep(ph, dt);
                    sq += subLvl * v;
                }
                // Pulse and sub edges are not ideal on the hardware: their odd harmonics fall
                // ~2 dB below an ideal square by the 11th, at every pitch. A one-pole that
                // tracks pitch (18x the note) reproduces that; the saw measured ideal.
                sqZ += sqCoef * (sq - sqZ);
                s += sqZ;
                if (useNoise) s += noiseLvl * randBipolar();
                // Analog mixer stage: soft saturation that rounds the edges and glues the
                // sources together (a little more of it as sources are stacked).
                s = softClip(s * 0.42f) * (1.f / 0.42f) * 0.5f;
                if (useDrive) s = fastTanh(s * driveGain) * driveNorm;

                // 24 dB zero-delay-feedback ladder, saturation in the feedback path.
                const float S = beta * (G3 * z1 + G2 * z2 + G * z3 + z4);
                float u = fastTanh((s - k * S) * denom);
                float v = (u - z1) * G; float y = v + z1; z1 = y + v;
                v = (y - z2) * G; y = v + z2; z2 = y + v;
                v = (y - z3) * G; y = v + z3; z3 = y + v;
                v = (y - z4) * G; y = v + z4; z4 = y + v;
                // DC / sub-sonic blocker.
                dcZ += 0.0036f * (y - dcZ);
                y -= dcZ;
                // Fixed output roll-off (two gentle poles near 7 kHz), like the output
                // stage of an old monosynth: takes the digital fizz off the top.
                warm1 += kWarmCoef * (y - warm1);
                warm2 += kWarmCoef * (warm1 - warm2);
                y = warm2;
                amp += ampStep;
                out[n] = y * amp;
            }
        }
        std::copy(out.begin(), out.end(), outR.begin());
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  public:
    static constexpr float kWarmCoef = 1.f - 0.3686f; // exp(-2 pi 7000 / 44100)

    inline float randBipolar()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    void playNote(float note, bool legato)
    {
        const bool wasIdle = !isActive();
        targetNote = note;
        const bool slide = glideMode == Glide::kOn || (glideMode == Glide::kAuto && legato);
        if (wasIdle || !slide || glideSec <= 0.001f)
        {
            currentNote = targetNote;
        }
        if (wasIdle)
        {
            z2 = z3 = z4 = 0.f;
            warm1 = warm2 = 0.f;
            z1 = 0.02f; // tiny kick so a self-oscillating filter starts without input
            lfoDelayLevel = lfoDelayInc >= 1.f ? 1.f : 0.f;
            if (lfoSyncIdx > 0)
            {
                lfoPhase = 0.f;
            }
        }
        if (!legato || wasIdle || trigger == Trig::kGateTrig)
        {
            // Analog slop: each new note lands a few cents off and the filter a touch
            // brighter or darker, scaled by Drift.
            noteDetune = randBipolar() * (0.03f + 0.25f * driftSt);
            noteCutOct = randBipolar() * (0.03f + 0.3f * driftSt);
            env.gateOn();
            gateEnv.gateOn();
            velGain = 1.f - ampVel * (1.f - velocity);
        }
        gateHeld = true;
    }

    // Arpeggiator: called once per control tick while keys are held.
    void arpTick()
    {
        const float beats = kArpRateBeats[arpRateIdx];
        const int stepLen = std::max(kChunk, static_cast<int>(beats * 60.f / tempo * kSr));
        if (arpGateLeft > 0)
        {
            arpGateLeft -= kChunk;
            if (arpGateLeft <= 0)
            {
                env.gateOff();
                gateEnv.gateOff();
                gateHeld = false;
            }
        }
        arpCountdown -= kChunk;
        if (arpCountdown > 0)
        {
            return;
        }
        arpCountdown += stepLen;
        // Build the note order from the held keys.
        std::array<int, 8> keys{};
        int n = 0;
        for (const auto& h : heldNotes)
        {
            keys[n++] = h.note;
        }
        if (n == 0)
        {
            return;
        }
        if (arpMode != Arp::kPlayed)
        {
            std::sort(keys.begin(), keys.begin() + n);
        }
        const int total = n * arpOctaves;
        int pos = 0;
        switch (arpMode)
        {
            case Arp::kDown:
                arpPos = (arpPos + 1) % total;
                pos = total - 1 - arpPos;
                break;
            case Arp::kUpDown:
                if (total == 1)
                {
                    arpPos = 0;
                }
                else
                {
                    arpPos += arpDir;
                    if (arpPos >= total) { arpPos = total - 2; arpDir = -1; }
                    if (arpPos < 0) { arpPos = std::min(1, total - 1); arpDir = 1; }
                }
                pos = arpPos;
                break;
            case Arp::kRandom:
                rng = rng * 1664525u + 1013904223u;
                pos = static_cast<int>((rng >> 16) % static_cast<uint32_t>(total));
                break;
            default:
                arpPos = (arpPos + 1) % total;
                pos = arpPos;
                break;
        }
        const float note = static_cast<float>(keys[pos % n] + 12 * (pos / n));
        playNote(note, gateHeld);
        // Gate+Trig/LFO retrigger above; plain Gate still needs a fresh attack on each step
        // when the previous step was released by the arp gate.
        arpGateLeft = arpGate >= 0.99f ? 0 : std::max(kChunk, static_cast<int>(stepLen * arpGate));
    }

    void controlTick()
    {
        const float dtc = kChunk * kInvSr;
        // LFO
        const float lfoHz = lfoSyncIdx > 0 ? tempo / 60.f / kLfoSyncBeats[lfoSyncIdx] : lfoRateHz;
        lfoPhase += lfoHz * dtc;
        bool wrapped = false;
        if (lfoPhase >= 1.f)
        {
            lfoPhase -= std::floor(lfoPhase);
            wrapped = true;
            lfoHeld = randBipolar();
        }
        float lfo;
        switch (lfoWave)
        {
            case 0: lfo = 1.f - 4.f * std::fabs(lfoPhase - 0.5f); break;
            case 1: lfo = lfoPhase < 0.5f ? 1.f : -1.f; break;
            case 2: lfo = lfoHeld; break;
            default: lfoNoise += 0.5f * (randBipolar() - lfoNoise); lfo = lfoNoise; break;
        }
        lfoDelayLevel = std::min(1.f, lfoDelayLevel + lfoDelayInc * kChunk);
        lfo *= lfoDelayLevel;

        if (arpRunning)
        {
            arpTick();
        }
        if (trigger == Trig::kLfo && wrapped && (gateHeld || arpRunning))
        {
            env.gateOn();
            gateEnv.gateOn();
        }

        // Pitch
        currentNote = targetNote + (currentNote - targetNote) * glideChunk;
        drift += 0.02f * (randBipolar() * driftSt - drift);
        const float e = env.tickChunk();
        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float note = currentNote + rangeSt + fineSt + transposeSt + bend + drift + noteDetune +
                           lfo * vibratoSt + e * pitchEnvSt;
        const float f = sdk::kNoteA4Freq * std::exp2((note - kNoteA4) / 12.f);
        inc = std::clamp(f * kInvSr, 0.f, 0.45f);

        // Pulse width
        float d = baseDuty;
        if (pwmSrc == PwmSrc::kLfo) d -= pwmAmt * 0.42f * (0.5f + 0.5f * lfo);
        else if (pwmSrc == PwmSrc::kEnv) d -= pwmAmt * 0.42f * e;
        // At 0 % width the hardware's pulse measured ~48 % duty (even harmonics ~24 dB down).
        d = std::clamp(d - 0.02f, 0.04f, 0.96f);
        dutyStep = (d - duty) * (1.f / kChunk);

        // Filter: cutoff in octaves above 20 Hz.
        float oct = cutoff * 10.f + noteCutOct + 0.6f * drift + envAmount * 8.f * e + lfoAmount * 3.f * lfo +
                    keyTrack * (currentNote + rangeSt - 60.f) / 12.f + filterVel * 3.f * (velocity - 0.6f);
        oct = std::clamp(oct, 0.f, 10.f);
        const float fc = std::min(20.f * std::exp2(oct), 0.42f * kSr);
        const float g = std::tan(kPi * fc * kInvSr);
        G = g / (1.f + g);
        G2 = G * G;
        G3 = G2 * G;
        beta = 1.f / (1.f + g);
        denom = 1.f / (1.f + k * G2 * G2);

        // Amp
        const float ge = gateEnv.tickChunk();
        const float level = ampGate ? ge : e;
        const float ampT = level * velGain * volume * resComp * 0.9f;
        ampStep = (ampT - amp) * (1.f / kChunk);
    }

    // ---- parameters ----
    float rangeSt = 0.f, fineSt = 0.f, baseDuty = 0.5f, pwmAmt = 0.f, vibratoSt = 0.f, pitchEnvSt = 0.f, driftSt = 0.f;
    PwmSrc pwmSrc = PwmSrc::kLfo;
    float sqZ = 0.f;
    float sawLvl = 0.8f, pulseLvl = 0.f, subLvl = 0.5f, noiseLvl = 0.f, drive = 0.f, driveGain = 1.f, driveNorm = 1.f;
    int subType = 0;
    float cutoff = 0.45f, k = 1.3f, resComp = 1.f, envAmount = 0.5f, lfoAmount = 0.f, keyTrack = 0.5f, filterVel = 0.3f;
    Trig trigger = Trig::kGateTrig;
    bool ampGate = false;
    float ampVel = 0.3f;
    int lfoWave = 0, lfoSyncIdx = 0;
    float lfoRateHz = 5.f, lfoDelayInc = 1.f;
    Arp arpMode = Arp::kOff;
    int arpRateIdx = 3, arpOctaves = 1;
    float arpGate = 0.5f;
    Glide glideMode = Glide::kAuto;
    float glideSec = 0.08f, glideChunk = 0.f;
    float bendRange = 2.f, transposeSt = 0.f, volume = 1.f;

    // ---- state ----
    Adsr env, gateEnv;
    float tempo = 120.f;
    float ph = 0.f, inc = 0.f, duty = 0.5f, dutyStep = 0.f;
    uint32_t cycle = 0;
    float G = 0.5f, G2 = 0.25f, G3 = 0.125f, beta = 0.5f, denom = 1.f;
    float z1 = 0.f, z2 = 0.f, z3 = 0.f, z4 = 0.f, dcZ = 0.f, warm1 = 0.f, warm2 = 0.f;
    float noteDetune = 0.f, noteCutOct = 0.f;
    float amp = 0.f, ampStep = 0.f;
    float velocity = 1.f, velGain = 1.f;
    float lfoPhase = 0.f, lfoHeld = 0.f, lfoNoise = 0.f, lfoDelayLevel = 1.f;
    float drift = 0.f;
    float currentNote = 60.f, targetNote = 60.f;
    bool gateHeld = false, arpRunning = false;
    int arpPos = -1, arpDir = 1, arpCountdown = 0, arpGateLeft = 0;
    uint32_t rng = 1;
};

using PH = sdk::ParamHelper<MonoSynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createFrequencyFormatter;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;
using V = MonoSynthVoice;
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

void updateResonance(V& v, float r)
{
    // Linear up to ~85 %, then a steep last stretch so full Resonance self-oscillates quickly
    // and strongly (pinged-filter drums, whistles).
    v.k = 4.1f * r + 13.f * std::max(0.f, r - 0.85f);
    // Partial bass make-up: a ladder loses low end as resonance rises.
    v.resComp = 1.f + 0.35f * std::min(v.k, 4.5f);
}

void MonoSynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<MoParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<MoParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    using P = MoParamId;

    // Oscillator
    h.addParam(*P::kRange, enumParam("Range", kRangeNames, 1, cc(MidiCCs::kOscParam0)),
               [](V& v, X x) { v.rangeSt = static_cast<float>((enumIdx(x, 3) - 1) * 12); });
    h.addParam(*P::kFine, percentParam("Fine", 0.f, -1, 1), [](V& v, X x) { v.fineSt = std::clamp(*x, -1.f, 1.f); });
    h.addParam(*P::kPulseWidth, percentParam("Pulse Width", 0.f, 0, 1),
               [](V& v, X x) { v.baseDuty = 0.5f - 0.45f * std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kPwmSource, enumParam("PWM Source", kPwmSourceNames, 0),
               [](V& v, X x) { v.pwmSrc = static_cast<PwmSrc>(enumIdx(x, 2)); });
    h.addParam(*P::kPwmAmount, percentParam("PWM Amount", 0.f, 0, 1), [](V& v, X x) { v.pwmAmt = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kVibrato, percentParam("LFO > Pitch", 0.f, 0, 1),
               [](V& v, X x) { const float a = std::clamp(*x, 0.f, 1.f); v.vibratoSt = a * a * 12.f; });
    h.addParam(*P::kPitchEnv, percentParam("Env > Pitch", 0.f, -1, 1),
               [](V& v, X x) { const float a = std::clamp(*x, -1.f, 1.f); v.pitchEnvSt = a * std::fabs(a) * 36.f; });
    h.addParam(*P::kDrift, percentParam("Drift", 0.3f, 0, 1), [](V& v, X x) { v.driftSt = std::clamp(*x, 0.f, 1.f) * 0.25f; });

    // Mixer
    h.addParam(*P::kSaw, percentParam("Saw", 0.8f, 0, 1), [](V& v, X x) { v.sawLvl = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kPulse, percentParam("Pulse", 0.f, 0, 1), [](V& v, X x) { v.pulseLvl = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kSub, percentParam("Sub", 0.5f, 0, 1), [](V& v, X x) { v.subLvl = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kSubType, enumParam("Sub Type", kSubTypeNames, 0), [](V& v, X x) { v.subType = enumIdx(x, 2); });
    h.addParam(*P::kNoise, percentParam("Noise", 0.f, 0, 1),
               [](V& v, X x) { const float a = std::clamp(*x, 0.f, 1.f); v.noiseLvl = a * a; });
    h.addParam(*P::kDrive, percentParam("Drive", 0.f, 0, 1),
               [](V& v, X x)
               {
                   v.drive = std::clamp(*x, 0.f, 1.f);
                   v.driveGain = 1.f + 7.f * v.drive;
                   v.driveNorm = 1.f / (1.f + 1.5f * v.drive);
               });

    // Filter
    h.addParam(*P::kCutoff, percentParam("Cutoff", 0.45f, 0, 1, cc(MidiCCs::kFilterCutoff)),
               [](V& v, X x) { v.cutoff = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kResonance, percentParam("Resonance", 0.3f, 0, 1, cc(MidiCCs::kFilterResonance)),
               [](V& v, X x) { updateResonance(v, std::clamp(*x, 0.f, 1.f)); });
    h.addParam(*P::kEnvAmount, percentParam("Env Amount", 0.5f, -1, 1), [](V& v, X x) { v.envAmount = std::clamp(*x, -1.f, 1.f); });
    h.addParam(*P::kLfoAmount, percentParam("LFO Amount", 0.f, 0, 1), [](V& v, X x) { v.lfoAmount = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kKeyTrack, percentParam("Key Track", 0.5f, 0, 1), [](V& v, X x) { v.keyTrack = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFilterVel, percentParam("Velocity", 0.3f, 0, 1), [](V& v, X x) { v.filterVel = std::clamp(*x, 0.f, 1.f); });

    // Envelope
    h.addParam(*P::kAttack, timeParam("Attack", 0.003f, 10, cc(MidiCCs::kAmpEnvAttack)), [](V& v, X x) { v.env.setAttack(*x); });
    h.addParam(*P::kDecay, timeParam("Decay", 0.4f, 10), [](V& v, X x) { v.env.setDecay(*x); });
    h.addParam(*P::kSustain, percentParam("Sustain", 0.3f, 0, 1), [](V& v, X x) { v.env.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kRelease, timeParam("Release", 0.15f, 10, cc(MidiCCs::kAmpEnvRelease)), [](V& v, X x) { v.env.setRelease(*x); });
    h.addParam(*P::kTrigger, enumParam("Trigger", kTriggerNames, 1), [](V& v, X x) { v.trigger = static_cast<Trig>(enumIdx(x, 2)); });
    h.addParam(*P::kAmpMode, enumParam("Amp", kAmpModeNames, 0), [](V& v, X x) { v.ampGate = enumIdx(x, 1) == 1; });
    h.addParam(*P::kAmpVel, percentParam("Velocity", 0.3f, 0, 1), [](V& v, X x) { v.ampVel = std::clamp(*x, 0.f, 1.f); });

    // LFO
    h.addParam(*P::kLfoWave, enumParam("Wave", kLfoWaveNames, 0), [](V& v, X x) { v.lfoWave = enumIdx(x, 3); });
    h.addParam(*P::kLfoRate,
               { .displayName = "Rate", .defaultValue = 5.f, .minValue = 0.05f, .maxValue = 40,
                 .editCurve = Curve::kExponential, .midiCC = cc(MidiCCs::kLfo1Frequency),
                 .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.lfoRateHz = std::max(0.02f, *x); });
    h.addParam(*P::kLfoSync, enumParam("Sync", kLfoSyncNames, 0), [](V& v, X x) { v.lfoSyncIdx = enumIdx(x, 7); });
    h.addParam(*P::kLfoDelay, timeParam("Delay", 0.f, 5),
               [](V& v, X x) { v.lfoDelayInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });

    // Arpeggiator
    h.addParam(*P::kArpMode, enumParam("Arp", kArpModeNames, 0),
               [](V& v, X x)
               {
                   v.arpMode = static_cast<Arp>(enumIdx(x, 5));
                   if (v.arpMode == Arp::kOff) v.arpRunning = false;
               });
    h.addParam(*P::kArpRate, enumParam("Rate", kArpRateNames, 3), [](V& v, X x) { v.arpRateIdx = enumIdx(x, 5); });
    h.addParam(*P::kArpOctaves,
               { .displayName = "Octaves", .defaultValue = 1.f, .minValue = 1, .maxValue = 3,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { return fmt::format("{}", static_cast<int>(std::lround(v))); } },
               [](V& v, X x) { v.arpOctaves = std::clamp<int>(static_cast<int>(std::lround(*x)), 1, 3); });
    h.addParam(*P::kArpGate, percentParam("Gate", 0.5f, 0, 1), [](V& v, X x) { v.arpGate = std::clamp(*x, 0.05f, 1.f); });

    // Voice
    h.addParam(*P::kGlideMode, enumParam("Glide", kGlideModeNames, 2), [](V& v, X x) { v.glideMode = static_cast<Glide>(enumIdx(x, 2)); });
    h.addParam(*P::kGlideTime, timeParam("Glide Time", 0.08f, 5),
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
          { .name = "Oscillator", .shortName = "Osc", .elements = range(P::kRange, P::kDrift) },
          { .name = "Mixer", .shortName = "Mixer", .elements = range(P::kSaw, P::kDrive) },
          { .name = "Filter", .shortName = "Filter", .elements = range(P::kCutoff, P::kFilterVel) },
          { .name = "Envelope", .shortName = "Env", .elements = range(P::kAttack, P::kAmpVel) },
          { .name = "LFO", .shortName = "LFO", .elements = range(P::kLfoWave, P::kLfoDelay) },
          { .name = "Arp", .shortName = "Arp", .elements = range(P::kArpMode, P::kArpGate) },
          { .name = "Voice", .shortName = "Voice", .elements = range(P::kGlideMode, P::kVolume) },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Cutoff", .modifiers = { { *MoParamId::kCutoff, 0.5f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Reso", .modifiers = { { *MoParamId::kResonance, 0.5f } }, .bipolar = true };
        macros[2] = M{ .displayName = "Env Mod", .modifiers = { { *MoParamId::kEnvAmount, 0.5f } }, .bipolar = true };
        macros[3] = M{ .displayName = "Decay",
                       .modifiers = { { *MoParamId::kDecay, 0.5f }, { *MoParamId::kRelease, 0.3f } }, .bipolar = true };
        macros[4] = M{ .displayName = "Glide", .modifiers = { { *MoParamId::kGlideTime, 0.5f } }, .bipolar = true };
        macros[5] = M{ .displayName = "Sub", .modifiers = { { *MoParamId::kSub, 0.5f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kMonoSynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = MoParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
// Defaults: 8' saw 80 % + -1 oct sub 50 %, Cutoff 45 %, Reso 30 %, Env 50 %, A 3 ms D 0.4 s S 30 %,
// Gate+Trig, Auto glide 80 ms, Drift 30 %.
constexpr EnginePresetValue kClassicMono[] = {
    SV(kSaw, 0.8), SV(kSub, 0.5),
};
// ---- Basses ----
constexpr EnginePresetValue kRubberBass[] = {
    SV(kRange, 0), SV(kSaw, 0.0), SV(kPulse, 0.8), SV(kPulseWidth, 0.35), SV(kSub, 0.7),
    SV(kCutoff, 0.3), SV(kResonance, 0.45), SV(kEnvAmount, 0.45), SV(kDecay, 0.25), SV(kSustain, 0.1),
    SV(kRelease, 0.08), SV(kGlideTime, 0.05),
};
constexpr EnginePresetValue kSubThump[] = {
    SV(kRange, 0), SV(kSaw, 0.2), SV(kSub, 1.0), SV(kSubType, 0), SV(kCutoff, 0.22), SV(kResonance, 0.1),
    SV(kEnvAmount, 0.35), SV(kDecay, 0.18), SV(kSustain, 0.6), SV(kRelease, 0.1), SV(kKeyTrack, 0.2),
};
constexpr EnginePresetValue kAcidSquelch[] = {
    SV(kSaw, 1.0), SV(kSub, 0.0), SV(kCutoff, 0.28), SV(kResonance, 0.82), SV(kEnvAmount, 0.6),
    SV(kDecay, 0.22), SV(kSustain, 0.0), SV(kRelease, 0.06), SV(kFilterVel, 0.7), SV(kDrive, 0.45),
    SV(kGlideTime, 0.06), SV(kKeyTrack, 0.3), SV(kVolume, 1.0),
};
constexpr EnginePresetValue kPluckBass[] = {
    SV(kRange, 0), SV(kSaw, 0.9), SV(kSub, 0.6), SV(kCutoff, 0.25), SV(kResonance, 0.2), SV(kEnvAmount, 0.55),
    SV(kDecay, 0.16), SV(kSustain, 0.0), SV(kRelease, 0.12), SV(kAmpVel, 0.5),
};
constexpr EnginePresetValue kWobbleSub[] = {
    SV(kRange, 0), SV(kSaw, 0.9), SV(kSub, 0.8), SV(kCutoff, 0.3), SV(kResonance, 0.5), SV(kEnvAmount, 0.1),
    SV(kLfoAmount, 0.55), SV(kLfoWave, 0), SV(kLfoSync, 4), SV(kSustain, 1.0), SV(kRelease, 0.1),
    SV(kDrive, 0.3), SV(kGlideMode, 0),
};
constexpr EnginePresetValue kFatSquareBass[] = {
    SV(kRange, 0), SV(kSaw, 0.0), SV(kPulse, 0.9), SV(kSub, 0.9), SV(kSubType, 1), SV(kCutoff, 0.35),
    SV(kResonance, 0.15), SV(kEnvAmount, 0.35), SV(kDecay, 0.3), SV(kSustain, 0.4), SV(kDrive, 0.35),
};
constexpr EnginePresetValue kGateBass[] = {
    SV(kRange, 0), SV(kSaw, 0.7), SV(kPulse, 0.4), SV(kSub, 0.6), SV(kCutoff, 0.33), SV(kResonance, 0.35),
    SV(kEnvAmount, 0.4), SV(kDecay, 0.12), SV(kSustain, 0.0), SV(kAmpMode, 1), SV(kGlideMode, 0),
};
constexpr EnginePresetValue kGlideBass[] = {
    SV(kRange, 0), SV(kSaw, 0.9), SV(kSub, 0.7), SV(kCutoff, 0.32), SV(kResonance, 0.5), SV(kEnvAmount, 0.45),
    SV(kDecay, 0.35), SV(kSustain, 0.2), SV(kTrigger, 0), SV(kGlideMode, 2), SV(kGlideTime, 0.12),
};
constexpr EnginePresetValue kRezBass[] = {
    SV(kRange, 0), SV(kSaw, 1.0), SV(kSub, 0.4), SV(kCutoff, 0.2), SV(kResonance, 0.75), SV(kEnvAmount, 0.55),
    SV(kDecay, 0.3), SV(kSustain, 0.05), SV(kFilterVel, 0.5), SV(kVolume, 1.1),
};
constexpr EnginePresetValue kDarkPulseBass[] = {
    SV(kRange, 0), SV(kSaw, 0.0), SV(kPulse, 1.0), SV(kPulseWidth, 0.6), SV(kPwmSource, 1), SV(kPwmAmount, 0.5),
    SV(kSub, 0.6), SV(kSubType, 2), SV(kCutoff, 0.26), SV(kResonance, 0.2), SV(kEnvAmount, 0.3),
    SV(kDecay, 0.5), SV(kSustain, 0.3),
};
constexpr EnginePresetValue kBounceBass[] = {
    SV(kRange, 0), SV(kSaw, 0.8), SV(kSub, 0.7), SV(kPitchEnv, 0.22), SV(kCutoff, 0.3), SV(kResonance, 0.3),
    SV(kEnvAmount, 0.5), SV(kDecay, 0.12), SV(kSustain, 0.15), SV(kRelease, 0.1),
};
constexpr EnginePresetValue kHollowBass[] = {
    SV(kRange, 0), SV(kSaw, 0.0), SV(kPulse, 0.9), SV(kPulseWidth, 0.0), SV(kSub, 0.0), SV(kCutoff, 0.38),
    SV(kResonance, 0.25), SV(kEnvAmount, 0.3), SV(kDecay, 0.4), SV(kSustain, 0.5), SV(kKeyTrack, 0.7),
};
// ---- Leads ----
constexpr EnginePresetValue kSawLead[] = {
    SV(kSaw, 1.0), SV(kSub, 0.3), SV(kCutoff, 0.55), SV(kResonance, 0.25), SV(kEnvAmount, 0.3),
    SV(kAttack, 0.01), SV(kDecay, 0.6), SV(kSustain, 0.7), SV(kRelease, 0.25),
    SV(kVibrato, 0.18), SV(kLfoRate, 5.5), SV(kLfoDelay, 0.5), SV(kGlideTime, 0.06),
};
constexpr EnginePresetValue kPulseLead[] = {
    SV(kRange, 2), SV(kSaw, 0.0), SV(kPulse, 1.0), SV(kPulseWidth, 0.3), SV(kPwmAmount, 0.35), SV(kSub, 0.3),
    SV(kCutoff, 0.6), SV(kResonance, 0.2), SV(kEnvAmount, 0.25), SV(kSustain, 0.8), SV(kRelease, 0.3),
    SV(kVibrato, 0.15), SV(kLfoRate, 5.0), SV(kLfoDelay, 0.4),
};
constexpr EnginePresetValue kSquealLead[] = {
    SV(kRange, 2), SV(kSaw, 1.0), SV(kSub, 0.0), SV(kCutoff, 0.5), SV(kResonance, 0.85), SV(kEnvAmount, 0.35),
    SV(kDecay, 0.7), SV(kSustain, 0.5), SV(kRelease, 0.2), SV(kDrive, 0.5), SV(kVibrato, 0.12),
    SV(kLfoDelay, 0.3), SV(kVolume, 1.1),
};
constexpr EnginePresetValue kWhistle[] = {
    SV(kSaw, 0.0), SV(kSub, 0.0), SV(kNoise, 0.12), SV(kCutoff, 0.471), SV(kResonance, 0.9), SV(kEnvAmount, 0.0), SV(kFilterVel, 0),
    SV(kKeyTrack, 1.0), SV(kAttack, 0.04), SV(kSustain, 1.0), SV(kRelease, 0.3), SV(kTrigger, 0),
    SV(kVibrato, 0.1), SV(kLfoAmount, 0.03), SV(kLfoDelay, 0.4), SV(kGlideTime, 0.1), SV(kVolume, 1.4),
};
constexpr EnginePresetValue kGlideLead[] = {
    SV(kSaw, 0.9), SV(kPulse, 0.4), SV(kSub, 0.3), SV(kCutoff, 0.58), SV(kResonance, 0.3), SV(kEnvAmount, 0.2),
    SV(kSustain, 0.8), SV(kRelease, 0.3), SV(kTrigger, 0), SV(kGlideMode, 1), SV(kGlideTime, 0.18),
    SV(kVibrato, 0.15), SV(kLfoDelay, 0.6), SV(kVolume, 0.85),
};
constexpr EnginePresetValue kThinPwmLead[] = {
    SV(kRange, 2), SV(kSaw, 0.0), SV(kPulse, 1.0), SV(kPulseWidth, 0.5), SV(kPwmSource, 0), SV(kPwmAmount, 0.7),
    SV(kLfoRate, 3.2), SV(kSub, 0.0), SV(kCutoff, 0.7), SV(kResonance, 0.1), SV(kEnvAmount, 0.1),
    SV(kSustain, 0.9), SV(kRelease, 0.25),
};
constexpr EnginePresetValue kScreamer[] = {
    SV(kSaw, 1.0), SV(kPulse, 0.5), SV(kSub, 0.5), SV(kDrive, 0.9), SV(kCutoff, 0.6), SV(kResonance, 0.6),
    SV(kEnvAmount, 0.3), SV(kSustain, 0.8), SV(kRelease, 0.2), SV(kVibrato, 0.2), SV(kLfoDelay, 0.35),
    SV(kVolume, 1.3),
};
constexpr EnginePresetValue kMellowFlute[] = {
    SV(kRange, 2), SV(kSaw, 0.0), SV(kPulse, 0.0), SV(kSub, 0.8), SV(kSubType, 0), SV(kNoise, 0.2),
    SV(kCutoff, 0.48), SV(kResonance, 0.1), SV(kEnvAmount, 0.15), SV(kAttack, 0.07), SV(kSustain, 0.9),
    SV(kRelease, 0.25), SV(kVibrato, 0.14), SV(kLfoRate, 4.8), SV(kLfoDelay, 0.5), SV(kTrigger, 0),
};
constexpr EnginePresetValue kBrassStab[] = {
    SV(kSaw, 1.0), SV(kSub, 0.4), SV(kCutoff, 0.35), SV(kResonance, 0.15), SV(kEnvAmount, 0.5),
    SV(kAttack, 0.04), SV(kDecay, 0.35), SV(kSustain, 0.45), SV(kRelease, 0.2), SV(kFilterVel, 0.5),
    SV(kGlideMode, 0),
};
constexpr EnginePresetValue kClavPulse[] = {
    SV(kRange, 1), SV(kSaw, 0.0), SV(kPulse, 1.0), SV(kPulseWidth, 0.85), SV(kSub, 0.0), SV(kCutoff, 0.45),
    SV(kResonance, 0.35), SV(kEnvAmount, 0.45), SV(kDecay, 0.2), SV(kSustain, 0.0), SV(kRelease, 0.1),
    SV(kAmpVel, 0.6), SV(kGlideMode, 0), SV(kVolume, 1.6),
};
// ---- Arps and sequences ----
constexpr EnginePresetValue kArpBubbles[] = {
    SV(kRange, 2), SV(kSaw, 0.0), SV(kPulse, 1.0), SV(kPulseWidth, 0.3), SV(kSub, 0.0), SV(kCutoff, 0.35),
    SV(kResonance, 0.7), SV(kEnvAmount, 0.45), SV(kDecay, 0.12), SV(kSustain, 0.0), SV(kRelease, 0.12),
    SV(kArpMode, 1), SV(kArpRate, 3), SV(kArpOctaves, 2), SV(kArpGate, 0.5), SV(kGlideMode, 0),
};
constexpr EnginePresetValue kUpDownPluck[] = {
    SV(kSaw, 1.0), SV(kSub, 0.3), SV(kCutoff, 0.32), SV(kResonance, 0.45), SV(kEnvAmount, 0.5),
    SV(kDecay, 0.18), SV(kSustain, 0.0), SV(kRelease, 0.15), SV(kArpMode, 3), SV(kArpRate, 3),
    SV(kArpOctaves, 2), SV(kArpGate, 0.6), SV(kGlideMode, 0),
};
constexpr EnginePresetValue kRandomBlips[] = {
    SV(kRange, 2), SV(kSaw, 0.6), SV(kPulse, 0.6), SV(kSub, 0.0), SV(kCutoff, 0.4), SV(kResonance, 0.6),
    SV(kEnvAmount, 0.5), SV(kDecay, 0.06), SV(kSustain, 0.0), SV(kRelease, 0.05), SV(kArpMode, 4),
    SV(kArpRate, 5), SV(kArpOctaves, 3), SV(kArpGate, 0.4), SV(kGlideMode, 0), SV(kVolume, 1.1),
};
constexpr EnginePresetValue kOctaveArp[] = {
    SV(kRange, 0), SV(kSaw, 0.9), SV(kSub, 0.5), SV(kCutoff, 0.3), SV(kResonance, 0.4), SV(kEnvAmount, 0.45),
    SV(kDecay, 0.2), SV(kSustain, 0.1), SV(kArpMode, 1), SV(kArpRate, 3), SV(kArpOctaves, 2),
    SV(kArpGate, 0.7), SV(kGlideMode, 0),
};
constexpr EnginePresetValue kLfoTrigger[] = {
    SV(kSaw, 0.8), SV(kPulse, 0.4), SV(kSub, 0.5), SV(kCutoff, 0.3), SV(kResonance, 0.55), SV(kEnvAmount, 0.5),
    SV(kDecay, 0.1), SV(kSustain, 0.0), SV(kRelease, 0.1), SV(kTrigger, 2), SV(kLfoWave, 1), SV(kLfoSync, 5),
    SV(kGlideMode, 0),
};
constexpr EnginePresetValue kSampleHoldBurble[] = {
    SV(kSaw, 0.8), SV(kPulse, 0.3), SV(kSub, 0.3), SV(kCutoff, 0.42), SV(kResonance, 0.75), SV(kEnvAmount, 0.0),
    SV(kLfoAmount, 0.6), SV(kLfoWave, 2), SV(kLfoSync, 5), SV(kSustain, 1.0), SV(kRelease, 0.3),
    SV(kGlideMode, 0), SV(kVolume, 0.85),
};
// ---- Effects and drums ----
constexpr EnginePresetValue kLaserZap[] = {
    SV(kRange, 2), SV(kSaw, 1.0), SV(kSub, 0.0), SV(kPitchEnv, 0.75), SV(kCutoff, 0.6), SV(kResonance, 0.5),
    SV(kEnvAmount, 0.3), SV(kDecay, 0.25), SV(kSustain, 0.0), SV(kRelease, 0.2), SV(kGlideMode, 0),
    SV(kVolume, 1.8),
};
constexpr EnginePresetValue kAnalogKick[] = {
    SV(kRange, 1), SV(kSaw, 0.0), SV(kSub, 0.0), SV(kPulse, 0.0), SV(kNoise, 0.15), SV(kCutoff, 0.35), SV(kResonance, 1.0), SV(kFilterVel, 0),
    SV(kEnvAmount, 0.45), SV(kKeyTrack, 1.0), SV(kAttack, 0.0), SV(kDecay, 0.25), SV(kSustain, 0.0),
    SV(kRelease, 0.2), SV(kAmpVel, 0.4), SV(kGlideMode, 0), SV(kDrive, 0.3), SV(kVolume, 1.6), SV(kDrift, 0),
};
constexpr EnginePresetValue kNoiseSnare[] = {
    SV(kSaw, 0.0), SV(kSub, 0.6), SV(kSubType, 0), SV(kNoise, 1.0), SV(kPitchEnv, 0.15), SV(kCutoff, 0.7),
    SV(kResonance, 0.2), SV(kEnvAmount, 0.2), SV(kDecay, 0.13), SV(kSustain, 0.0), SV(kRelease, 0.12),
    SV(kKeyTrack, 0.0), SV(kGlideMode, 0), SV(kVolume, 1.1), SV(kDrift, 0),
};
constexpr EnginePresetValue kTickHat[] = {
    SV(kSaw, 0.0), SV(kSub, 0.0), SV(kNoise, 1.0), SV(kCutoff, 0.92), SV(kResonance, 0.4), SV(kEnvAmount, 0.0),
    SV(kKeyTrack, 0.0), SV(kDecay, 0.04), SV(kSustain, 0.0), SV(kRelease, 0.04), SV(kAmpVel, 0.6),
    SV(kGlideMode, 0), SV(kDrift, 0), SV(kVolume, 1.7),
};
constexpr EnginePresetValue kWindSweep[] = {
    SV(kSaw, 0.0), SV(kSub, 0.0), SV(kNoise, 1.0), SV(kCutoff, 0.5), SV(kResonance, 0.8), SV(kEnvAmount, 0.0),
    SV(kKeyTrack, 0.6), SV(kLfoAmount, 0.5), SV(kLfoWave, 0), SV(kLfoRate, 0.15), SV(kAttack, 0.8),
    SV(kSustain, 1.0), SV(kRelease, 1.5), SV(kGlideMode, 0), SV(kVolume, 0.9),
};
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kMonoPresets[] = {
    PRESET("Classic Mono", kClassicMono),
    PRESET("Rubber Bass", kRubberBass),
    PRESET("Sub Thump", kSubThump),
    PRESET("Acid Squelch", kAcidSquelch),
    PRESET("Pluck Bass", kPluckBass),
    PRESET("Wobble Sub", kWobbleSub),
    PRESET("Fat Square Bass", kFatSquareBass),
    PRESET("Gate Bass", kGateBass),
    PRESET("Glide Bass", kGlideBass),
    PRESET("Rez Bass", kRezBass),
    PRESET("Dark Pulse Bass", kDarkPulseBass),
    PRESET("Bounce Bass", kBounceBass),
    PRESET("Hollow Bass", kHollowBass),
    PRESET("Saw Lead", kSawLead),
    PRESET("Pulse Lead", kPulseLead),
    PRESET("Squeal Lead", kSquealLead),
    PRESET("Whistle", kWhistle),
    PRESET("Glide Lead", kGlideLead),
    PRESET("Thin PWM Lead", kThinPwmLead),
    PRESET("Screamer", kScreamer),
    PRESET("Mellow Flute", kMellowFlute),
    PRESET("Brass Stab", kBrassStab),
    PRESET("Clav Pulse", kClavPulse),
    PRESET("Arp Bubbles", kArpBubbles),
    PRESET("Up-Down Pluck", kUpDownPluck),
    PRESET("Random Blips", kRandomBlips),
    PRESET("Octave Arp", kOctaveArp),
    PRESET("LFO Trigger", kLfoTrigger),
    PRESET("Random Burble", kSampleHoldBurble),
    PRESET("Laser Zap", kLaserZap),
    PRESET("Analog Kick", kAnalogKick),
    PRESET("Noise Snare", kNoiseSnare),
    PRESET("Tick Hat", kTickHat),
    PRESET("Wind Sweep", kWindSweep),
};
#undef PRESET
#undef SV
} // namespace

std::span<const EnginePreset> monoPresets()
{
    return kMonoPresets;
}

std::unique_ptr<InstrumentType> createMonoSynth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "MONO",
                      .createMetadata = &MonoSynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<MonoSynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
