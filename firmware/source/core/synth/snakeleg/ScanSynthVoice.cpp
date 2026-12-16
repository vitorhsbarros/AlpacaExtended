// Snake Leg: SCAN, a wavetable scanning synth engine.
//
// Original design in the style of the early-80s wavetable synths: two oscillators that read
// single-cycle waves from a table of 64 positions (16 key waves, positions in between are
// interpolated), a wave envelope that sweeps the position, Smooth or Step scanning, 12/8-bit
// grit, a multi-mode filter, ADSR filter and amp envelopes, an LFO, unison and the shared
// built-in chorus. The tables are our own (ScanTables.h, made by
// tests/synthEngines/make_scan_tables.py); no data from any original instrument is used.
//
// Cost notes: each table holds 6 band-limited levels, picked per oscillator at control rate
// from the note frequency, so there is no per-sample anti-aliasing work. Modulation runs every
// kChunk samples; idle voices return at once.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "ScanSynthVoice.h"
#include "EngineChorus.h"
#include "EngineDsp.h"
#include "ScanTables.h"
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

enum class ScParamId : int
{
    kO1Table = 0, kO1Wave, kO1WaveEnv, kO1WaveLfo, kO1WaveVel, kO1Octave, kO1Semi, kO1Fine,
    kO2Table, kO2Wave, kO2WaveEnv, kO2WaveLfo, kO2WaveVel, kO2Octave, kO2Semi, kO2Fine,
    kWEnvAttack, kWEnvDecay, kWEnvSustain, kWEnvRelease, kWEnvKey,
    kMixOsc1, kMixOsc2, kMixNoise, kMixSub, kWaveStep, kBits, kVolume,
    kFltType, kCutoff, kReso, kFltEnv, kFltKey, kFltVel, kFltLfo,
    kFEnvAttack, kFEnvDecay, kFEnvSustain, kFEnvRelease,
    kAEnvAttack, kAEnvDecay, kAEnvSustain, kAEnvRelease, kAEnvVel,
    kLfoWave, kLfoRate, kLfoSync, kLfoDelay, kLfoPitch,
    kPlayMode, kUnison, kUniDetune, kGlide, kBendRange, kChorus, kChorusMix,
};
constexpr int kOscParams = 8; // params per oscillator, Osc 2 = Osc 1 + 8
enum OscField : int { kTable = 0, kWave, kWaveEnv, kWaveLfo, kWaveVel, kOctave, kSemi, kFine };
constexpr int oscParam(int osc, int field) { return osc * kOscParams + field; }

constexpr int kChunk = 16;
constexpr int kMaxStacks = 4;
constexpr float kPositions = 63.f; // wave positions 0..63

constexpr std::array<const char*, 2> kStepNames = { "Smooth", "Step" };
constexpr std::array<const char*, 3> kBitsNames = { "Clean", "12-bit", "8-bit" };
constexpr std::array<const char*, 4> kFilterNames = { "LP24", "LP12", "BP12", "HP12" };
constexpr std::array<const char*, 5> kLfoWaveNames = { "Tri", "Saw", "Square", "Sine", "S&H" };
constexpr std::array<const char*, 8> kLfoSyncNames = { "Off", "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "4 bars" };
constexpr std::array<float, 8> kLfoSyncBeats = { 0.f, 0.25f, 0.5f, 1.f, 2.f, 4.f, 8.f, 16.f };
constexpr std::array<const char*, 2> kPlayModeNames = { "Retrig", "Legato" };
constexpr std::array<const char*, 4> kUnisonNames = { "Off", "2", "3", "4" };
constexpr float kUniOffsets[4][4] = {
    { 0.f, 0.f, 0.f, 0.f }, { -0.5f, 0.5f, 0.f, 0.f }, { -1.f, 0.f, 1.f, 0.f }, { -1.f, -0.33f, 0.33f, 1.f } };
constexpr float kUniPans[4][4] = {
    { 0.f, 0.f, 0.f, 0.f }, { -0.8f, 0.8f, 0.f, 0.f }, { -0.9f, 0.f, 0.9f, 0.f }, { -0.9f, 0.3f, -0.3f, 0.9f } };
constexpr float kStackNorm[4] = { 1.0f, 0.75f, 0.62f, 0.54f };

inline int enumIdx(Patch::optional_paramvalue_t v, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*v)), 0, maxIdx);
}

class ScanSynthVoice : public sdk::CustomSynthVoice<ScanSynthVoice, ScParamId>
{
  public:
    explicit ScanSynthVoice(int voiceIdx)
    {
        rng = 0x7F4A7C15u * static_cast<uint32_t>(voiceIdx + 1);
        ampEnv.setAttack(0.003f); ampEnv.setDecay(0.5f); ampEnv.setRelease(0.4f); ampEnv.sustain = 0.8f;
        fltEnv.setAttack(0.003f); fltEnv.setDecay(0.6f); fltEnv.setRelease(0.5f); fltEnv.sustain = 0.3f;
        wavEnv.setAttack(0.f); wavEnv.setDecay(1.f); wavEnv.setRelease(0.5f); wavEnv.sustain = 0.f;
        for (int s = 0; s < kMaxStacks; ++s)
        {
            stack[s].ph[0] = 0.13f * static_cast<float>(s);
            stack[s].ph[1] = 0.37f * static_cast<float>(s);
        }
    }

