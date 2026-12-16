// Snake Leg: PD8, a phase distortion synth engine.
//
// Original design in the style of the mid-80s phase distortion keyboards: each of two lines
// reads a cosine through a bent phase. Shape sets how far the phase is bent from a plain sine
// towards the line's wave (Saw, Square, Pulse, Double Sine, Saw Pulse) or, for the three Reso
// waves, how high a windowed resonant sine sits. A line can alternate between two waves every
// cycle. Each line has its own Shape and Amp envelopes (ADSR); lines combine as 1, 2, 1+2 or
// doubled, with Ring or Noise mod on line 2. Mono voices, stereo through the shared chorus.
//
// Cost notes: no tables and no filter; the bend is piecewise linear, the knee is kept a few
// samples wide (from the pitch) to keep aliasing down. Modulation runs every kChunk samples.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "Pd8SynthVoice.h"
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

enum class PdParamId : int
{
    kLineMode = 0, kMod, kL2Level, kL2Detune, kL2Octave, kTranspose, kVolume,
    // Line 1 (Line 2 = Line 1 + kLineParams)
    kL1Wave1, kL1Wave2, kL1Shape, kL1ShapeEnv, kL1ShapeKey, kL1ShapeVel, kL1PitchEnv,
    kL1SAttack, kL1SDecay, kL1SSustain, kL1SRelease,
    kL1AAttack, kL1ADecay, kL1ASustain, kL1ARelease, kL1AVel,
    kL2Wave1, kL2Wave2, kL2Shape, kL2ShapeEnv, kL2ShapeKey, kL2ShapeVel, kL2PitchEnv,
    kL2SAttack, kL2SDecay, kL2SSustain, kL2SRelease,
    kL2AAttack, kL2ADecay, kL2ASustain, kL2ARelease, kL2AVel,
    kLfoWave, kLfoRate, kLfoDelay, kLfoPitch, kLfoShape,
    kPlayMode, kGlide, kBendRange, kTone, kChorus, kChorusMix,
};
constexpr int kLineParams = 16;
enum LineField : int
{
    kWave1 = 0, kWave2, kShape, kShapeEnv, kShapeKey, kShapeVel, kPitchEnv,
    kSAttack, kSDecay, kSSustain, kSRelease, kAAttack, kADecay, kASustain, kARelease, kAVel
};
constexpr int lineParam(int line, int field) { return *PdParamId::kL1Wave1 + line * kLineParams + field; }

constexpr int kChunk = 16;
constexpr std::array<const char*, 8> kWaveNames = { "Saw", "Square", "Pulse", "Double Sine",
                                                    "Saw Pulse", "Reso Saw", "Reso Tri", "Reso Trap" };
constexpr std::array<const char*, 9> kWave2Names = { "Off", "Saw", "Square", "Pulse", "Double Sine",
                                                     "Saw Pulse", "Reso Saw", "Reso Tri", "Reso Trap" };
constexpr std::array<const char*, 5> kLineModeNames = { "1", "2", "1+2", "1+1 Oct", "1+2 Oct" };
constexpr std::array<const char*, 3> kModNames = { "Off", "Ring", "Noise" };
constexpr std::array<const char*, 5> kLfoWaveNames = { "Tri", "Saw Up", "Saw Down", "Square", "Sine" };
constexpr std::array<const char*, 2> kPlayModeNames = { "Retrig", "Legato" };

inline int enumIdx(Patch::optional_paramvalue_t v, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*v)), 0, maxIdx);
}

// One sample of wave w at phase ph (0..1) with bend d (0..1). k = narrowest knee, r = reso ratio,
// f2 = (2k)^d and f4 = (4k)^d (worked out per chunk).
// Saw, Square and Pulse move the knee of the phase map with the bend, as the mid-80s phase
// distortion keyboards do: at 0 the knee sits where the map is straight (a pure cosine), and it
// slides exponentially towards its narrowest point as the bend opens, so a sweep sounds like a
// filter opening evenly (harmonics come in from the bottom), not like a mix of sine and full wave.
inline float pdWave(int w, float ph, float d, float k, float r, float f2, float f4)
{
    float full; // bent phase map
    switch (w)
    {
        case 0: // Saw: rise to half a cycle by the knee, then the slow rest
        {
            const float xk = 0.5f * f2;
            const float m = ph < xk ? 0.5f * ph / xk : 0.5f + 0.5f * (ph - xk) / (1.f - xk);
            return sin2pi(m + 0.25f);
        }
        case 1: // Square: each half rises by the knee, then holds
        {
            const float h = ph < 0.5f ? ph : ph - 0.5f;
            const float base = ph < 0.5f ? 0.f : 0.5f;
            const float xk = 0.5f * f4;
            return sin2pi(base + 0.5f * std::min(h / xk, 1.f) + 0.25f);
        }
        case 2: // Pulse: one cycle by the knee, then holds
        {
            const float xk = f4;
            return sin2pi(std::min(ph / xk, 1.f) + 0.25f);
        }
        case 3: // Double Sine: the second harmonic bends the phase (smooth, no knee)
            return sin2pi(ph + 0.25f + d * 0.35f * sin2pi(2.f * ph));
        case 4: // Saw Pulse: one bent cycle in the first half, then a flat top
        {
            if (ph < 0.5f)
            {
                const float t = 2.f * ph;
                full = t < k ? 0.5f * t / k : 0.5f + 0.5f * (t - k) / (1.f - k);
            }
            else
            {
                full = 1.f;
            }
            break;
        }
        default: // Reso waves: a sine at r times the pitch, restarted every cycle, under a window
        {
            float t = ph * r;
            t -= static_cast<float>(static_cast<int>(t));
            const float res = 0.5f - 0.5f * sin2pi(t + 0.25f); // 0..1
            float win;
            if (w == 5) win = 1.f - ph;
            else if (w == 6) win = ph < 0.5f ? 2.f * ph : 2.f - 2.f * ph;
            else win = ph < 0.5f ? 1.f : 2.f - 2.f * ph;
            return 1.f - 2.f * win * res;
        }
    }
    const float p = ph + d * (full - ph);
    return sin2pi(p + 0.25f); // cosine
}

class Pd8SynthVoice : public sdk::CustomSynthVoice<Pd8SynthVoice, PdParamId>
{
  public:
    explicit Pd8SynthVoice(int voiceIdx)
    {
        rng = 0x1B873593u * static_cast<uint32_t>(voiceIdx + 1);
        for (auto& l : line)
        {
            l.shapeEnv.setAttack(0.f); l.shapeEnv.setDecay(0.8f); l.shapeEnv.setRelease(0.4f); l.shapeEnv.sustain = 0.4f;
            l.ampEnv.setAttack(0.003f); l.ampEnv.setDecay(0.8f); l.ampEnv.setRelease(0.35f); l.ampEnv.sustain = 0.8f;
        }
    }

    bool isActive() final
    {
        const bool a1 = line[0].ampEnv.stage != Adsr::Stage::kIdle;
        const bool a2 = line[1].ampEnv.stage != Adsr::Stage::kIdle;
        // Mode 3 (1+1 Oct) runs both lines on line 1's envelopes.
        return lineMode == 0 || lineMode == 3 ? a1 : (lineMode == 1 ? a2 : (a1 || a2));
    }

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
        for (auto& l : line)
        {
            if (wasIdle)
            {
                l.ph = 0.f;
                l.alt = false;
                l.dc = 0.f;
                l.ampEnv.level = 0.f;
            }
            l.shapeEnv.gateOn();
            l.ampEnv.gateOn();
            l.velGain = 1.f - l.p.ampVel * (1.f - vel);
        }
        lfoPhase = 0.f;
        lfoDelayLevel = lfoDelayInc >= 1.f ? 1.f : 0.f;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        for (auto& l : line)
        {
            l.shapeEnv.gateOff();
            l.ampEnv.gateOff();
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
        const bool on1 = lineMode != 1;
        const bool on2 = lineMode != 0;
        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick();
            Line& a = line[0];
            Line& b2 = line[1];
            const LineParams& bp = lineMode == 3 ? line[0].p : line[1].p; // 1+1: line 2 copies line 1
            const int a1 = a.p.wave1, a2 = a.p.wave2;
            const int b1 = bp.wave1, b2w = bp.wave2;
            for (int n = c0; n < c0 + kChunk; ++n)
            {
                float y1 = 0.f, y2 = 0.f;
                if (on1)
                {
                    a.ph += a.inc;
                    if (a.ph >= 1.f) { a.ph -= 1.f; a.alt = !a.alt; }
                    a.d += a.dStep;
                    a.f2 += a.f2Step;
                    a.f4 += a.f4Step;
                    a.reso += a.resoStep;
                    const int w = (a.alt && a2 >= 0) ? a2 : a1;
                    y1 = pdWave(w, a.ph, a.d, a.knee, a.reso, a.f2, a.f4);
                    a.amp += a.ampStep;
                }
                if (on2)
                {
                    float inc = b2.inc;
                    if (mod == 2) inc *= 1.f + 0.5f * randBipolar();
                    b2.ph += inc;
                    if (b2.ph >= 1.f) { b2.ph -= 1.f; b2.alt = !b2.alt; }
                    b2.d += b2.dStep;
                    b2.f2 += b2.f2Step;
                    b2.f4 += b2.f4Step;
                    b2.reso += b2.resoStep;
                    const int w = (b2.alt && b2w >= 0) ? b2w : b1;
                    y2 = pdWave(w, b2.ph, b2.d, b2.knee, b2.reso, b2.f2, b2.f4);
                    if (mod == 1) y2 *= y1;
                    b2.amp += b2.ampStep;
                }
                float sum = y1 * a.amp + y2 * b2.amp;
                // DC blocker (Pulse and Reso waves sit off centre).
                dcX += 0.0015f * (sum - dcX);
                sum -= dcX;
                if (toneOn)
                {
                    toneLp += kToneCoef * (sum - toneLp);
                    sum = toneLp * toneLo + (sum - toneLp) * toneHi;
                }
                out[n] = softClip(sum);
            }
        }
        std::copy(out.begin(), out.end(), outR.begin());
    }

    void renderPostProcessAudio(const InstrumentVoiceContext& /*ctx*/, AudioBufferStereoRef outputBuffer) final
    {
        chorusProcess(getPatch() != nullptr ? static_cast<const void*>(getPatch()) : this, chorusMode, chorusMix,
                      outputBuffer);
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  public:
    static constexpr float kToneCoef = 2.f * kPi * 700.f / kSr;

    struct LineParams
    {
        int wave1 = 0;
        int wave2 = -1;
        float shape = 0.5f, shapeEnv = 0.f, shapeKey = 0.f, shapeVel = 0.f, pitchEnvSt = 0.f;
        float ampVel = 0.3f;
    };
    struct Line
    {
        LineParams p;
        Adsr shapeEnv, ampEnv;
        float ph = 0.f, inc = 0.f;
        bool alt = false;
        float d = 0.f, dStep = 0.f;
        float f2 = 1.f, f2Step = 0.f, f4 = 1.f, f4Step = 0.f;
        float knee = 0.02f, reso = 1.f, resoStep = 0.f;
        float amp = 0.f, ampStep = 0.f;
        float velGain = 1.f;
        float dc = 0.f;
    };

    inline float randBipolar()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    void controlTick()
    {
        const float dt = kChunk * kInvSr;
        lfoPhase += lfoRateHz * dt;
        lfoPhase -= std::floor(lfoPhase);
        float lfo;
        switch (lfoWave)
        {
            case 0: lfo = lfoPhase < 0.5f ? 4.f * lfoPhase - 1.f : 3.f - 4.f * lfoPhase; break;
            case 1: lfo = 2.f * lfoPhase - 1.f; break;
            case 2: lfo = 1.f - 2.f * lfoPhase; break;
            case 3: lfo = lfoPhase < 0.5f ? 1.f : -1.f; break;
            default: lfo = sin2pi(lfoPhase); break;
        }
        lfoDelayLevel = std::min(1.f, lfoDelayLevel + lfoDelayInc * kChunk);
        lfo *= lfoDelayLevel;

        currentNote = targetNote + (currentNote - targetNote) * glideChunk;
        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float base = currentNote + transposeSt + bend + lfo * lfoPitchSt;
        const float keyAbove = std::max(0.f, currentNote - 48.f) / 48.f;
        // Line 2's pitch: its own octave and detune; "Oct" modes add one more octave.
        const float l2Extra = l2OctaveSt + l2DetuneCt * 0.01f + (lineMode >= 3 ? 12.f : 0.f);
        const bool copyLine1 = lineMode == 3;

        for (int i = 0; i < 2; ++i)
        {
            Line& l = line[i];
            const LineParams& p = (i == 1 && copyLine1) ? line[0].p : l.p;
            float se = l.shapeEnv.tickChunk();
            float ae = l.ampEnv.tickChunk();
            if (i == 1 && copyLine1)
            {
                se = line[0].shapeEnv.level;
                ae = line[0].ampEnv.level;
            }
            const float note = base + (i == 1 ? l2Extra : 0.f) + p.pitchEnvSt * se;
            const float f = sdk::kNoteA4Freq * std::exp2((note - kNoteA4) / 12.f);
            l.inc = std::min(0.45f, f * kInvSr);
            float d = p.shape + p.shapeEnv * se + p.shapeVel * (velocity - 0.5f) + lfoShape * lfo;
            d *= 1.f - p.shapeKey * keyAbove;
            d = std::clamp(d, 0.f, 1.f);
            l.dStep = (d - l.d) * (1.f / kChunk);
            // Keep the knee at least ~2.5 samples wide so the bend never makes a hard edge.
            l.knee = std::clamp(2.5f * l.inc, 0.01f, 0.25f);
            const float f2T = std::pow(2.f * l.knee, d), f4T = std::pow(std::min(1.f, 4.f * l.knee), d);
            l.f2Step = (f2T - l.f2) * (1.f / kChunk);
            l.f4Step = (f4T - l.f4) * (1.f / kChunk);
            const float resoT = 1.f + d * std::min(15.f, std::max(0.f, 0.3f / std::max(l.inc, 1e-5f) - 1.f));
            l.resoStep = (resoT - l.reso) * (1.f / kChunk);
            const float lvl = (i == 0 ? 1.f : l2Level);
            const float vg = (i == 1 && copyLine1) ? line[0].velGain : l.velGain;
            const float ampT = ae * vg * lvl * volume * 0.3f;
            l.ampStep = (ampT - l.amp) * (1.f / kChunk);
        }
    }

    // ---- parameters ----
    std::array<Line, 2> line{};
    int lineMode = 0;
    int mod = 0;
    float l2Level = 0.8f, l2DetuneCt = 0.f, l2OctaveSt = 0.f;
    float transposeSt = 0.f;
    float volume = 1.f;
    int lfoWave = 0;
    float lfoRateHz = 5.f, lfoDelayInc = 1.f, lfoPitchSt = 0.f, lfoShape = 0.f;
    float glideSec = 0.f, glideChunk = 0.f;
    float bendRange = 2.f;
    bool toneOn = false;
    float toneLo = 1.f, toneHi = 1.f;
    int chorusMode = 0;
    float chorusMix = 0.5f;

    // ---- state ----
    float velocity = 1.f;
    float lfoPhase = 0.f, lfoDelayLevel = 1.f;
    float currentNote = 60.f, targetNote = 60.f;
    float dcX = 0.f, toneLp = 0.f;
    uint32_t rng = 1;
};

using PH = sdk::ParamHelper<Pd8SynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createCentsFormatter;
using sdk::createFrequencyFormatter;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;
using V = Pd8SynthVoice;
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

template<int L>
void addLineParams(PH& h)
{
    const CC cc0 = CC(static_cast<uint8_t>(*MidiCCs::kOscParam0 + L * 4));
    h.addParam(lineParam(L, kWave1), enumParam("Wave 1", kWaveNames, 0, cc0), [](V& v, X x) { v.line[L].p.wave1 = enumIdx(x, 7); });
    h.addParam(lineParam(L, kWave2), enumParam("Wave 2", kWave2Names, 0), [](V& v, X x) { v.line[L].p.wave2 = enumIdx(x, 8) - 1; });
    h.addParam(lineParam(L, kShape), percentParam("Shape", 0.5f, 0, 1, CC(static_cast<uint8_t>(*MidiCCs::kOscParam0 + L * 4 + 1))),
               [](V& v, X x) { v.line[L].p.shape = std::clamp(*x, 0.f, 1.f); });
    h.addParam(lineParam(L, kShapeEnv), percentParam("Shape Env", 0.f, -1, 1),
               [](V& v, X x) { v.line[L].p.shapeEnv = std::clamp(*x, -1.f, 1.f); });
    h.addParam(lineParam(L, kShapeKey), percentParam("Shape Key", 0.f, 0, 1),
               [](V& v, X x) { v.line[L].p.shapeKey = std::clamp(*x, 0.f, 1.f); });
    h.addParam(lineParam(L, kShapeVel), percentParam("Shape Vel", 0.f, 0, 1),
               [](V& v, X x) { v.line[L].p.shapeVel = std::clamp(*x, 0.f, 1.f); });
    h.addParam(lineParam(L, kPitchEnv),
               { .displayName = "Pitch Env", .defaultValue = 0.f, .minValue = -24, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.line[L].p.pitchEnvSt = *x; });
    h.addParam(lineParam(L, kSAttack), timeParam("Attack", 0.f, 10), [](V& v, X x) { v.line[L].shapeEnv.setAttack(*x); });
    h.addParam(lineParam(L, kSDecay), timeParam("Decay", 0.8f, 20), [](V& v, X x) { v.line[L].shapeEnv.setDecay(*x); });
    h.addParam(lineParam(L, kSSustain), percentParam("Sustain", 0.4f, 0, 1),
               [](V& v, X x) { v.line[L].shapeEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(lineParam(L, kSRelease), timeParam("Release", 0.4f, 20), [](V& v, X x) { v.line[L].shapeEnv.setRelease(*x); });
    h.addParam(lineParam(L, kAAttack), timeParam("Attack", 0.003f, 10), [](V& v, X x) { v.line[L].ampEnv.setAttack(*x); });
    h.addParam(lineParam(L, kADecay), timeParam("Decay", 0.8f, 20), [](V& v, X x) { v.line[L].ampEnv.setDecay(*x); });
    h.addParam(lineParam(L, kASustain), percentParam("Sustain", 0.8f, 0, 1),
               [](V& v, X x) { v.line[L].ampEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(lineParam(L, kARelease), timeParam("Release", 0.35f, 20), [](V& v, X x) { v.line[L].ampEnv.setRelease(*x); });
    h.addParam(lineParam(L, kAVel), percentParam("Velocity", 0.3f, 0, 1),
               [](V& v, X x) { v.line[L].p.ampVel = std::clamp(*x, 0.f, 1.f); });
}

void Pd8SynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<PdParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<PdParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    using P = PdParamId;

    h.addParam(*P::kLineMode, enumParam("Line Mode", kLineModeNames, 0), [](V& v, X x) { v.lineMode = enumIdx(x, 4); });
    h.addParam(*P::kMod, enumParam("Mod", kModNames, 0), [](V& v, X x) { v.mod = enumIdx(x, 2); });
    h.addParam(*P::kL2Level, percentParam("Line 2 Level", 0.8f, 0, 1), [](V& v, X x) { v.l2Level = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kL2Detune,
               { .displayName = "Line 2 Detune", .defaultValue = 0.f, .minValue = -100, .maxValue = 100,
                 .valueFormatter = createCentsFormatter() },
               [](V& v, X x) { v.l2DetuneCt = *x; });
    h.addParam(*P::kL2Octave,
               { .displayName = "Line 2 Octave", .defaultValue = 0.f, .minValue = -2, .maxValue = 2,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t v)
                 { const int i = static_cast<int>(std::lround(v)); return i > 0 ? fmt::format("+{}", i) : fmt::format("{}", i); } },
               [](V& v, X x) { v.l2OctaveSt = std::round(*x) * 12.f; });
    h.addParam(*P::kTranspose,
               { .displayName = "Transpose", .defaultValue = 0.f, .minValue = -24, .maxValue = 24,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.transposeSt = std::round(*x); });
    h.addParam(*P::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](V& v, X x) { v.volume = std::max(0.f, *x); });

    addLineParams<0>(h);
    addLineParams<1>(h);

    h.addParam(*P::kLfoWave, enumParam("Wave", kLfoWaveNames, 0), [](V& v, X x) { v.lfoWave = enumIdx(x, 4); });
    h.addParam(*P::kLfoRate,
               { .displayName = "Rate", .defaultValue = 5.f, .minValue = 0.05f, .maxValue = 30,
                 .editCurve = Curve::kExponential, .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kLfo1Frequency)),
                 .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.lfoRateHz = std::max(0.01f, *x); });
    h.addParam(*P::kLfoDelay, timeParam("Delay", 0.f, 5),
               [](V& v, X x) { v.lfoDelayInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*P::kLfoPitch, percentParam("Pitch Depth", 0.f, 0, 1), [](V& v, X x) { v.lfoPitchSt = *x * *x * 12.f; });
    h.addParam(*P::kLfoShape, percentParam("Shape Depth", 0.f, 0, 1), [](V& v, X x) { v.lfoShape = std::clamp(*x, 0.f, 1.f) * 0.5f; });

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
    h.addParam(*P::kTone,
               { .displayName = "Tone", .defaultValue = 0.f, .minValue = -6, .maxValue = 6,
                 .valueFormatter = [](const Patch&, Patch::paramvalue_t x) { return fmt::format("{:+.1f} dB", x); } },
               [](V& v, X x)
               {
                   const float db = std::clamp(*x, -6.f, 6.f);
                   v.toneOn = std::fabs(db) > 0.05f;
                   v.toneHi = sdk::dbToAmplitude(db);
                   v.toneLo = sdk::dbToAmplitude(-db);
               });
    h.addParam(*P::kChorus, enumParam("Chorus", kChorusNames, 0), [](V& v, X x) { v.chorusMode = enumIdx(x, 3); });
    h.addParam(*P::kChorusMix, percentParam("Chorus Mix", 0.5f, 0, 1), [](V& v, X x) { v.chorusMix = std::clamp(*x, 0.f, 1.f); });

    auto el = [](int id) { return E{ .type = E::Type::kParam, .id = id }; };
    auto range = [&](int from, int to)
    {
        std::vector<E> v;
        for (int i = from; i <= to; ++i) v.push_back(el(i));
        return v;
    };
    metadata.layoutFlat = Patch::Metadata::EditorLayout{
        .sections = {
          { .name = "Lines", .shortName = "Lines", .elements = range(*P::kLineMode, *P::kVolume) },
          { .name = "Line 1", .shortName = "Line 1", .elements = range(lineParam(0, kWave1), lineParam(0, kPitchEnv)) },
          { .name = "Shape 1", .shortName = "Shape 1", .elements = range(lineParam(0, kSAttack), lineParam(0, kSRelease)) },
          { .name = "Amp 1", .shortName = "Amp 1", .elements = range(lineParam(0, kAAttack), lineParam(0, kAVel)) },
          { .name = "Line 2", .shortName = "Line 2", .elements = range(lineParam(1, kWave1), lineParam(1, kPitchEnv)) },
          { .name = "Shape 2", .shortName = "Shape 2", .elements = range(lineParam(1, kSAttack), lineParam(1, kSRelease)) },
          { .name = "Amp 2", .shortName = "Amp 2", .elements = range(lineParam(1, kAAttack), lineParam(1, kAVel)) },
          { .name = "LFO", .shortName = "LFO", .elements = range(*P::kLfoWave, *P::kLfoShape) },
          { .name = "Voice", .shortName = "Voice", .elements = range(*P::kPlayMode, *P::kChorusMix) },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Shape",
                       .modifiers = { { lineParam(0, kShape), 0.5f }, { lineParam(1, kShape), 0.5f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Attack",
                       .modifiers = { { lineParam(0, kAAttack), 0.4f }, { lineParam(1, kAAttack), 0.4f },
                                      { lineParam(0, kSAttack), 0.3f }, { lineParam(1, kSAttack), 0.3f } },
                       .bipolar = true };
        macros[2] = M{ .displayName = "Release",
                       .modifiers = { { lineParam(0, kARelease), 0.4f }, { lineParam(1, kARelease), 0.4f },
                                      { lineParam(0, kSRelease), 0.3f }, { lineParam(1, kSRelease), 0.3f } },
                       .bipolar = true };
        macros[3] = M{ .displayName = "Detune", .modifiers = { { *PdParamId::kL2Detune, 0.3f } }, .bipolar = true };
        macros[4] = M{ .displayName = "Vibrato", .modifiers = { { *PdParamId::kLfoPitch, 0.4f } }, .bipolar = false };
        macros[5] = M{ .displayName = "Shape Env",
                       .modifiers = { { lineParam(0, kShapeEnv), 0.5f }, { lineParam(1, kShapeEnv), 0.5f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kPd8SynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = PdParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
#define L1(f, v) EnginePresetValue{ lineParam(0, f), static_cast<float>(v) }
#define L2(f, v) EnginePresetValue{ lineParam(1, f), static_cast<float>(v) }
constexpr EnginePresetValue kSoftBrass[] = {
    L1(kWave1, 0),
    L1(kShape, 0.657),
    L1(kShapeEnv, 0.342),
    L1(kShapeVel, 0.4),
    L1(kSAttack, 0.08),
    L1(kSDecay, 0.6),
    L1(kSSustain, 0.55),
    L1(kSRelease, 0.4),
    L1(kAAttack, 0.02),
    L1(kADecay, 0.8),
    L1(kASustain, 0.8),
    L1(kARelease, 0.35),
    L2(kWave1, 0),
    L2(kShape, 0.657),
    L2(kShapeEnv, 0.342),
    L2(kShapeVel, 0.4),
    L2(kSAttack, 0.08),
    L2(kSDecay, 0.6),
    L2(kSSustain, 0.55),
    L2(kSRelease, 0.4),
    L2(kAAttack, 0.02),
    L2(kADecay, 0.8),
    L2(kASustain, 0.8),
    L2(kARelease, 0.35),
    SV(kLineMode, 2),
    SV(kL2Detune, 8),
    SV(kL2Level, 0.8),
    SV(kLfoDelay, 0.4),
    SV(kLfoPitch, 0.25),
    SV(kLfoRate, 5.5),
};
constexpr EnginePresetValue kResoBass[] = {
    L1(kWave1, 5),
    L1(kShape, 0.2),
    L1(kShapeEnv, 0.7),
    L1(kSDecay, 0.25),
    L1(kSSustain, 0),
    L1(kAAttack, 0.002),
    L1(kADecay, 0.5),
    L1(kASustain, 0.6),
    L1(kARelease, 0.12),
    SV(kLineMode, 0),
    SV(kPlayMode, 1),
    SV(kGlide, 0.03),
    SV(kVolume, 1.6),
};
constexpr EnginePresetValue kDigitalPiano[] = {
    L1(kWave1, 3),
    L1(kShape, 0.5),
    L1(kShapeEnv, 0.4),
    L1(kSDecay, 1),
    L1(kSSustain, 0),
    L1(kADecay, 2.5),
    L1(kASustain, 0),
    L1(kARelease, 0.8),
    L1(kAVel, 0.5),
    L2(kWave1, 0),
    L2(kShape, 0.488),
    L2(kShapeEnv, 0.387),
    L2(kSDecay, 0.7),
    L2(kSSustain, 0),
    L2(kADecay, 1.5),
    L2(kASustain, 0),
    L2(kARelease, 0.6),
    L2(kAVel, 0.5),
    SV(kLineMode, 2),
    SV(kL2Octave, 1),
    SV(kL2Level, 0.4),
    SV(kChorus, 1),
    SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kWireStrings[] = {
    L1(kWave1, 0),
    L1(kShape, 0.908),
    L1(kShapeEnv, 0.077),
    L1(kSAttack, 0.6),
    L1(kSDecay, 2),
    L1(kSSustain, 0.6),
    L1(kAAttack, 0.4),
    L1(kADecay, 1),
    L1(kASustain, 0.9),
    L1(kARelease, 1.2),
    L2(kWave1, 1),
    L2(kShape, 0.76),
    L2(kShapeEnv, 0.178),
    L2(kSAttack, 0.6),
    L2(kSDecay, 2),
    L2(kSSustain, 0.6),
    L2(kAAttack, 0.4),
    L2(kADecay, 1),
    L2(kASustain, 0.9),
    L2(kARelease, 1.2),
    SV(kLineMode, 2),
    SV(kL2Detune, 10),
    SV(kL2Level, 0.7),
    SV(kChorus, 2),
    SV(kChorusMix, 0.55),
};
constexpr EnginePresetValue kHollowPad[] = {
    L1(kWave1, 1),
    L1(kWave2, 3),
    L1(kShape, 0.875),
    L1(kAAttack, 0.8),
    L1(kASustain, 0.9),
    L1(kARelease, 2),
    SV(kLineMode, 3),
    SV(kL2Level, 0.5),
    SV(kL2Detune, 6),
    SV(kLfoShape, 0.4),
    SV(kLfoRate, 0.3),
    SV(kChorus, 2),
    SV(kChorusMix, 0.5),
    L2(kShape, 0.875),
};
constexpr EnginePresetValue kResoSweepLead[] = {
    L1(kWave1, 7),
    L1(kShape, 0.1),
    L1(kShapeEnv, 0.8),
    L1(kSAttack, 0.4),
    L1(kSDecay, 1),
    L1(kSSustain, 0.5),
    L1(kASustain, 0.9),
    SV(kLineMode, 0),
    SV(kPlayMode, 1),
    SV(kGlide, 0.06),
    SV(kLfoPitch, 0.3),
    SV(kLfoDelay, 0.5),
    SV(kVolume, 1.6),
};
constexpr EnginePresetValue kSawPulseKeys[] = {
    L1(kWave1, 4),
    L1(kShape, 0.6),
    L1(kShapeEnv, 0.3),
    L1(kSDecay, 0.8),
    L1(kSSustain, 0),
    L1(kADecay, 1.2),
    L1(kASustain, 0.3),
    L1(kARelease, 0.4),
    SV(kLineMode, 0),
    SV(kChorus, 1),
    SV(kChorusMix, 0.4),
    SV(kVolume, 1.6),
};
constexpr EnginePresetValue kRingBell[] = {
    L1(kWave1, 3),
    L1(kShape, 0.3),
    L1(kShapeEnv, 0.3),
    L1(kSDecay, 1.5),
    L1(kSSustain, 0),
    L1(kADecay, 2.5),
    L1(kASustain, 0),
    L1(kARelease, 1.5),
    L2(kWave1, 2),
    L2(kShape, 0.64),
    L2(kADecay, 2),
    L2(kASustain, 0),
    L2(kARelease, 1.2),
    SV(kLineMode, 2),
    SV(kMod, 1),
    SV(kL2Octave, 1),
    SV(kL2Detune, 50),
    SV(kL2Level, 0.7),
};
constexpr EnginePresetValue kBreathFlute[] = {
    L1(kWave1, 0),
    L1(kShape, 0.41),
    L1(kAAttack, 0.08),
    L1(kASustain, 0.9),
    L1(kARelease, 0.3),
    L2(kWave1, 6),
    L2(kShape, 0.3),
    L2(kAAttack, 0.05),
    L2(kADecay, 0.3),
    L2(kASustain, 0.5),
    L2(kARelease, 0.3),
    SV(kLineMode, 2),
    SV(kMod, 2),
    SV(kL2Level, 0.25),
    SV(kLfoDelay, 0.5),
    SV(kLfoPitch, 0.2),
    SV(kVolume, 1.6),
};
constexpr EnginePresetValue kPulseClav[] = {
    L1(kWave1, 2),
    L1(kShape, 0.91),
    L1(kShapeEnv, 0.09),
    L1(kShapeVel, 0.5),
    L1(kSDecay, 0.2),
    L1(kSSustain, 0),
    L1(kADecay, 0.6),
    L1(kASustain, 0),
    L1(kARelease, 0.1),
    L1(kAVel, 0.6),
    SV(kLineMode, 0),
    SV(kVolume, 1.6),
    L2(kShape, 0.75),
};
constexpr EnginePresetValue kOctaveOrgan[] = {
    L1(kWave1, 1),
    L1(kShape, 0.684),
    L1(kAAttack, 0.005),
    L1(kADecay, 0.1),
    L1(kASustain, 1),
    L1(kARelease, 0.08),
    SV(kLineMode, 3),
    SV(kL2Level, 0.7),
    SV(kChorus, 3),
    SV(kChorusMix, 0.4),
    L2(kShape, 0.938),
};
constexpr EnginePresetValue kResoLead[] = {
    L1(kWave1, 5),
    L1(kShape, 0.5),
    L1(kASustain, 0.9),
    SV(kLineMode, 0),
    SV(kLfoShape, 0.6),
    SV(kLfoRate, 0.4),
    SV(kPlayMode, 1),
    SV(kGlide, 0.04),
    SV(kVolume, 1.6),
};
// ---- second batch ----
constexpr EnginePresetValue kResoPluck[] = {
    L1(kWave1, 5), L1(kShape, 0.2), L1(kShapeEnv, 0.7), L1(kSDecay, 0.25), L1(kSSustain, 0), L1(kADecay, 0.5),
    L1(kASustain, 0), L1(kARelease, 0.3),
};
constexpr EnginePresetValue kPdStrings[] = {
    L1(kWave1, 0), L2(kWave1, 0), L1(kShape, 0.821), L2(kShape, 0.821), L1(kSAttack, 0.5), L2(kSAttack, 0.5),
    L1(kSDecay, 2), L2(kSDecay, 2), L1(kSSustain, 0.6), L2(kSSustain, 0.6), L1(kAAttack, 0.5),
    L2(kAAttack, 0.5), L1(kASustain, 1), L2(kASustain, 1), L1(kARelease, 1.5), L2(kARelease, 1.5),
    SV(kLineMode, 2), SV(kL2Detune, 12), SV(kChorus, 2), SV(kChorusMix, 0.6), SV(kVolume, 0.8),
};
constexpr EnginePresetValue kBrightPiano[] = {
    L1(kWave1, 0), L1(kWave2, 4), L1(kShape, 0.657), L1(kShapeEnv, 0.342), L1(kShapeVel, 0.5), L1(kSDecay, 0.8),
    L1(kSSustain, 0.1), L1(kADecay, 2.5), L1(kASustain, 0), L1(kARelease, 0.5), L1(kAVel, 0.6), SV(kChorus, 1),
    SV(kChorusMix, 0.3),
    L2(kShape, 0.875),
};
constexpr EnginePresetValue kSquareBass[] = {
    L1(kWave1, 1), L1(kShape, 0.893), L1(kShapeEnv, 0.107), L1(kSDecay, 0.3), L1(kSSustain, 0.2), L1(kASustain, 1),
    L1(kARelease, 0.1), SV(kTranspose, -12), SV(kPlayMode, 1), SV(kGlide, 0.03),
    L2(kShape, 0.999),
};
constexpr EnginePresetValue kResoBass2[] = {
    L1(kWave1, 6), L1(kShape, 0.15), L1(kShapeEnv, 0.75), L1(kSDecay, 0.2), L1(kSSustain, 0.1),
    L1(kASustain, 1), L1(kARelease, 0.08), SV(kTranspose, -12), SV(kPlayMode, 1), SV(kGlide, 0.04),
};
constexpr EnginePresetValue kTrapSweep[] = {
    L1(kWave1, 7), L1(kShape, 0.1), L1(kShapeEnv, 0.8), L1(kSAttack, 1.5), L1(kSDecay, 3), L1(kSSustain, 0.5),
    L1(kAAttack, 0.3), L1(kASustain, 1), L1(kARelease, 1.5), SV(kChorus, 2), SV(kChorusMix, 0.5),
};
constexpr EnginePresetValue kDoubleSineBell[] = {
    L1(kWave1, 3), L1(kShape, 0.6), L1(kShapeEnv, -0.4), L1(kSDecay, 1.5), L1(kSSustain, 0), L1(kADecay, 2.5),
    L1(kASustain, 0), L1(kARelease, 1.5), L2(kWave1, 3), L2(kShape, 0.8), L2(kADecay, 1), L2(kASustain, 0),
    L2(kARelease, 1), SV(kLineMode, 4), SV(kL2Level, 0.5), SV(kL2Detune, 7), SV(kChorus, 1),
    SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kRingClang[] = {
    L1(kWave1, 3), L2(kWave1, 3), L1(kShape, 0.5), L2(kShape, 0.5), L1(kADecay, 1.5), L2(kADecay, 1.5),
    L1(kASustain, 0), L2(kASustain, 0), L1(kARelease, 1), L2(kARelease, 1), SV(kLineMode, 2), SV(kMod, 1),
    SV(kL2Octave, 1), SV(kL2Detune, 35), SV(kL2Level, 0.7),
};
constexpr EnginePresetValue kNoiseBreath[] = {
    L1(kWave1, 0), L1(kShape, 0.232), L1(kAAttack, 0.15), L1(kASustain, 0.9), L1(kARelease, 0.4), L2(kWave1, 0),
    L2(kShape, 0.59), L2(kAAttack, 0.2), L2(kASustain, 0.8), L2(kARelease, 0.4), SV(kLineMode, 2), SV(kMod, 2),
    SV(kL2Level, 0.4), SV(kLfoPitch, 0.08), SV(kLfoDelay, 0.5), SV(kLfoRate, 5),
};
constexpr EnginePresetValue kPulseOrgan[] = {
    L1(kWave1, 2), L1(kShape, 0.646), L1(kAAttack, 0.005), L1(kASustain, 1), L1(kARelease, 0.08), L2(kWave1, 1),
    L2(kShape, 0.414), L2(kAAttack, 0.005), L2(kASustain, 1), L2(kARelease, 0.08), SV(kLineMode, 3),
    SV(kL2Level, 0.6), SV(kChorus, 3), SV(kChorusMix, 0.4), SV(kVolume, 0.8),
};
constexpr EnginePresetValue kSyncishLead[] = {
    L1(kWave1, 5), L1(kShape, 0.5), L1(kShapeEnv, 0.5), L1(kSAttack, 0.2), L1(kSDecay, 1), L1(kSSustain, 0.3),
    L1(kASustain, 0.9), L1(kARelease, 0.25), SV(kPlayMode, 1), SV(kGlide, 0.05), SV(kLfoPitch, 0.08),
    SV(kLfoDelay, 0.4),
};
constexpr EnginePresetValue kSawPulsePad[] = {
    L1(kWave1, 4), L2(kWave1, 4), L1(kShape, 0.4), L2(kShape, 0.4), L1(kSAttack, 1), L2(kSAttack, 1),
    L1(kSDecay, 2), L2(kSDecay, 2), L1(kSSustain, 0.5), L2(kSSustain, 0.5), L1(kAAttack, 0.8),
    L2(kAAttack, 0.8), L1(kASustain, 1), L2(kASustain, 1), L1(kARelease, 2), L2(kARelease, 2), SV(kLineMode, 2),
    SV(kL2Detune, 10), SV(kLfoShape, 0.3), SV(kLfoRate, 0.3), SV(kChorus, 2), SV(kChorusMix, 0.6),
    SV(kVolume, 0.8),
};
constexpr EnginePresetValue kClavFunk[] = {
    L1(kWave1, 2), L1(kShape, 0.84), L1(kShapeEnv, 0.16), L1(kShapeVel, 0.6), L1(kSDecay, 0.2), L1(kSSustain, 0),
    L1(kADecay, 0.6), L1(kASustain, 0.2), L1(kARelease, 0.1), L1(kAVel, 0.6), SV(kTone, 2),
    L2(kShape, 0.75),
};
constexpr EnginePresetValue kWahLead[] = {
    L1(kWave1, 5), L1(kShape, 0.3), SV(kLfoShape, 0.8), SV(kLfoRate, 3), SV(kLfoWave, 4), L1(kASustain, 1),
    L1(kARelease, 0.2), SV(kPlayMode, 1), SV(kGlide, 0.04),
};
constexpr EnginePresetValue kSoftPad[] = {
    L1(kWave1, 0), L2(kWave1, 0), L1(kShape, 0.478), L2(kShape, 0.478), L1(kAAttack, 1.2), L2(kAAttack, 1.2),
    L1(kASustain, 1), L2(kASustain, 1), L1(kARelease, 2.5), L2(kARelease, 2.5), SV(kLineMode, 2),
    SV(kL2Detune, -9), SV(kChorus, 2), SV(kChorusMix, 0.7), SV(kTone, -1),
};
constexpr EnginePresetValue kHarpPluck[] = {
    L1(kWave1, 3), L1(kShape, 0.4), L1(kShapeEnv, 0.4), L1(kSDecay, 0.3), L1(kSSustain, 0), L1(kADecay, 1.8),
    L1(kASustain, 0), L1(kARelease, 0.8), L1(kAVel, 0.5), SV(kChorus, 1), SV(kChorusMix, 0.3),
};
constexpr EnginePresetValue kHardSawLead[] = {
    L1(kWave1, 0), L1(kShape, 0.968), L1(kASustain, 1), L1(kARelease, 0.2), L2(kWave1, 0), L2(kShape, 0.968),
    L2(kASustain, 1), L2(kARelease, 0.2), SV(kLineMode, 2), SV(kL2Detune, 15), SV(kPlayMode, 1),
    SV(kGlide, 0.05), SV(kVolume, 0.8),
};
constexpr EnginePresetValue kResoChoir[] = {
    L1(kWave1, 6), L2(kWave1, 6), L1(kShape, 0.35), L2(kShape, 0.35), L1(kSAttack, 0.6), L2(kSAttack, 0.6),
    L1(kSSustain, 0.6), L2(kSSustain, 0.6), L1(kAAttack, 0.7), L2(kAAttack, 0.7), L1(kASustain, 1),
    L2(kASustain, 1), L1(kARelease, 2), L2(kARelease, 2), SV(kLineMode, 2), SV(kL2Detune, 8),
    SV(kLfoPitch, 0.05), SV(kLfoRate, 4.5), SV(kChorus, 2), SV(kChorusMix, 0.6), SV(kVolume, 0.8),
};
constexpr EnginePresetValue kSubSquare[] = {
    L1(kWave1, 1), L1(kShape, 0.0), L1(kASustain, 1), L1(kARelease, 0.1), SV(kTranspose, -24), SV(kPlayMode, 1),
    SV(kTone, -2), SV(kVolume, 1.2),
};
constexpr EnginePresetValue kPluckArp[] = {
    L1(kWave1, 4), L1(kShape, 0.3), L1(kShapeEnv, 0.6), L1(kSDecay, 0.15), L1(kSSustain, 0), L1(kADecay, 0.35),
    L1(kASustain, 0), L1(kARelease, 0.2), SV(kChorus, 1), SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kGlassOrgan[] = {
    L1(kWave1, 3), L1(kShape, 0.3), L1(kASustain, 1), L1(kARelease, 0.15), L2(kWave1, 3), L2(kShape, 0.6),
    L2(kASustain, 1), L2(kARelease, 0.15), SV(kLineMode, 4), SV(kL2Level, 0.5), SV(kChorus, 3),
    SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kBrassStab[] = {
    L1(kWave1, 0), L2(kWave1, 0), L1(kShape, 0.738), L2(kShape, 0.738), L1(kShapeEnv, 0.262), L2(kShapeEnv, 0.262),
    L1(kSAttack, 0.03), L2(kSAttack, 0.03), L1(kSDecay, 0.3), L2(kSDecay, 0.3), L1(kSSustain, 0.3),
    L2(kSSustain, 0.3), L1(kASustain, 0.8), L2(kASustain, 0.8), L1(kARelease, 0.2), L2(kARelease, 0.2),
    SV(kLineMode, 2), SV(kL2Detune, -10), SV(kVolume, 0.85),
};
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kPd8Presets[] = {
    PRESET("Soft Brass", kSoftBrass),
    PRESET("Reso Bass", kResoBass),
    PRESET("Digital Piano", kDigitalPiano),
    PRESET("Wire Strings", kWireStrings),
    PRESET("Hollow Pad", kHollowPad),
    PRESET("Reso Sweep Lead", kResoSweepLead),
    PRESET("Saw Pulse Keys", kSawPulseKeys),
    PRESET("Ring Bell", kRingBell),
    PRESET("Breath Flute", kBreathFlute),
    PRESET("Pulse Clav", kPulseClav),
    PRESET("Octave Organ", kOctaveOrgan),
    PRESET("Reso Lead", kResoLead),
    PRESET("Reso Pluck", kResoPluck),
    PRESET("PD Strings", kPdStrings),
    PRESET("Bright Piano", kBrightPiano),
    PRESET("Square Bass", kSquareBass),
    PRESET("Reso Bass 2", kResoBass2),
    PRESET("Trap Sweep", kTrapSweep),
    PRESET("Double Sine Bell", kDoubleSineBell),
    PRESET("Ring Clang", kRingClang),
    PRESET("Noise Breath", kNoiseBreath),
    PRESET("Pulse Organ", kPulseOrgan),
    PRESET("Sync-ish Lead", kSyncishLead),
    PRESET("Saw Pulse Pad", kSawPulsePad),
    PRESET("Clav Funk", kClavFunk),
    PRESET("Wah Lead", kWahLead),
    PRESET("Soft Pad", kSoftPad),
    PRESET("Harp Pluck", kHarpPluck),
    PRESET("Hard Saw Lead", kHardSawLead),
    PRESET("Reso Choir", kResoChoir),
    PRESET("Sub Square", kSubSquare),
    PRESET("Pluck Arp", kPluckArp),
    PRESET("Glass Organ", kGlassOrgan),
    PRESET("Brass Stab", kBrassStab),
};
#undef PRESET
#undef SV
#undef L1
#undef L2
} // namespace

std::span<const EnginePreset> pd8Presets()
{
    return kPd8Presets;
}

std::unique_ptr<InstrumentType> createPd8Synth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "PD8",
                      .createMetadata = &Pd8SynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<Pd8SynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