    bool isActive() final { return ampEnv.stage != Adsr::Stage::kIdle; }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/, note_t note, float vel, bool isLegatoStep) final
    {
        targetNote = static_cast<float>(note);
        const bool wasIdle = ampEnv.stage == Adsr::Stage::kIdle;
        if (wasIdle || glideSec <= 0.001f)
        {
            currentNote = targetNote;
        }
        if (isLegatoStep && !wasIdle && ampEnv.stage != Adsr::Stage::kRelease)
        {
            return;
        }
        velocity = vel;
        if (wasIdle)
        {
            for (auto& f : filters) f.reset();
            toneSub = 1.f;
            for (auto& o : osc) o.first = true;
        }
        ampEnv.gateOn();
        fltEnv.gateOn();
        wavEnv.gateOn();
        lfoPhase = 0.f;
        lfoDelayLevel = lfoDelayInc >= 1.f ? 1.f : 0.f;
        velGain = 1.f - ampVel * (1.f - velocity);
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        ampEnv.gateOff();
        fltEnv.gateOff();
        wavEnv.gateOff();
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
        const float lfoHz = lfoSyncIdx > 0 && ctx.tempo > 1.f ? ctx.tempo / 60.f / kLfoSyncBeats[lfoSyncIdx] : lfoRateHz;
        const int stacks = unisonStacks;
        const bool stereo = stacks > 1;
        const float norm = kStackNorm[stacks - 1];
        const float q = bits == 1 ? 2048.f : 128.f;
        const float invQ = 1.f / q;
        const bool drop = bits == 2;

        for (int c0 = 0; c0 < kAudioBufferSize; c0 += kChunk)
        {
            controlTick(lfoHz);
            const float g = filterG, k = filterK;
            const float a1 = 1.f / (1.f + g * (g + k));
            const float k2 = 1.4142f;
            const float a2 = 1.f / (1.f + g * (g + k2));
            const float m1 = mix1, m2 = mix2, mn = mixNoise, ms = mixSub;
            const bool use2 = m2 > 0.f;
            // Wave crossfade ramps across the chunk when the key pair is unchanged.
            float xf[2], xfStep[2];
            for (int o = 0; o < 2; ++o)
            {
                OscState& os = osc[o];
                xf[o] = os.samePair ? os.xPrev : os.x;
                xfStep[o] = (os.x - xf[o]) * (1.f / kChunk);
            }
            const int16_t* wa1 = osc[0].wa; const int16_t* wb1 = osc[0].wb;
            const int16_t* wa2 = osc[1].wa; const int16_t* wb2 = osc[1].wb;
            for (int n = c0; n < c0 + kChunk; ++n)
            {
                xf[0] += xfStep[0];
                xf[1] += xfStep[1];
                float sumL = 0.f, sumR = 0.f;
                for (int s = 0; s < stacks; ++s)
                {
                    Stack& st = stack[s];
                    st.ph[0] += st.inc[0];
                    if (st.ph[0] >= 1.f)
                    {
                        st.ph[0] -= 1.f;
                        if (s == 0) toneSub = -toneSub;
                    }
                    // 12/8-bit: each oscillator's wave is quantized on its own, before the mix,
                    // as when the classic wavetable synths stored and played their waves at that
                    // resolution: the grit is harmonic (it follows the wave), not noise.
                    float w = readWave(wa1, wb1, xf[0], st.ph[0], drop);
                    if (bits > 0)
                    {
                        w = std::round(w * q) * invQ;
                    }
                    float v = m1 * w;
                    if (use2)
                    {
                        st.ph[1] += st.inc[1];
                        st.ph[1] -= static_cast<float>(st.ph[1] >= 1.f);
                        float w2 = readWave(wa2, wb2, xf[1], st.ph[1], drop);
                        if (bits > 0)
                        {
                            w2 = std::round(w2 * q) * invQ;
                        }
                        v += m2 * w2;
                    }
                    if (s == 0)
                    {
                        if (ms > 0.f) v += ms * toneSub;
                        if (mn > 0.f) v += mn * randBipolar();
                    }
                    if (stereo)
                    {
                        const float p = kUniPans[stacks - 1][s];
                        sumL += v * (1.f - p);
                        sumR += v * (1.f + p);
                    }
                    else
                    {
                        sumL += v;
                    }
                }
                sumL *= norm;
                float yL = filterTick(0, sumL, g, k, a1, k2, a2);
                float yR = yL;
                if (stereo)
                {
                    sumR *= norm;
                    yR = filterTick(1, sumR, g, k, a1, k2, a2);
                }
                const float env = ampEnv.tick();
                ampNow += ampStep;
                const float gain = env * ampNow;
                outL[n] = softClip(yL * gain);
                outR[n] = softClip(yR * gain);
            }
            for (auto& o : osc) o.xPrev = o.x;
            if (ampEnv.stage == Adsr::Stage::kIdle)
            {
                std::fill(outL.begin() + c0 + kChunk, outL.end(), 0.0f);
                std::fill(outR.begin() + c0 + kChunk, outR.end(), 0.0f);
                break;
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
    struct OscParams
    {
        int table = 0;
        float wave = 0.f;     // 0..63
        float waveEnv = 0.f;  // -1..1
        float waveLfo = 0.f;  // -1..1
        float waveVel = 0.f;  // 0..1
        float pitchSt = 0.f;  // octave*12 + semitone
        float fineCt = 0.f;
    };
    struct OscState
    {
        const int16_t* wa = scan::kWaves[0][0][0];
        const int16_t* wb = scan::kWaves[0][0][0];
        float x = 0.f, xPrev = 0.f;
        int keyA = -1, level = -1;
        bool samePair = false;
        bool first = true;
    };
    struct Stack
    {
        float ph[2] = { 0.f, 0.f };
        float inc[2] = { 0.f, 0.f };
    };

    // drop = read the nearest-lower table sample with no interpolation (8-bit mode). Measured
    // against PPG Wave recordings: their floor between harmonics rises ~7 dB per octave of
    // pitch (non-interpolated playback); interpolated reads stay flat and ~10 dB too clean.
    static inline float readWave(const int16_t* wa, const int16_t* wb, float x, float ph, bool drop)
    {
        const float fp = ph * static_cast<float>(scan::kLen);
        const int i0 = static_cast<int>(fp);
        const float fr = drop ? 0.f : fp - static_cast<float>(i0);
        const int i1 = (i0 + 1) & (scan::kLen - 1);
        const float a = static_cast<float>(wa[i0]) + fr * static_cast<float>(wa[i1] - wa[i0]);
        const float b = static_cast<float>(wb[i0]) + fr * static_cast<float>(wb[i1] - wb[i0]);
        return (a + x * (b - a)) * (1.f / 32768.f);
    }

    inline float filterTick(int ch, float x, float g, float k, float a1, float k2, float a2)
    {
        float bp, hp;
        switch (filterType)
        {
            case 0:
            {
                float b2, h2;
                const float y1 = filters[2 + ch].tick(x, g, k2, a2, b2, h2);
                return filters[ch].tick(softClip(y1), g, k, a1, bp, hp);
            }
            case 1: return filters[ch].tick(x, g, k, a1, bp, hp);
            case 2: filters[ch].tick(x, g, k, a1, bp, hp); return bp * k;
            default: filters[ch].tick(x, g, k, a1, bp, hp); return hp;
        }
    }

    inline float randBipolar()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    void updateOscWave(int o, float pos, float freq)
    {
        OscState& os = osc[o];
        pos = std::clamp(pos, 0.f, kPositions);
        if (waveStep)
        {
            pos = std::round(pos);
        }
        const float kf = pos * (static_cast<float>(scan::kKeys - 1) / kPositions);
        int ka = std::min(static_cast<int>(kf), scan::kKeys - 2);
        const float x = kf - static_cast<float>(ka);
        // Band-limited level: the highest harmonic stays below about 30 kHz (anything folded
        // back lands above about 14 kHz).
        int level = 0;
        while (level < scan::kLevels - 1 && static_cast<float>(scan::kLevelCap[level]) * freq > 30000.f)
        {
            ++level;
        }
        const int t = oscP[o].table;
        os.samePair = !os.first && ka == os.keyA && level == os.level;
        os.first = false;
        os.keyA = ka;
        os.level = level;
        os.wa = scan::kWaves[t][level][ka];
        os.wb = scan::kWaves[t][level][ka + 1];
        os.x = x;
    }

    void controlTick(float lfoHz)
    {
        const float dt = kChunk * kInvSr;
        const float prev = lfoPhase;
        lfoPhase += lfoHz * dt;
        lfoPhase -= std::floor(lfoPhase);
        float lfo;
        switch (lfoWave)
        {
            case 0: lfo = lfoPhase < 0.5f ? 4.f * lfoPhase - 1.f : 3.f - 4.f * lfoPhase; break;
            case 1: lfo = 1.f - 2.f * lfoPhase; break;
            case 2: lfo = lfoPhase < 0.5f ? 1.f : -1.f; break;
            case 3: lfo = sin2pi(lfoPhase); break;
            default:
                if (lfoPhase < prev) lfoHold = randBipolar();
                lfo = lfoHold;
                break;
        }
        lfoDelayLevel = std::min(1.f, lfoDelayLevel + lfoDelayInc * kChunk);
        lfo *= lfoDelayLevel;

        currentNote = targetNote + (currentNote - targetNote) * glideChunk;
        const float bend = pitchBendSemitones * (bendRange / kPitchBendRangeSemitones);
        const float note = currentNote + bend + lfo * lfoPitchSt;

        const float we = wavEnv.tickChunk();
        const float keyOct = (currentNote - 60.f) / 12.f;
        const int stacks = unisonStacks;
        for (int o = 0; o < 2; ++o)
        {
            const OscParams& p = oscP[o];
            const float f = sdk::kNoteA4Freq * std::exp2((note + p.pitchSt + p.fineCt * 0.01f - kNoteA4) / 12.f);
            const float pos = p.wave + p.waveEnv * kPositions * we + p.waveLfo * 32.f * lfo +
                              p.waveVel * 32.f * velocity + waveKey * 8.f * keyOct;
            updateOscWave(o, pos, f);
            for (int s = 0; s < stacks; ++s)
            {
                const float m = stacks > 1 ? std::exp2(kUniOffsets[stacks - 1][s] * uniDetuneSt / 12.f) : 1.f;
                stack[s].inc[o] = std::min(0.45f, f * m * kInvSr);
            }
        }

        const float fe = fltEnv.tickN(kChunk);
        const float oct = fltEnvAmt * 7.f * fe + fltLfo * 3.f * lfo + fltKey * keyOct +
                          fltVel * 4.f * (velocity - 0.7f);
        const float fc = std::clamp(cutoffHz * std::exp2(oct), 20.f, 19000.f);
        filterG = std::tan(kPi * std::min(fc * kInvSr, 0.45f));
        filterK = 2.0f - 1.97f * resonance;

        const float target = volume * velGain * 0.5f;
        ampStep = (target - ampNow) * (1.f / kChunk);
    }

    // ---- parameters ----
    std::array<OscParams, 2> oscP{};
    float oct[2] = { 0.f, 0.f }, semi[2] = { 0.f, 0.f };
    float waveKey = 0.f;
    float mix1 = 1.f, mix2 = 0.f, mixNoise = 0.f, mixSub = 0.f;
    bool waveStep = false;
    int bits = 0;
    float volume = 1.f;
    int filterType = 0;
    float cutoffHz = 8000.f, resonance = 0.1f, fltEnvAmt = 0.2f, fltKey = 0.5f, fltVel = 0.f, fltLfo = 0.f;
    float ampVel = 0.3f;
    int lfoWave = 0;
    float lfoRateHz = 5.f;
    int lfoSyncIdx = 0;
    float lfoDelayInc = 1.f;
    float lfoPitchSt = 0.f;
    int unisonStacks = 1;
    float uniDetuneSt = 0.1f;
    float glideSec = 0.f, glideChunk = 0.f;
    float bendRange = 2.f;
    int chorusMode = 0;
    float chorusMix = 0.5f;

    // ---- state ----
    Adsr ampEnv, fltEnv, wavEnv;
    std::array<OscState, 2> osc{};
    std::array<Stack, kMaxStacks> stack{};
    std::array<Svf, 4> filters{};
    float filterG = 0.5f, filterK = 1.4f;
    float toneSub = 1.f;
    float velocity = 1.f, velGain = 1.f;
    float lfoPhase = 0.f, lfoHold = 0.f, lfoDelayLevel = 1.f;
    float currentNote = 60.f, targetNote = 60.f;
    float ampNow = 0.f, ampStep = 0.f;
    uint32_t rng = 1;
};

using PH = sdk::ParamHelper<ScanSynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::createFrequencyFormatter;
using sdk::createCentsFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;
using V = ScanSynthVoice;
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

auto intFormatter(bool sign)
{
    return [sign](const Patch&, Patch::paramvalue_t v)
    {
        const int i = static_cast<int>(std::lround(v));
        return sign && i > 0 ? fmt::format("+{}", i) : fmt::format("{}", i);
    };
}

template<int O>
void addOscParams(PH& h)
{
    static const auto tableNames = []
    {
        std::array<const char*, scan::kTables> a{};
        for (int i = 0; i < scan::kTables; ++i) a[i] = scan::kTableNames[i];
        return a;
    }();
    h.addParam(oscParam(O, kTable), enumParam("Table", tableNames, 0, CC(static_cast<uint8_t>(*MidiCCs::kOscParam0 + O * 4))),
               [](V& v, X x) { v.oscP[O].table = enumIdx(x, scan::kTables - 1); });
    h.addParam(oscParam(O, kWave),
               { .displayName = "Wave", .defaultValue = 0.f, .minValue = 0, .maxValue = 63,
                 .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kOscParam0 + O * 4 + 1)), .valueFormatter = intFormatter(false) },
               [](V& v, X x) { v.oscP[O].wave = std::clamp(*x, 0.f, kPositions); });
    h.addParam(oscParam(O, kWaveEnv), percentParam("Wave Env", 0.f, -1, 1),
               [](V& v, X x) { v.oscP[O].waveEnv = std::clamp(*x, -1.f, 1.f); });
    h.addParam(oscParam(O, kWaveLfo), percentParam("Wave LFO", 0.f, -1, 1),
               [](V& v, X x) { v.oscP[O].waveLfo = std::clamp(*x, -1.f, 1.f); });
    h.addParam(oscParam(O, kWaveVel), percentParam("Wave Vel", 0.f, -1, 1),
               [](V& v, X x) { v.oscP[O].waveVel = std::clamp(*x, -1.f, 1.f); });
    h.addParam(oscParam(O, kOctave),
               { .displayName = "Octave", .defaultValue = 0.f, .minValue = -3, .maxValue = 3, .valueFormatter = intFormatter(true) },
               [](V& v, X x) { v.oct[O] = std::round(*x); v.oscP[O].pitchSt = v.oct[O] * 12.f + v.semi[O]; });
    h.addParam(oscParam(O, kSemi),
               { .displayName = "Semitone", .defaultValue = 0.f, .minValue = -12, .maxValue = 12,
                 .valueFormatter = createSemitoneFormatter() },
               [](V& v, X x) { v.semi[O] = std::round(*x); v.oscP[O].pitchSt = v.oct[O] * 12.f + v.semi[O]; });
    h.addParam(oscParam(O, kFine),
               { .displayName = "Fine", .defaultValue = 0.f, .minValue = -100, .maxValue = 100,
                 .valueFormatter = createCentsFormatter() },
               [](V& v, X x) { v.oscP[O].fineCt = *x; });
}

void ScanSynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<ScParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<ScParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    using P = ScParamId;

    addOscParams<0>(h);
    addOscParams<1>(h);

    // ---- Wave envelope ----
    h.addParam(*P::kWEnvAttack, timeParam("Attack", 0.f, 10), [](V& v, X x) { v.wavEnv.setAttack(*x); });
    h.addParam(*P::kWEnvDecay, timeParam("Decay", 1.f, 20), [](V& v, X x) { v.wavEnv.setDecay(*x); });
    h.addParam(*P::kWEnvSustain, percentParam("Sustain", 0.f, 0, 1),
               [](V& v, X x) { v.wavEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kWEnvRelease, timeParam("Release", 0.5f, 20), [](V& v, X x) { v.wavEnv.setRelease(*x); });
    h.addParam(*P::kWEnvKey, percentParam("Key Track", 0.f, -1, 1),
               [](V& v, X x) { v.waveKey = std::clamp(*x, -1.f, 1.f); });

    // ---- Mixer ----
    h.addParam(*P::kMixOsc1, percentParam("Osc 1", 1.f, 0, 1), [](V& v, X x) { v.mix1 = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kMixOsc2, percentParam("Osc 2", 0.f, 0, 1), [](V& v, X x) { v.mix2 = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kMixNoise, percentParam("Noise", 0.f, 0, 1),
               [](V& v, X x) { v.mixNoise = std::clamp(*x, 0.f, 1.f) * 0.5f; });
    h.addParam(*P::kMixSub, percentParam("Sub", 0.f, 0, 1),
               [](V& v, X x) { v.mixSub = std::clamp(*x, 0.f, 1.f) * 0.6f; });
    h.addParam(*P::kWaveStep, enumParam("Wave Step", kStepNames, 0), [](V& v, X x) { v.waveStep = enumIdx(x, 1) == 1; });
    h.addParam(*P::kBits, enumParam("Bits", kBitsNames, 0), [](V& v, X x) { v.bits = enumIdx(x, 2); });
    h.addParam(*P::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](V& v, X x) { v.volume = std::max(0.f, *x); });

    // ---- Filter ----
    h.addParam(*P::kFltType, enumParam("Type", kFilterNames, 0, CC(static_cast<uint8_t>(*MidiCCs::kFilterType))),
               [](V& v, X x) { v.filterType = enumIdx(x, 3); });
    h.addParam(*P::kCutoff,
               { .displayName = "Cutoff", .defaultValue = 8000.f, .minValue = 20, .maxValue = 18000,
                 .editCurve = Curve::kExponential, .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kFilterCutoff)),
                 .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.cutoffHz = std::clamp(*x, 20.f, 18000.f); });
    h.addParam(*P::kReso, percentParam("Resonance", 0.1f, 0, 1, CC(static_cast<uint8_t>(*MidiCCs::kFilterResonance))),
               [](V& v, X x) { v.resonance = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFltEnv, percentParam("Env Amount", 0.2f, -1, 1, CC(static_cast<uint8_t>(*MidiCCs::kFilterEnvAmount))),
               [](V& v, X x) { v.fltEnvAmt = std::clamp(*x, -1.f, 1.f); });
    h.addParam(*P::kFltKey, percentParam("Key Track", 0.5f, 0, 1), [](V& v, X x) { v.fltKey = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFltVel, percentParam("Velocity", 0.f, 0, 1), [](V& v, X x) { v.fltVel = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFltLfo, percentParam("LFO", 0.f, -1, 1), [](V& v, X x) { v.fltLfo = std::clamp(*x, -1.f, 1.f); });

    // ---- Filter envelope ----
    h.addParam(*P::kFEnvAttack, timeParam("Attack", 0.003f, 10, CC(static_cast<uint8_t>(*MidiCCs::kFilterEnvAttack))),
               [](V& v, X x) { v.fltEnv.setAttack(*x); });
    h.addParam(*P::kFEnvDecay, timeParam("Decay", 0.6f, 10, CC(static_cast<uint8_t>(*MidiCCs::kFilterEnvDecay))),
               [](V& v, X x) { v.fltEnv.setDecay(*x); });
    h.addParam(*P::kFEnvSustain, percentParam("Sustain", 0.3f, 0, 1, CC(static_cast<uint8_t>(*MidiCCs::kFilterEnvSustain))),
               [](V& v, X x) { v.fltEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kFEnvRelease, timeParam("Release", 0.5f, 10, CC(static_cast<uint8_t>(*MidiCCs::kFilterEnvRelease))),
               [](V& v, X x) { v.fltEnv.setRelease(*x); });

    // ---- Amp envelope ----
    h.addParam(*P::kAEnvAttack, timeParam("Attack", 0.003f, 10, CC(static_cast<uint8_t>(*MidiCCs::kAmpEnvAttack))),
               [](V& v, X x) { v.ampEnv.setAttack(*x); });
    h.addParam(*P::kAEnvDecay, timeParam("Decay", 0.5f, 10, CC(static_cast<uint8_t>(*MidiCCs::kAmpEnvDecay))),
               [](V& v, X x) { v.ampEnv.setDecay(*x); });
    h.addParam(*P::kAEnvSustain, percentParam("Sustain", 0.8f, 0, 1, CC(static_cast<uint8_t>(*MidiCCs::kAmpEnvSustain))),
               [](V& v, X x) { v.ampEnv.sustain = std::clamp(*x, 0.f, 1.f); });
    h.addParam(*P::kAEnvRelease, timeParam("Release", 0.4f, 10, CC(static_cast<uint8_t>(*MidiCCs::kAmpEnvRelease))),
               [](V& v, X x) { v.ampEnv.setRelease(*x); });
    h.addParam(*P::kAEnvVel, percentParam("Velocity", 0.3f, 0, 1), [](V& v, X x) { v.ampVel = std::clamp(*x, 0.f, 1.f); });

    // ---- LFO ----
    h.addParam(*P::kLfoWave, enumParam("Wave", kLfoWaveNames, 0), [](V& v, X x) { v.lfoWave = enumIdx(x, 4); });
    h.addParam(*P::kLfoRate,
               { .displayName = "Rate", .defaultValue = 5.f, .minValue = 0.05f, .maxValue = 30,
                 .editCurve = Curve::kExponential, .midiCC = CC(static_cast<uint8_t>(*MidiCCs::kLfo1Frequency)),
                 .valueFormatter = createFrequencyFormatter() },
               [](V& v, X x) { v.lfoRateHz = std::max(0.01f, *x); });
    h.addParam(*P::kLfoSync, enumParam("Sync", kLfoSyncNames, 0), [](V& v, X x) { v.lfoSyncIdx = enumIdx(x, 7); });
    h.addParam(*P::kLfoDelay, timeParam("Delay", 0.f, 5),
               [](V& v, X x) { v.lfoDelayInc = *x <= 0.001f ? 1.f : 1.f / (*x * kSr); });
    h.addParam(*P::kLfoPitch, percentParam("Pitch Depth", 0.f, 0, 1), [](V& v, X x) { v.lfoPitchSt = *x * *x * 12.f; });

    // ---- Voice ----
    h.addParam(*P::kPlayMode, enumParam("Play Mode", kPlayModeNames, 0),
               [](V& v, X x) { v.playMode = enumIdx(x, 1) == 1 ? PlayMode::kLegato : PlayMode::kAlways; });
    h.addParam(*P::kUnison, enumParam("Unison", kUnisonNames, 0), [](V& v, X x) { v.unisonStacks = enumIdx(x, 3) + 1; });
    h.addParam(*P::kUniDetune, percentParam("Detune", 0.25f, 0, 1), [](V& v, X x) { v.uniDetuneSt = *x * *x * 0.8f; });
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
          { .name = "Oscillator 1", .shortName = "Osc 1", .elements = range(oscParam(0, 0), oscParam(0, kFine)) },
          { .name = "Oscillator 2", .shortName = "Osc 2", .elements = range(oscParam(1, 0), oscParam(1, kFine)) },
          { .name = "Wave Env", .shortName = "Wv Env", .elements = range(*P::kWEnvAttack, *P::kWEnvKey) },
          { .name = "Mixer", .shortName = "Mixer", .elements = range(*P::kMixOsc1, *P::kVolume) },
          { .name = "Filter", .shortName = "Filter", .elements = range(*P::kFltType, *P::kFltLfo) },
          { .name = "Filter Env", .shortName = "Flt Env", .elements = range(*P::kFEnvAttack, *P::kFEnvRelease) },
          { .name = "Amp Env", .shortName = "Amp Env", .elements = range(*P::kAEnvAttack, *P::kAEnvVel) },
          { .name = "LFO", .shortName = "LFO", .elements = range(*P::kLfoWave, *P::kLfoPitch) },
          { .name = "Voice", .shortName = "Voice", .elements = range(*P::kPlayMode, *P::kChorusMix) },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Wave",
                       .modifiers = { { oscParam(0, kWave), 0.5f }, { oscParam(1, kWave), 0.5f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Cutoff", .modifiers = { { *ScParamId::kCutoff, 1.0f } }, .bipolar = true };
        macros[2] = M{ .displayName = "Reso", .modifiers = { { *ScParamId::kReso, 1.0f } }, .bipolar = true };
        macros[3] = M{ .displayName = "Attack",
                       .modifiers = { { *ScParamId::kAEnvAttack, 0.4f }, { *ScParamId::kFEnvAttack, 0.3f } }, .bipolar = true };
        macros[4] = M{ .displayName = "Release",
                       .modifiers = { { *ScParamId::kAEnvRelease, 0.4f }, { *ScParamId::kFEnvRelease, 0.3f },
                                      { *ScParamId::kWEnvRelease, 0.3f } },
                       .bipolar = true };
        macros[5] = M{ .displayName = "Wave Mod",
                       .modifiers = { { oscParam(0, kWaveEnv), 0.5f }, { oscParam(1, kWaveEnv), 0.5f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kScanSynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = ScParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
#define O1(f, v) EnginePresetValue{ oscParam(0, f), static_cast<float>(v) }
#define O2(f, v) EnginePresetValue{ oscParam(1, f), static_cast<float>(v) }
constexpr EnginePresetValue kGlassScan[] = {
    O1(kTable, 1),
    O1(kWave, 8),
    O1(kWaveEnv, 0.6),
    O2(kTable, 1),
    O2(kWave, 40),
    O2(kOctave, 1),
    O2(kFine, 6),
    O2(kWaveEnv, -0.3),
    SV(kMixOsc2, 0.6),
    SV(kWEnvAttack, 0),
    SV(kWEnvDecay, 1.8),
    SV(kWEnvSustain, 0.2),
    SV(kWEnvRelease, 0.9),
    SV(kCutoff, 6000),
    SV(kReso, 0.3),
    SV(kFltEnv, 0.4),
    SV(kAEnvAttack, 0.005),
    SV(kAEnvDecay, 1.5),
    SV(kAEnvSustain, 0.5),
    SV(kAEnvRelease, 0.9),
    SV(kChorus, 1),
    SV(kChorusMix, 0.4),
    SV(kBits, 2),
};
constexpr EnginePresetValue kDigitalPad[] = {
    O1(kTable, 7),
    O1(kWave, 10),
    O1(kWaveLfo, 0.3),
    O2(kTable, 7),
    O2(kWave, 30),
    O2(kFine, 8),
    SV(kMixOsc2, 0.7),
    SV(kLfoRate, 0.3),
    SV(kWEnvAttack, 2),
    SV(kWEnvDecay, 3),
    SV(kWEnvSustain, 0.6),
    SV(kAEnvAttack, 0.8),
    SV(kAEnvDecay, 2),
    SV(kAEnvSustain, 0.8),
    SV(kAEnvRelease, 2),
    SV(kCutoff, 5000),
    SV(kReso, 0.15),
    SV(kFltEnv, 0.1),
    SV(kUnison, 1),
    SV(kUniDetune, 0.3),
    SV(kChorus, 2),
    SV(kChorusMix, 0.5),
    SV(kBits, 2),
};
constexpr EnginePresetValue kVocalSweep[] = {
    O1(kTable, 3),
    O1(kWave, 0),
    O1(kWaveEnv, 1),
    O2(kTable, 3),
    O2(kWave, 20),
    O2(kOctave, -1),
    SV(kMixOsc2, 0.5),
    SV(kWEnvAttack, 1.5),
    SV(kWEnvDecay, 2),
    SV(kWEnvSustain, 0.5),
    SV(kWEnvRelease, 1),
    SV(kCutoff, 9000),
    SV(kFltEnv, 0),
    SV(kAEnvAttack, 0.3),
    SV(kAEnvSustain, 0.9),
    SV(kAEnvRelease, 1.2),
    SV(kChorus, 1),
    SV(kChorusMix, 0.4),
    SV(kBits, 2),
};
constexpr EnginePresetValue kWaveBass[] = {
    O1(kTable, 6),
    O1(kWave, 4),
    O1(kWaveEnv, 0.5),
    SV(kWEnvDecay, 0.25),
    SV(kWEnvSustain, 0),
    SV(kMixSub, 0.6),
    SV(kCutoff, 600),
    SV(kReso, 0.35),
    SV(kFltEnv, 0.55),
    SV(kFEnvDecay, 0.3),
    SV(kFEnvSustain, 0),
    SV(kAEnvAttack, 0.002),
    SV(kAEnvDecay, 0.4),
    SV(kAEnvSustain, 0.7),
    SV(kAEnvRelease, 0.15),
    SV(kPlayMode, 1),
    SV(kGlide, 0.03),
    SV(kBits, 2),
};
constexpr EnginePresetValue kBellTines[] = {
    O1(kTable, 4),
    O1(kWave, 20),
    O1(kWaveEnv, -0.4),
    O1(kWaveVel, 0.3),
    O2(kTable, 1),
    O2(kWave, 50),
    O2(kOctave, 1),
    SV(kMixOsc2, 0.4),
    SV(kWEnvDecay, 1.2),
    SV(kAEnvAttack, 0),
    SV(kAEnvDecay, 2.5),
    SV(kAEnvSustain, 0),
    SV(kAEnvRelease, 1.2),
    SV(kCutoff, 12000),
    SV(kFltEnv, 0),
    SV(kChorus, 1),
    SV(kChorusMix, 0.35),
    SV(kBits, 2),
};
constexpr EnginePresetValue kOrganScan[] = {
    O1(kTable, 2),
    O1(kWave, 20),
    O1(kWaveLfo, 0.15),
    SV(kLfoWave, 3),
    SV(kLfoRate, 0.6),
    SV(kAEnvAttack, 0.005),
    SV(kAEnvDecay, 0.1),
    SV(kAEnvSustain, 1),
    SV(kAEnvRelease, 0.08),
    SV(kCutoff, 12000),
    SV(kFltEnv, 0),
    SV(kChorus, 3),
    SV(kChorusMix, 0.45),
    SV(kBits, 2),
};
constexpr EnginePresetValue kPulseLead[] = {
    O1(kTable, 5),
    O1(kWave, 10),
    O1(kWaveLfo, 0.4),
    O2(kTable, 6),
    O2(kWave, 30),
    O2(kFine, 7),
    SV(kMixOsc2, 0.5),
    SV(kLfoRate, 0.8),
    SV(kCutoff, 3500),
    SV(kReso, 0.3),
    SV(kFltEnv, 0.4),
    SV(kAEnvSustain, 0.9),
    SV(kPlayMode, 1),
    SV(kGlide, 0.05),
    SV(kBits, 2),
};
constexpr EnginePresetValue kEightBitPluck[] = {
    O1(kTable, 0),
    O1(kWave, 50),
    O1(kWaveEnv, -0.5),
    SV(kBits, 2),
    SV(kWaveStep, 1),
    SV(kWEnvDecay, 0.15),
    SV(kAEnvDecay, 0.25),
    SV(kAEnvSustain, 0),
    SV(kAEnvRelease, 0.1),
    SV(kCutoff, 15000),
    SV(kFltEnv, 0),
};
constexpr EnginePresetValue kMetalKeys[] = {
    O1(kTable, 7),
    O1(kWave, 40),
    O1(kWaveEnv, -0.6),
    O2(kTable, 4),
    O2(kWave, 10),
    O2(kOctave, 1),
    SV(kMixOsc2, 0.4),
    SV(kBits, 1),
    SV(kWEnvDecay, 0.6),
    SV(kWEnvSustain, 0.1),
    SV(kAEnvDecay, 1.2),
    SV(kAEnvSustain, 0.3),
    SV(kAEnvRelease, 0.5),
    SV(kCutoff, 7000),
    SV(kFltEnv, 0.3),
};
constexpr EnginePresetValue kSawChoir[] = {
    O1(kTable, 3),
    O1(kWave, 30),
    O1(kWaveLfo, 0.2),
    O2(kTable, 6),
    O2(kWave, 8),
    O2(kFine, -7),
    SV(kMixOsc2, 0.6),
    SV(kUnison, 2),
    SV(kUniDetune, 0.35),
    SV(kAEnvAttack, 0.6),
    SV(kAEnvSustain, 0.9),
    SV(kAEnvRelease, 1.8),
    SV(kCutoff, 4000),
    SV(kReso, 0.1),
    SV(kFltEnv, 0.1),
    SV(kLfoRate, 0.25),
    SV(kChorus, 2),
    SV(kChorusMix, 0.5),
    SV(kBits, 2),
};
constexpr EnginePresetValue kSteppedSweep[] = {
    O1(kTable, 0),
    O1(kWave, 0),
    O1(kWaveEnv, 1),
    SV(kWaveStep, 1),
    SV(kBits, 1),
    SV(kWEnvDecay, 1.2),
    SV(kWEnvSustain, 0),
    SV(kCutoff, 9000),
    SV(kReso, 0.2),
    SV(kFltEnv, 0),
    SV(kAEnvDecay, 1),
    SV(kAEnvSustain, 0.3),
    SV(kAEnvRelease, 0.3),
};
constexpr EnginePresetValue kShiftingAir[] = {
    O1(kTable, 1),
    O1(kWave, 30),
    O1(kWaveLfo, 0.6),
    SV(kMixNoise, 0.3),
    SV(kLfoWave, 4),
    SV(kLfoRate, 3),
    SV(kCutoff, 2000),
    SV(kReso, 0.5),
    SV(kFltLfo, 0.4),
    SV(kFltEnv, 0),
    SV(kAEnvAttack, 1.5),
    SV(kAEnvSustain, 1),
    SV(kAEnvRelease, 3),
    SV(kChorus, 2),
    SV(kChorusMix, 0.5),
    SV(kBits, 2),
};
// ---- second batch ----
constexpr EnginePresetValue kGlassArp[] = {
    O1(kTable, 1), O1(kWave, 20), O1(kWaveEnv, 0.5), SV(kWEnvDecay, 0.3), SV(kCutoff, 6000), SV(kFltEnv, 0.3),
    SV(kFEnvDecay, 0.3), SV(kFEnvSustain, 0), SV(kAEnvDecay, 0.6), SV(kAEnvSustain, 0), SV(kAEnvRelease, 0.4),
    SV(kChorus, 1), SV(kChorusMix, 0.4),
    SV(kBits, 2),
};
constexpr EnginePresetValue kChoirMorph[] = {
    O1(kTable, 3), O1(kWave, 10), O1(kWaveLfo, 0.3), O2(kTable, 3), O2(kWave, 30), O2(kFine, 8),
    SV(kMixOsc2, 0.7), SV(kLfoRate, 0.3), SV(kLfoWave, 3), SV(kCutoff, 4000), SV(kFltEnv, 0),
    SV(kAEnvAttack, 0.6), SV(kAEnvSustain, 1), SV(kAEnvRelease, 1.8), SV(kChorus, 2), SV(kChorusMix, 0.6),
    SV(kVolume, 0.9),
    SV(kBits, 2),
};
constexpr EnginePresetValue kOrganDrawbars[] = {
    O1(kTable, 2), O1(kWave, 40), O2(kTable, 2), O2(kWave, 12), O2(kOctave, 1), SV(kMixOsc2, 0.5),
    SV(kCutoff, 9000), SV(kFltEnv, 0), SV(kAEnvAttack, 0.005), SV(kAEnvSustain, 1), SV(kAEnvRelease, 0.1),
    SV(kChorus, 3), SV(kChorusMix, 0.4), SV(kVolume, 0.8),
    SV(kBits, 2),
};
constexpr EnginePresetValue kBellScan[] = {
    O1(kTable, 4), O1(kWave, 50), O1(kWaveEnv, -0.6), SV(kWEnvDecay, 2), O2(kTable, 4), O2(kWave, 20),
    O2(kOctave, 1), O2(kFine, 5), SV(kMixOsc2, 0.5), SV(kCutoff, 10000), SV(kFltEnv, 0), SV(kAEnvDecay, 3),
    SV(kAEnvSustain, 0), SV(kAEnvRelease, 2), SV(kChorus, 1), SV(kChorusMix, 0.4),
    SV(kBits, 2),
};
constexpr EnginePresetValue kPulseSweepPad[] = {
    O1(kTable, 5), O1(kWave, 10), O1(kWaveLfo, 0.6), SV(kLfoRate, 0.2), SV(kLfoWave, 0), O2(kTable, 5),
    O2(kWave, 40), O2(kFine, -7), SV(kMixOsc2, 0.7), SV(kCutoff, 3000), SV(kFltEnv, 0.1), SV(kAEnvAttack, 0.8),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 2), SV(kChorus, 2), SV(kChorusMix, 0.5), SV(kVolume, 0.85),
    SV(kBits, 2),
};
constexpr EnginePresetValue kSawMorphLead[] = {
    O1(kTable, 6), O1(kWave, 30), O1(kWaveEnv, 0.4), SV(kWEnvDecay, 0.8), SV(kCutoff, 6000), SV(kReso, 0.2),
    SV(kFltEnv, 0.2), SV(kAEnvSustain, 0.9), SV(kAEnvRelease, 0.25), SV(kPlayMode, 1), SV(kGlide, 0.05),
    SV(kLfoPitch, 0.08), SV(kLfoDelay, 0.5), SV(kLfoRate, 5.5),
    SV(kBits, 2),
};
constexpr EnginePresetValue kDigitalBass[] = {
    O1(kTable, 7), O1(kWave, 12), O1(kWaveEnv, 0.5), SV(kWEnvDecay, 0.25), O1(kOctave, -1), SV(kMixSub, 0.6),
    SV(kCutoff, 1200), SV(kReso, 0.3), SV(kFltEnv, 0.5), SV(kFEnvDecay, 0.25), SV(kFEnvSustain, 0.1),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 0.1), SV(kPlayMode, 1), SV(kGlide, 0.03),
    SV(kBits, 2),
};
constexpr EnginePresetValue kSteppedArp[] = {
    O1(kTable, 7), O1(kWave, 0), O1(kWaveEnv, 1), SV(kWEnvDecay, 0.4), SV(kWaveStep, 1), SV(kCutoff, 7000),
    SV(kFltEnv, 0), SV(kAEnvDecay, 0.4), SV(kAEnvSustain, 0), SV(kAEnvRelease, 0.3), SV(kChorus, 1),
    SV(kChorusMix, 0.3),
    SV(kBits, 2),
};
constexpr EnginePresetValue kLoFiKeys[] = {
    O1(kTable, 0), O1(kWave, 20), O1(kWaveEnv, 0.3), SV(kWEnvDecay, 1), SV(kBits, 2), SV(kCutoff, 4000),
    SV(kFltEnv, 0.2), SV(kAEnvDecay, 1.5), SV(kAEnvSustain, 0.3), SV(kAEnvRelease, 0.5), SV(kChorus, 1),
    SV(kChorusMix, 0.4),
};
constexpr EnginePresetValue kVowelBass[] = {
    O1(kTable, 3), O1(kWave, 0), O1(kWaveEnv, 0.7), SV(kWEnvDecay, 0.35), O1(kOctave, -1), SV(kMixSub, 0.4),
    SV(kCutoff, 2000), SV(kReso, 0.25), SV(kFltEnv, 0.3), SV(kFEnvDecay, 0.3), SV(kAEnvSustain, 1),
    SV(kAEnvRelease, 0.1), SV(kPlayMode, 1),
    SV(kBits, 2),
};
constexpr EnginePresetValue kWaveStrings[] = {
    O1(kTable, 6), O1(kWave, 50), O2(kTable, 6), O2(kWave, 55), O2(kFine, 10), SV(kMixOsc2, 0.8),
    SV(kUnison, 1), SV(kUniDetune, 0.3), SV(kCutoff, 3500), SV(kFltEnv, 0.1), SV(kAEnvAttack, 0.5),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 1.5), SV(kChorus, 2), SV(kChorusMix, 0.5), SV(kVolume, 0.8),
    SV(kBits, 2),
};
constexpr EnginePresetValue kCrystalRain[] = {
    O1(kTable, 1), O1(kWave, 40), O1(kWaveVel, 0.4), O2(kTable, 4), O2(kWave, 30), O2(kOctave, 2),
    SV(kMixOsc2, 0.4), SV(kCutoff, 9000), SV(kFltEnv, 0), SV(kAEnvDecay, 1.2), SV(kAEnvSustain, 0),
    SV(kAEnvRelease, 1), SV(kChorus, 3), SV(kChorusMix, 0.5),
    SV(kVolume, 1.8),
    SV(kBits, 2),
};
constexpr EnginePresetValue kHollowPad[] = {
    O1(kTable, 2), O1(kWave, 5), O1(kWaveLfo, 0.2), SV(kLfoRate, 0.15), O2(kTable, 1), O2(kWave, 10),
    O2(kOctave, 1), SV(kMixOsc2, 0.4), SV(kFltType, 1), SV(kCutoff, 2500), SV(kFltEnv, 0), SV(kAEnvAttack, 1.2),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 2.5), SV(kChorus, 2), SV(kChorusMix, 0.6),
    SV(kBits, 2),
};
constexpr EnginePresetValue kSyncSweepLead[] = {
    O1(kTable, 5), O1(kWave, 0), O1(kWaveEnv, 0.9), SV(kWEnvAttack, 0.3), SV(kWEnvDecay, 1.5),
    SV(kWEnvSustain, 0.4), SV(kCutoff, 6000), SV(kReso, 0.15), SV(kFltEnv, 0.1), SV(kAEnvSustain, 0.9),
    SV(kAEnvRelease, 0.3), SV(kPlayMode, 1), SV(kGlide, 0.06),
    SV(kBits, 2),
};
constexpr EnginePresetValue kP8BitLead[] = {
    O1(kTable, 5), O1(kWave, 32), SV(kBits, 2), SV(kWaveStep, 1), SV(kCutoff, 12000), SV(kFltEnv, 0),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 0.08), SV(kPlayMode, 1), SV(kLfoPitch, 0.12), SV(kLfoDelay, 0.3),
    SV(kLfoRate, 6), SV(kVolume, 0.7),
};
constexpr EnginePresetValue kNoiseSweep[] = {
    O1(kTable, 7), O1(kWave, 63), SV(kMixOsc1, 0.3), SV(kMixNoise, 0.8), SV(kFltType, 2), SV(kCutoff, 900),
    SV(kReso, 0.7), SV(kFltEnv, 0), SV(kFltLfo, 0.8), SV(kLfoRate, 0.15), SV(kAEnvAttack, 1.5),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 3), SV(kVolume, 1.8),
    SV(kBits, 2),
};
constexpr EnginePresetValue kWavePluck[] = {
    O1(kTable, 0), O1(kWave, 40), O1(kWaveEnv, -0.6), SV(kWEnvDecay, 0.25), SV(kCutoff, 1500), SV(kReso, 0.25),
    SV(kFltEnv, 0.6), SV(kFEnvDecay, 0.25), SV(kFEnvSustain, 0), SV(kAEnvDecay, 0.5), SV(kAEnvSustain, 0),
    SV(kAEnvRelease, 0.3),
    SV(kBits, 2),
};
constexpr EnginePresetValue kMetalDrone[] = {
    O1(kTable, 4), O1(kWave, 60), O1(kWaveLfo, 0.5), SV(kLfoRate, 0.1), O2(kTable, 7), O2(kWave, 40),
    O2(kSemi, 7), SV(kMixOsc2, 0.6), SV(kCutoff, 3000), SV(kReso, 0.4), SV(kFltEnv, 0), SV(kAEnvAttack, 2),
    SV(kAEnvSustain, 1), SV(kAEnvRelease, 3), SV(kChorus, 2), SV(kChorusMix, 0.5), SV(kVolume, 0.8),
    SV(kBits, 2),
};
constexpr EnginePresetValue kVocalLead[] = {
    O1(kTable, 3), O1(kWave, 40), O1(kWaveLfo, 0.15), SV(kLfoRate, 5), SV(kLfoPitch, 0.07), SV(kLfoDelay, 0.5),
    SV(kCutoff, 5000), SV(kFltEnv, 0.1), SV(kAEnvAttack, 0.05), SV(kAEnvSustain, 0.9), SV(kAEnvRelease, 0.3),
    SV(kPlayMode, 1), SV(kGlide, 0.05),
    SV(kBits, 2),
};
constexpr EnginePresetValue kUnisonSweep[] = {
    O1(kTable, 6), O1(kWave, 20), O1(kWaveEnv, 0.6), SV(kWEnvAttack, 1), SV(kWEnvDecay, 3),
    SV(kWEnvSustain, 0.5), SV(kUnison, 2), SV(kUniDetune, 0.35), SV(kCutoff, 5000), SV(kFltEnv, 0.1),
    SV(kAEnvAttack, 0.3), SV(kAEnvSustain, 1), SV(kAEnvRelease, 1.5), SV(kVolume, 0.75),
    SV(kBits, 2),
};
constexpr EnginePresetValue kGlassBass[] = {
    O1(kTable, 1), O1(kWave, 16), O1(kWaveEnv, 0.4), SV(kWEnvDecay, 0.2), O1(kOctave, -1), SV(kMixSub, 0.7),
    SV(kCutoff, 2500), SV(kFltEnv, 0.3), SV(kFEnvDecay, 0.2), SV(kAEnvSustain, 1), SV(kAEnvRelease, 0.1),
    SV(kPlayMode, 1),
    SV(kBits, 2),
};
constexpr EnginePresetValue kDigitalBells[] = {
    O1(kTable, 7), O1(kWave, 48), O2(kTable, 4), O2(kWave, 40), O2(kOctave, 1), O2(kSemi, 7), SV(kMixOsc2, 0.5),
    SV(kCutoff, 11000), SV(kFltEnv, 0), SV(kAEnvDecay, 2), SV(kAEnvSustain, 0), SV(kAEnvRelease, 1.5),
    SV(kChorus, 3), SV(kChorusMix, 0.4),
    SV(kBits, 2),
};
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kScanPresets[] = {
    PRESET("Glass Scan", kGlassScan),
    PRESET("Digital Pad", kDigitalPad),
    PRESET("Vocal Sweep", kVocalSweep),
    PRESET("Wave Bass", kWaveBass),
    PRESET("Bell Tines", kBellTines),
    PRESET("Organ Scan", kOrganScan),
    PRESET("Pulse Lead", kPulseLead),
    PRESET("8-bit Pluck", kEightBitPluck),
    PRESET("Metal Keys", kMetalKeys),
    PRESET("Saw Choir", kSawChoir),
    PRESET("Stepped Sweep", kSteppedSweep),
    PRESET("Shifting Air", kShiftingAir),
    PRESET("Glass Arp", kGlassArp),
    PRESET("Choir Morph", kChoirMorph),
    PRESET("Organ Drawbars", kOrganDrawbars),
    PRESET("Bell Scan", kBellScan),
    PRESET("Pulse Sweep Pad", kPulseSweepPad),
    PRESET("Saw Morph Lead", kSawMorphLead),
    PRESET("Digital Bass", kDigitalBass),
    PRESET("Stepped Arp", kSteppedArp),
    PRESET("Lo-Fi Keys", kLoFiKeys),
    PRESET("Vowel Bass", kVowelBass),
    PRESET("Wave Strings", kWaveStrings),
    PRESET("Crystal Rain", kCrystalRain),
    PRESET("Hollow Pad", kHollowPad),
    PRESET("Sync Sweep Lead", kSyncSweepLead),
    PRESET("8-bit Lead", kP8BitLead),
    PRESET("Noise Sweep", kNoiseSweep),
    PRESET("Wave Pluck", kWavePluck),
    PRESET("Metal Drone", kMetalDrone),
    PRESET("Vocal Lead", kVocalLead),
    PRESET("Unison Sweep", kUnisonSweep),
    PRESET("Glass Bass", kGlassBass),
    PRESET("Digital Bells", kDigitalBells),
};
#undef PRESET
#undef SV
#undef O1
#undef O2
} // namespace

std::span<const EnginePreset> scanPresets()
{
    return kScanPresets;
}

std::unique_ptr<InstrumentType> createScanSynth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "SCAN",
                      .createMetadata = &ScanSynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<ScanSynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif
