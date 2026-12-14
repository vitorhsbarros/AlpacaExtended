// Snake Leg: KIT8, an analog-style drum kit engine.
//
// Original DSP modelled on how the classic early-80s analog drum machines make their sounds
// (no samples, no ROM data): the kick and toms are pinged resonators (a decaying sine with a
// small downward pitch sweep and an attack click), the snare is two resonators plus
// high-passed noise ("Snappy"), the clap is band-passed noise with a few quick bursts and a
// short tail, and the hats and cymbal come from six detuned square oscillators through
// band/high-pass filters. The cowbell is two squares through a band-pass.
//
// The whole kit is one instrument. The note's pitch class picks the drum in any octave:
//   C  Kick     C# Rim/Claves  D  Snare     D# Clap     E  Cowbell   F  Low Tom/Conga
//   F# Cl. Hat  G  Mid Tom     G# Maracas   A  Hi Tom   A# Op. Hat   B  Cymbal
// (C1..B1 matches the General MIDI drum map for kick, rim, snare, clap, toms and hats.)
// Each voice plays one hit and ignores note-off, so a hit always rings out. A closed hat
// chokes the open hat.
//
// Cost notes: every drum is a handful of oscillators, one-pole or SVF filters and
// multiply-only exponential envelopes per sample; the six-square metal voice is the
// heaviest part.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "Kit8SynthVoice.h"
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

enum class K8ParamId : int
{
    kKickLevel = 0, kKickTune, kKickDecay, kKickAttack, kKickSweep,
    kSnareLevel, kSnareTune, kSnareTone, kSnareSnappy, kSnareDecay,
    kTomMode, kTomLevel, kTomTune, kTomDecay,
    kClapLevel, kClapTone, kClapDecay, kClapSpread,
    kRimMode, kRimLevel, kRimTune, kMaracasLevel, kMaracasDecay,
    kHatLevel, kHatClosed, kHatOpen, kHatTone,
    kCymLevel, kCymTone, kCymDecay,
    kBellLevel, kBellTune, kBellDecay,
    kVolume, kVelocity, kDrive, kTone, kWidth, kTune,
};

enum Drum : uint8_t
{
    kKick, kRim, kSnare, kClap, kBell, kLowTom, kClosedHat, kMidTom, kMaracas, kHiTom, kOpenHat, kCymbal,
};

constexpr std::array<const char*, 2> kTomModeNames = { "Toms", "Congas" };
constexpr std::array<const char*, 2> kRimModeNames = { "Rim", "Claves" };

// Stereo position of each drum at full Width (-1 left .. +1 right), like a drummer's view.
constexpr std::array<float, 12> kPan = { 0.f, -0.2f, 0.f, 0.1f, -0.3f, -0.45f, 0.3f, -0.05f, 0.35f, 0.4f, 0.3f, -0.35f };

// The six metal oscillators (Hz). Inharmonic ratios give the classic clangy hat/cymbal hash.
constexpr std::array<float, 6> kMetalHz = { 205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f };

// Closed hats bump this; an open hat started under an older value chokes. Shared by all
// KIT8 voices (one counter is enough: two KIT8 kits on the same step choke each other's hats,
// which is what a real machine with one hat circuit would do too).
uint32_t gHatChoke = 0;

inline int enumIdx(Patch::optional_paramvalue_t v, int maxIdx)
{
    return std::clamp<int>(static_cast<int>(std::lround(*v)), 0, maxIdx);
}

inline float fastTanh(float x)
{
    x = std::clamp(x, -3.f, 3.f);
    const float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}

inline float onePoleCoef(float hz) { return 1.f - std::exp(-2.f * kPi * std::min(hz, 0.45f * kSr) * kInvSr); }

// SVF coefficients for cutoff hz and damping k (2 = no resonance, small = peaky).
struct SvfCoef
{
    float g = 0.1f, k = 1.f, a1 = 1.f;
    void set(float hz, float damp)
    {
        g = std::tan(kPi * std::min(hz, 0.45f * kSr) * kInvSr);
        k = damp;
        a1 = 1.f / (1.f + g * (g + k));
    }
};

class Kit8SynthVoice : public sdk::CustomSynthVoice<Kit8SynthVoice, K8ParamId>
{
  public:
    explicit Kit8SynthVoice(int voiceIdx) { rng = 0x9E3779B9u * static_cast<uint32_t>(voiceIdx + 7); }

    bool isActive() final { return active; }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/, note_t note, float vel, bool /*isLegatoStep*/) final
    {
        trigger(static_cast<Drum>(static_cast<int>(note) % 12), vel);
    }

    // One-shot drums: a hit always rings out.
    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final {}

    void renderVoiceAudio(const InstrumentVoiceContext& /*ctx*/,
                          [[maybe_unused]] std::optional<AudioBufferStereoRef> inputBuffer,
                          AudioBufferStereoRef outputBuffer,
                          std::span<AudioBufferRef> /*auxOutBuffer*/) final
    {
        auto outL = outputBuffer[0];
        auto outR = outputBuffer[1];
        if (!active)
        {
            std::fill(outL.begin(), outL.end(), 0.0f);
            std::fill(outR.begin(), outR.end(), 0.0f);
            return;
        }
        if (drum == kOpenHat && chokeTag != gHatChoke)
        {
            c1 = timeToCoef(0.012f); // closed hat cut the open hat
            chokeTag = gHatChoke;
        }
        float* L = outL.data();
        switch (drum)
        {
            case kKick: renderKick(L); break;
            case kSnare: renderSnare(L); break;
            case kLowTom: case kMidTom: case kHiTom: renderTom(L); break;
            case kRim: renderRim(L); break;
            case kClap: renderClap(L); break;
            case kMaracas: renderMaracas(L); break;
            case kBell: renderBell(L); break;
            case kClosedHat: case kOpenHat: renderHat(L); break;
            default: renderCymbal(L); break;
        }
        // Kit output stage: drive, tone, level, pan.
        float* R = outR.data();
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float s = L[n];
            if (useDrive) s = fastTanh(s * driveGain) * driveNorm;
            if (useTone)
            {
                toneZ += toneCoef * (s - toneZ);
                s = toneZ;
            }
            L[n] = s * gainL;
            R[n] = s * gainR;
        }
        if (e1 < 1e-4f && e2 < 1e-4f && e3 < 1e-4f && (drum != kClap || count > clapTailAt))
        {
            active = false;
        }
    }

    static void createMetadata(const Patch& patch, Patch::Metadata& metadata);

  public:
    inline float noise()
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
    }

    void trigger(Drum d, float vel)
    {
        drum = d;
        active = true;
        count = 0;
        e1 = e2 = e3 = ep = 0.f;
        f1 = f2 = f3 = 0.f;
        svA.reset(); svB.reset();
        toneZ = 0.f;
        for (auto& p : ph) p = 0.f;
        const float accent = 1.f - velSens * (1.f - vel);
        float level = 1.f;
        const float t = kitTune;
        switch (d)
        {
            case kKick:
                level = kickLevel;
                inc1 = 49.f * t * kickTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(kickDecay);
                e2 = 1.f; c2 = timeToCoef(0.004f);
                ep = 1.f; cp = timeToCoef(0.045f);
                // A harder hit opens the click and the sweep a little, like an accent.
                clickAmt = kickAttack * (0.6f + 0.4f * vel);
                sweepAmt = kickSweep * (0.7f + 0.3f * vel);
                break;
            case kSnare:
                level = snareLevel;
                inc1 = 185.f * t * snareTune * kInvSr;
                inc2 = 330.f * t * snareTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(0.16f);
                e2 = 1.f; c2 = timeToCoef(0.1f);
                e3 = 1.f; c3 = timeToCoef(snareDecay);
                ep = 1.f; cp = timeToCoef(0.03f);
                lpA = onePoleCoef(7800.f * t);
                hpA = onePoleCoef(1400.f * t);
                break;
            case kLowTom: case kMidTom: case kHiTom:
            {
                const int i = d == kLowTom ? 0 : d == kMidTom ? 1 : 2;
                static constexpr float kTomHz[2][3] = { { 82.f, 120.f, 166.f }, { 225.f, 318.f, 455.f } };
                static constexpr float kTomLen[3] = { 1.3f, 1.f, 0.8f };
                level = tomLevel;
                inc1 = kTomHz[congas][i] * t * tomTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(tomDecay * kTomLen[i] * (congas ? 0.45f : 1.f));
                ep = 1.f; cp = timeToCoef(congas ? 0.03f : 0.09f);
                sweepAmt = congas ? 0.12f : 0.22f;
                e2 = congas ? 0.f : 1.f; c2 = timeToCoef(0.12f);
                lpA = onePoleCoef(1600.f);
                break;
            }
            case kRim:
                level = rimLevel;
                if (claves)
                {
                    inc1 = 2500.f * t * rimTune * kInvSr;
                    e1 = 1.f; c1 = timeToCoef(0.07f);
                }
                else
                {
                    inc1 = 455.f * t * rimTune * kInvSr;
                    inc2 = 1667.f * t * rimTune * kInvSr;
                    e1 = 1.f; c1 = timeToCoef(0.025f);
                    hpA = onePoleCoef(320.f);
                }
                break;
            case kClap:
                level = clapLevel;
                sA.set(1050.f * clapTone * t, 0.9f);
                clapSpace = std::max(64, static_cast<int>(clapSpreadSec * kSr));
                clapTailAt = 3 * clapSpace;
                e1 = 1.f; c1 = timeToCoef(clapSpreadSec * 0.9f); // burst envelope
                e3 = 0.f; c3 = timeToCoef(clapDecay);              // tail
                break;
            case kMaracas:
                level = maracasLevel;
                sA.set(5200.f * t, 1.2f);
                e1 = 0.f; c1 = timeToCoef(maracasDecay);
                e2 = 1.f; // attack ramp
                break;
            case kBell:
                level = bellLevel;
                inc1 = 540.f * t * bellTune * kInvSr;
                inc2 = 800.f * t * bellTune * kInvSr;
                sA.set(2640.f * t * bellTune, 1.1f);
                e1 = 1.f; c1 = timeToCoef(0.035f);
                e2 = 1.f; c2 = timeToCoef(bellDecay);
                break;
            case kClosedHat: case kOpenHat:
                level = hatLevel;
                for (int i = 0; i < 6; ++i) metalInc[i] = kMetalHz[i] * t * kInvSr;
                sA.set(7400.f * hatTone * t, 0.9f);
                sB.set(5600.f * hatTone * t, 1.4f);
                e1 = 1.f; c1 = timeToCoef(d == kClosedHat ? hatClosed : hatOpen);
                if (d == kClosedHat) ++gHatChoke;
                chokeTag = gHatChoke;
                break;
            default: // cymbal
                level = cymLevel;
                for (int i = 0; i < 6; ++i) metalInc[i] = kMetalHz[i] * t * kInvSr;
                sA.set(3440.f * t, 1.2f);
                sB.set(7100.f * t, 1.4f);
                e1 = 1.f; c1 = timeToCoef(cymDecay);
                e2 = 1.f; c2 = timeToCoef(cymDecay * 0.35f);
                e3 = 1.f; c3 = timeToCoef(0.02f); // stick transient
                break;
        }
        const float g = 0.75f * level * accent * volume;
        const float p = std::clamp(kPan[d] * width, -1.f, 1.f);
        gainL = g * std::sqrt(0.5f * (1.f - p)) * 1.4142f;
        gainR = g * std::sqrt(0.5f * (1.f + p)) * 1.4142f;
    }

    void renderKick(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float f = inc1 * (1.f + sweepAmt * 2.2f * ep * ep);
            ph[0] += f;
            if (ph[0] >= 1.f) ph[0] -= 1.f;
            // The resonator rings from its pinged peak: start the sine at its top (cos phase)
            // with a soft 1 ms rise so it does not pop.
            const float rise = std::min(1.f, static_cast<float>(count) * (1.f / 44.f));
            float s = sin2pi(ph[0] + 0.25f) * e1 * rise;
            // Attack click: a short pulse, slightly noisy, that the original's trigger leaks in.
            s += clickAmt * e2 * (0.75f + 0.25f * noise()) * 0.9f;
            out[n] = softClip(s * 0.95f) * 1.05f;
            e1 *= c1; e2 *= c2; ep *= cp;
            ++count;
        }
        e3 = 0.f;
    }

    void renderSnare(float* out)
    {
        const float tone = snareTone, body = 1.f - snareTone;
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float bend = 1.f + 0.12f * ep;
            ph[0] += inc1 * bend; if (ph[0] >= 1.f) ph[0] -= 1.f;
            ph[1] += inc2 * bend; if (ph[1] >= 1.f) ph[1] -= 1.f;
            float s = 0.62f * body * sin2pi(ph[0]) * e1 + 0.5f * (0.35f + tone) * sin2pi(ph[1]) * e2;
            // Snappy: white noise, high-passed and gently low-passed.
            float w = noise();
            f1 += lpA * (w - f1);
            f3 += lpA * (f1 - f3);
            f2 += hpA * (f3 - f2);
            s += snareSnappy * 1.6f * (f3 - f2) * e3;
            out[n] = s;
            e1 *= c1; e2 *= c2; e3 *= c3; ep *= cp;
        }
    }

    void renderTom(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1 * (1.f + sweepAmt * ep);
            if (ph[0] >= 1.f) ph[0] -= 1.f;
            const float rise = std::min(1.f, static_cast<float>(count) * (1.f / 30.f));
            float s = 0.95f * sin2pi(ph[0] + 0.25f) * e1 * rise;
            if (e2 > 1e-4f)
            {
                f1 += lpA * (noise() - f1); // the toms' soft "skin" noise
                s += 0.5f * f1 * e2;
                e2 *= c2;
            }
            out[n] = s;
            e1 *= c1; ep *= cp;
            ++count;
        }
    }

    void renderRim(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float s;
            ph[0] += inc1; if (ph[0] >= 1.f) ph[0] -= 1.f;
            if (claves)
            {
                s = 0.8f * sin2pi(ph[0]) * e1;
            }
            else
            {
                ph[1] += inc2; if (ph[1] >= 1.f) ph[1] -= 1.f;
                const float x = (sin2pi(ph[0]) + 0.8f * sin2pi(ph[1])) * e1;
                f1 += hpA * (x - f1);
                s = softClip((x - f1) * 1.4f) * 0.8f;
            }
            out[n] = s;
            e1 *= c1;
        }
    }

    void renderClap(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float bp, hp;
            svA.tick(noise(), sA.g, sA.k, sA.a1, bp, hp);
            float env;
            if (count < clapTailAt)
            {
                if (count % clapSpace == 0) e1 = 1.f; // next hand
                env = e1;
                e1 *= c1;
            }
            else
            {
                if (count == clapTailAt) e3 = 0.85f; // room tail
                env = e3;
                e3 *= c3;
            }
            out[n] = 1.6f * bp * env;
            ++count;
        }
        if (count > clapTailAt) e1 = 0.f;
    }

    void renderMaracas(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float bp, hp;
            svA.tick(noise(), sA.g, sA.k, sA.a1, bp, hp);
            if (e2 > 0.f)
            {
                e1 += 1.f / (0.004f * kSr); // short shake-in
                if (e1 >= 1.f) { e1 = 1.f; e2 = 0.f; }
            }
            else
            {
                e1 *= c1;
            }
            out[n] = 0.7f * hp * e1;
        }
    }

    void renderBell(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1; if (ph[0] >= 1.f) ph[0] -= 1.f;
            ph[1] += inc2; if (ph[1] >= 1.f) ph[1] -= 1.f;
            const float sq = (ph[0] < 0.5f ? 0.5f : -0.5f) + (ph[1] < 0.5f ? 0.5f : -0.5f);
            float bp, hp;
            svA.tick(sq, sA.g, sA.k, sA.a1, bp, hp);
            out[n] = 1.1f * bp * (0.55f * e1 + 0.45f * e2);
            e1 *= c1; e2 *= c2;
        }
    }

    inline float metal()
    {
        float s = 0.f;
        for (int i = 0; i < 6; ++i)
        {
            ph[i] += metalInc[i];
            if (ph[i] >= 1.f) ph[i] -= 1.f;
            s += ph[i] < 0.5f ? 1.f : -1.f;
        }
        return s * (1.f / 6.f);
    }

    void renderHat(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float bp, hp, bp2, hp2;
            svA.tick(metal(), sA.g, sA.k, sA.a1, bp, hp);
            svB.tick(bp, sB.g, sB.k, sB.a1, bp2, hp2);
            out[n] = hatGain * hp2 * e1;
            e1 *= c1;
        }
    }

    void renderCymbal(float* out)
    {
        const float lo = 0.9f * (1.f - cymTone) + 0.15f, hi = 0.5f + 0.8f * cymTone;
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float m = metal();
            float bpA, hpA2, bpB, hpB;
            svA.tick(m, sA.g, sA.k, sA.a1, bpA, hpA2);
            svB.tick(m, sB.g, sB.k, sB.a1, bpB, hpB);
            out[n] = 2.6f * (lo * bpA * e1 + hi * hpB * (e2 + 0.6f * e3));
            e1 *= c1; e2 *= c2; e3 *= c3;
        }
    }

    // ---- parameters ----
    float kickLevel = 1.f, kickTune = 1.f, kickDecay = 0.7f, kickAttack = 0.4f, kickSweep = 0.35f;
    float snareLevel = 0.8f, snareTune = 1.f, snareTone = 0.4f, snareSnappy = 0.6f, snareDecay = 0.22f;
    int congas = 0;
    float tomLevel = 0.8f, tomTune = 1.f, tomDecay = 0.45f;
    float clapLevel = 0.8f, clapTone = 1.f, clapDecay = 0.3f, clapSpreadSec = 0.011f;
    bool claves = false;
    float rimLevel = 0.7f, rimTune = 1.f, maracasLevel = 0.6f, maracasDecay = 0.07f;
    float hatGain = 5.f;
    float hatLevel = 0.7f, hatClosed = 0.06f, hatOpen = 0.5f, hatTone = 1.f;
    float cymLevel = 0.6f, cymTone = 0.5f, cymDecay = 1.6f;
    float bellLevel = 0.6f, bellTune = 1.f, bellDecay = 0.35f;
    float volume = 1.f, velSens = 0.5f, kitTune = 1.f, width = 0.5f;
    bool useDrive = false, useTone = false;
    float driveGain = 1.f, driveNorm = 1.f, toneCoef = 1.f;

    // ---- state ----
    Drum drum = kKick;
    bool active = false;
    int count = 0, clapSpace = 441, clapTailAt = 1323;
    float inc1 = 0.f, inc2 = 0.f;
    std::array<float, 6> ph{}, metalInc{};
    float e1 = 0.f, e2 = 0.f, e3 = 0.f, ep = 0.f, c1 = 0.f, c2 = 0.f, c3 = 0.f, cp = 0.f;
    float clickAmt = 0.f, sweepAmt = 0.f;
    float f1 = 0.f, f2 = 0.f, f3 = 0.f, lpA = 1.f, hpA = 0.f;
    SvfCoef sA, sB;
    Svf svA, svB;
    float toneZ = 0.f;
    float gainL = 1.f, gainR = 1.f;
    uint32_t chokeTag = 0;
    uint32_t rng = 1;
};

using PH = sdk::ParamHelper<Kit8SynthVoice>;
using Curve = Patch::Metadata::Param::Curve;
using sdk::createPercentFormatter;
using sdk::createSemitoneFormatter;
using sdk::createTimeFormatter;
using sdk::MidiCCs;
using CC = tiny::optional<uint8_t, 0xff>;
using V = Kit8SynthVoice;
using X = Patch::optional_paramvalue_t;

Patch::Metadata::Param timeParam(const char* name, float def, float min, float max)
{
    return { .displayName = name, .defaultValue = def, .minValue = static_cast<Patch::paramvalue_short_t>(min),
             .maxValue = static_cast<Patch::paramvalue_short_t>(max), .editCurve = Curve::kExponentialSteep,
             .valueFormatter = createTimeFormatter() };
}

Patch::Metadata::Param percentParam(const char* name, float def, float min = 0, float max = 1)
{
    return { .displayName = name, .defaultValue = def,
             .minValue = static_cast<Patch::paramvalue_short_t>(min),
             .maxValue = static_cast<Patch::paramvalue_short_t>(max),
             .valueFormatter = createPercentFormatter() };
}

Patch::Metadata::Param tuneParam(const char* name)
{
    return { .displayName = name, .defaultValue = 0.f, .minValue = -12, .maxValue = 12,
             .valueFormatter = createSemitoneFormatter() };
}

template<size_t N>
Patch::Metadata::Param enumParam(const char* name, const std::array<const char*, N>& names, int def)
{
    return { .displayName = name, .defaultValue = static_cast<float>(def), .minValue = 0,
             .maxValue = static_cast<Patch::paramvalue_short_t>(N - 1), .isEnum = true,
             .valueFormatter = [&names](const Patch&, Patch::paramvalue_t v)
             { return std::string(names[std::clamp<int>(static_cast<int>(std::lround(v)), 0, N - 1)]); } };
}

inline float lvl(X x) { return std::clamp(*x, 0.f, 1.5f); }
inline float pct(X x) { return std::clamp(*x, 0.f, 1.f); }
inline float semis(X x) { return std::exp2(std::clamp(*x, -24.f, 24.f) / 12.f); }

void Kit8SynthVoice::createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
{
    using E = sdk::EditorElement;
    metadata.params.resize(enumutil::EnumMax<K8ParamId>::value + 1);
    metadata.params.shrink_to_fit();
    if (paramHandlers.empty())
    {
        paramHandlers.resize(enumutil::EnumMax<K8ParamId>::value + 1);
    }
    PH h(metadata, paramHandlers);
    using P = K8ParamId;

    // Kick
    h.addParam(*P::kKickLevel, percentParam("Kick Level", 1.f), [](V& v, X x) { v.kickLevel = lvl(x); });
    h.addParam(*P::kKickTune, tuneParam("Kick Tune"), [](V& v, X x) { v.kickTune = semis(x); });
    h.addParam(*P::kKickDecay, timeParam("Kick Decay", 0.7f, 0, 5), [](V& v, X x) { v.kickDecay = std::max(0.05f, *x); });
    h.addParam(*P::kKickAttack, percentParam("Attack", 0.4f), [](V& v, X x) { v.kickAttack = pct(x); });
    h.addParam(*P::kKickSweep, percentParam("Sweep", 0.35f), [](V& v, X x) { v.kickSweep = pct(x); });
    // Snare
    h.addParam(*P::kSnareLevel, percentParam("Snare Level", 0.8f), [](V& v, X x) { v.snareLevel = lvl(x); });
    h.addParam(*P::kSnareTune, tuneParam("Snare Tune"), [](V& v, X x) { v.snareTune = semis(x); });
    h.addParam(*P::kSnareTone, percentParam("Tone", 0.4f), [](V& v, X x) { v.snareTone = pct(x); });
    h.addParam(*P::kSnareSnappy, percentParam("Snappy", 0.6f), [](V& v, X x) { v.snareSnappy = pct(x); });
    h.addParam(*P::kSnareDecay, timeParam("Snare Decay", 0.22f, 0, 2), [](V& v, X x) { v.snareDecay = std::max(0.03f, *x); });
    // Toms / congas
    h.addParam(*P::kTomMode, enumParam("Type", kTomModeNames, 0), [](V& v, X x) { v.congas = enumIdx(x, 1); });
    h.addParam(*P::kTomLevel, percentParam("Tom Level", 0.8f), [](V& v, X x) { v.tomLevel = lvl(x); });
    h.addParam(*P::kTomTune, tuneParam("Tom Tune"), [](V& v, X x) { v.tomTune = semis(x); });
    h.addParam(*P::kTomDecay, timeParam("Tom Decay", 0.45f, 0, 3), [](V& v, X x) { v.tomDecay = std::max(0.04f, *x); });
    // Clap
    h.addParam(*P::kClapLevel, percentParam("Clap Level", 0.8f), [](V& v, X x) { v.clapLevel = lvl(x); });
    h.addParam(*P::kClapTone, tuneParam("Clap Tone"), [](V& v, X x) { v.clapTone = semis(x); });
    h.addParam(*P::kClapDecay, timeParam("Clap Decay", 0.3f, 0, 2), [](V& v, X x) { v.clapDecay = std::max(0.03f, *x); });
    h.addParam(*P::kClapSpread, percentParam("Spread", 0.5f),
               [](V& v, X x) { v.clapSpreadSec = 0.005f + 0.014f * pct(x); });
    // Rim / claves + maracas
    h.addParam(*P::kRimMode, enumParam("Rim Type", kRimModeNames, 0), [](V& v, X x) { v.claves = enumIdx(x, 1) == 1; });
    h.addParam(*P::kRimLevel, percentParam("Rim Level", 0.7f), [](V& v, X x) { v.rimLevel = lvl(x); });
    h.addParam(*P::kRimTune, tuneParam("Rim Tune"), [](V& v, X x) { v.rimTune = semis(x); });
    h.addParam(*P::kMaracasLevel, percentParam("Maracas", 0.6f), [](V& v, X x) { v.maracasLevel = lvl(x); });
    h.addParam(*P::kMaracasDecay, timeParam("Mrc Decay", 0.07f, 0, 1), [](V& v, X x) { v.maracasDecay = std::max(0.01f, *x); });
    // Hats
    h.addParam(*P::kHatLevel, percentParam("Hat Level", 0.7f), [](V& v, X x) { v.hatLevel = lvl(x); });
    h.addParam(*P::kHatClosed, timeParam("Closed", 0.06f, 0, 1), [](V& v, X x) { v.hatClosed = std::max(0.01f, *x); });
    h.addParam(*P::kHatOpen, timeParam("Open", 0.5f, 0, 4), [](V& v, X x) { v.hatOpen = std::max(0.05f, *x); });
    h.addParam(*P::kHatTone, tuneParam("Hat Tone"), [](V& v, X x) { v.hatTone = semis(x); });
    // Cymbal
    h.addParam(*P::kCymLevel, percentParam("Cym Level", 0.6f), [](V& v, X x) { v.cymLevel = lvl(x); });
    h.addParam(*P::kCymTone, percentParam("Cym Tone", 0.5f), [](V& v, X x) { v.cymTone = pct(x); });
    h.addParam(*P::kCymDecay, timeParam("Cym Decay", 1.6f, 0, 6), [](V& v, X x) { v.cymDecay = std::max(0.1f, *x); });
    // Cowbell
    h.addParam(*P::kBellLevel, percentParam("Bell Level", 0.6f), [](V& v, X x) { v.bellLevel = lvl(x); });
    h.addParam(*P::kBellTune, tuneParam("Bell Tune"), [](V& v, X x) { v.bellTune = semis(x); });
    h.addParam(*P::kBellDecay, timeParam("Bell Decay", 0.35f, 0, 3), [](V& v, X x) { v.bellDecay = std::max(0.03f, *x); });
    // Kit
    h.addParam(*P::kVolume,
               { .displayName = "Volume", .defaultValue = 1.f, .minValue = 0, .maxValue = 2,
                 .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
                 .valueFormatter = createPercentFormatter() },
               [](V& v, X x) { v.volume = std::max(0.f, *x); });
    h.addParam(*P::kVelocity, percentParam("Velocity", 0.5f), [](V& v, X x) { v.velSens = pct(x); });
    h.addParam(*P::kDrive, percentParam("Drive", 0.f),
               [](V& v, X x)
               {
                   const float d = pct(x);
                   v.useDrive = d > 0.001f;
                   v.driveGain = 1.f + 6.f * d;
                   v.driveNorm = 1.f / (1.f + 1.2f * d);
               });
    h.addParam(*P::kTone, percentParam("Kit Tone", 1.f),
               [](V& v, X x)
               {
                   const float t = pct(x);
                   v.useTone = t < 0.995f;
                   v.toneCoef = onePoleCoef(1200.f * std::exp2(t * 4.2f));
               });
    h.addParam(*P::kWidth, percentParam("Width", 0.5f), [](V& v, X x) { v.width = pct(x); });
    h.addParam(*P::kTune, tuneParam("Kit Tune"), [](V& v, X x) { v.kitTune = semis(x); });

    auto el = [](int id) { return E{ .type = E::Type::kParam, .id = id }; };
    auto range = [&](P from, P to)
    {
        std::vector<E> v;
        for (int i = *from; i <= *to; ++i) v.push_back(el(i));
        return v;
    };
    metadata.layoutFlat = Patch::Metadata::EditorLayout{
        .sections = {
          { .name = "Kick", .shortName = "Kick", .elements = range(P::kKickLevel, P::kKickSweep) },
          { .name = "Snare", .shortName = "Snare", .elements = range(P::kSnareLevel, P::kSnareDecay) },
          { .name = "Toms", .shortName = "Toms", .elements = range(P::kTomMode, P::kTomDecay) },
          { .name = "Clap", .shortName = "Clap", .elements = range(P::kClapLevel, P::kClapSpread) },
          { .name = "Rim / Maracas", .shortName = "Rim/Mrc", .elements = range(P::kRimMode, P::kMaracasDecay) },
          { .name = "Hats", .shortName = "Hats", .elements = range(P::kHatLevel, P::kHatTone) },
          { .name = "Cymbal", .shortName = "Cymbal", .elements = range(P::kCymLevel, P::kCymDecay) },
          { .name = "Cowbell", .shortName = "Cowbell", .elements = range(P::kBellLevel, P::kBellDecay) },
          { .name = "Kit", .shortName = "Kit", .elements = range(P::kVolume, P::kTune) },
        },
    };
    metadata.layout23 = metadata.layoutFlat;

    metadata.initDefaultMacros = [](auto& macros)
    {
        using M = Patch::Metadata::Macro;
        macros[0] = M{ .displayName = "Kick Dcy", .modifiers = { { *K8ParamId::kKickDecay, 0.5f } }, .bipolar = true };
        macros[1] = M{ .displayName = "Kick Tune", .modifiers = { { *K8ParamId::kKickTune, 0.5f } }, .bipolar = true };
        macros[2] = M{ .displayName = "Snappy", .modifiers = { { *K8ParamId::kSnareSnappy, 0.5f } }, .bipolar = true };
        macros[3] = M{ .displayName = "Hat Dcy",
                       .modifiers = { { *K8ParamId::kHatClosed, 0.5f }, { *K8ParamId::kHatOpen, 0.5f } }, .bipolar = true };
        macros[4] = M{ .displayName = "Drive", .modifiers = { { *K8ParamId::kDrive, 0.5f } }, .bipolar = true };
        macros[5] = M{ .displayName = "Tone", .modifiers = { { *K8ParamId::kTone, 0.5f } }, .bipolar = true };
    };

    metadata.instrumentTypeId = kKit8SynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = K8ParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
// Defaults = the classic kit: medium kick, bright snappy snare, toms, short closed hat.
constexpr EnginePresetValue kClassic[] = { SV(kWidth, 0.5) };
constexpr EnginePresetValue kLongBoom[] = { SV(kKickDecay, 3.0), SV(kKickTune, -2), SV(kKickAttack, 0.2), SV(kKickSweep, 0.45), SV(kDrive, 0.15) };
constexpr EnginePresetValue kTightElectro[] = { SV(kKickDecay, 0.35), SV(kKickAttack, 0.7), SV(kSnareTone, 0.6), SV(kSnareSnappy, 0.8), SV(kSnareDecay, 0.15), SV(kHatClosed, 0.035), SV(kHatTone, 2) };
constexpr EnginePresetValue kHipHopDusty[] = { SV(kKickDecay, 1.4), SV(kKickTune, -1), SV(kSnareTune, -2), SV(kSnareSnappy, 0.45), SV(kTone, 0.55), SV(kDrive, 0.25), SV(kHatTone, -2), SV(kWidth, 0.3) };
constexpr EnginePresetValue kMiamiBass[] = { SV(kKickDecay, 4.0), SV(kKickTune, -3), SV(kKickSweep, 0.55), SV(kKickAttack, 0.5), SV(kSnareTone, 0.7), SV(kSnareDecay, 0.18), SV(kHatClosed, 0.04) };
constexpr EnginePresetValue kTrapSub[] = { SV(kKickDecay, 4.5), SV(kKickTune, -5), SV(kKickSweep, 0.6), SV(kKickAttack, 0.55), SV(kDrive, 0.35), SV(kClapDecay, 0.45), SV(kHatClosed, 0.03), SV(kHatTone, 3) };
constexpr EnginePresetValue kHouseKit[] = { SV(kKickDecay, 0.5), SV(kKickAttack, 0.6), SV(kKickTune, 1), SV(kClapLevel, 1.0), SV(kClapDecay, 0.35), SV(kHatOpen, 0.35), SV(kHatTone, 1) };
constexpr EnginePresetValue kAcidKit[] = { SV(kKickDecay, 0.55), SV(kKickAttack, 0.65), SV(kDrive, 0.3), SV(kSnareSnappy, 0.75), SV(kHatClosed, 0.05), SV(kHatOpen, 0.4), SV(kCymDecay, 2.2) };
constexpr EnginePresetValue kLoFiTape[] = { SV(kTone, 0.4), SV(kDrive, 0.3), SV(kKickDecay, 0.9), SV(kSnareTune, -1), SV(kHatTone, -3), SV(kCymTone, 0.3), SV(kWidth, 0.2) };
constexpr EnginePresetValue kCongaJam[] = { SV(kTomMode, 1), SV(kTomDecay, 0.6), SV(kTomLevel, 0.9), SV(kRimMode, 1), SV(kMaracasLevel, 0.8), SV(kBellLevel, 0.7), SV(kWidth, 0.8) };
constexpr EnginePresetValue kDeepToms[] = { SV(kTomDecay, 1.4), SV(kTomTune, -4), SV(kTomLevel, 1.0), SV(kKickDecay, 1.2), SV(kKickTune, -2) };
constexpr EnginePresetValue kSynthPopKit[] = { SV(kSnareTone, 0.65), SV(kSnareSnappy, 0.7), SV(kSnareDecay, 0.3), SV(kTomDecay, 0.7), SV(kTomTune, 2), SV(kClapDecay, 0.4), SV(kWidth, 0.7) };
constexpr EnginePresetValue kMinimalClick[] = { SV(kKickDecay, 0.25), SV(kKickAttack, 0.9), SV(kKickTune, 3), SV(kSnareDecay, 0.1), SV(kHatClosed, 0.02), SV(kHatTone, 4), SV(kRimTune, 3) };
constexpr EnginePresetValue kDistorted[] = { SV(kDrive, 0.85), SV(kKickDecay, 1.0), SV(kSnareSnappy, 0.8), SV(kHatLevel, 0.6), SV(kTone, 0.75) };
constexpr EnginePresetValue kBoomBap[] = { SV(kKickDecay, 0.8), SV(kKickTune, -1), SV(kKickAttack, 0.5), SV(kSnareTune, -3), SV(kSnareTone, 0.3), SV(kSnareDecay, 0.3), SV(kTone, 0.6), SV(kDrive, 0.2) };
constexpr EnginePresetValue kDetroit[] = { SV(kKickDecay, 0.6), SV(kKickAttack, 0.55), SV(kClapSpread, 0.7), SV(kClapDecay, 0.4), SV(kHatOpen, 0.3), SV(kCymDecay, 2.5), SV(kBellLevel, 0.7) };
constexpr EnginePresetValue kHighTuned[] = { SV(kTune, 5), SV(kKickDecay, 0.4), SV(kSnareDecay, 0.15), SV(kTomDecay, 0.35) };
constexpr EnginePresetValue kLowTuned[] = { SV(kTune, -5), SV(kKickDecay, 1.2), SV(kSnareDecay, 0.3), SV(kTomDecay, 0.7), SV(kHatClosed, 0.08) };
constexpr EnginePresetValue kWideStereo[] = { SV(kWidth, 1.0), SV(kTomDecay, 0.6), SV(kHatOpen, 0.6), SV(kCymDecay, 2.0) };
constexpr EnginePresetValue kMonoClub[] = { SV(kWidth, 0.0), SV(kKickDecay, 0.6), SV(kKickAttack, 0.7), SV(kDrive, 0.2) };
constexpr EnginePresetValue kSoftBrush[] = { SV(kSnareSnappy, 0.9), SV(kSnareTone, 0.15), SV(kSnareDecay, 0.45), SV(kSnareLevel, 0.6), SV(kTone, 0.5), SV(kHatTone, -4), SV(kKickAttack, 0.15) };
constexpr EnginePresetValue kCrispSnap[] = { SV(kSnareTone, 0.8), SV(kSnareSnappy, 0.85), SV(kSnareDecay, 0.12), SV(kSnareTune, 2), SV(kClapSpread, 0.3), SV(kClapDecay, 0.18) };
constexpr EnginePresetValue kGatedClap[] = { SV(kClapLevel, 1.0), SV(kClapDecay, 0.8), SV(kClapSpread, 0.8), SV(kClapTone, -2), SV(kDrive, 0.2) };
constexpr EnginePresetValue kCowbellMore[] = { SV(kBellLevel, 1.0), SV(kBellDecay, 0.6), SV(kBellTune, 0), SV(kWidth, 0.6) };
constexpr EnginePresetValue kLatinPerc[] = { SV(kTomMode, 1), SV(kTomTune, 2), SV(kRimMode, 1), SV(kRimTune, -2), SV(kMaracasDecay, 0.12), SV(kBellTune, 2), SV(kWidth, 0.9) };
constexpr EnginePresetValue kMetalHats[] = { SV(kHatTone, -2), SV(kHatOpen, 1.0), SV(kHatLevel, 0.85), SV(kCymTone, 0.8), SV(kCymDecay, 3.0) };
constexpr EnginePresetValue kSizzle[] = { SV(kHatTone, 5), SV(kHatClosed, 0.09), SV(kHatOpen, 0.8), SV(kCymTone, 1.0), SV(kCymDecay, 4.0) };
constexpr EnginePresetValue kDubKit[] = { SV(kKickDecay, 2.0), SV(kKickTune, -2), SV(kSnareTune, -4), SV(kSnareDecay, 0.4), SV(kRimLevel, 0.9), SV(kTone, 0.45), SV(kWidth, 0.6) };
constexpr EnginePresetValue kBreakbeat[] = { SV(kKickDecay, 0.45), SV(kKickAttack, 0.6), SV(kSnareTone, 0.55), SV(kSnareSnappy, 0.7), SV(kSnareDecay, 0.2), SV(kDrive, 0.4), SV(kTone, 0.7) };
constexpr EnginePresetValue kIndustrial[] = { SV(kDrive, 1.0), SV(kKickTune, -3), SV(kKickDecay, 0.9), SV(kSnareSnappy, 1.0), SV(kSnareDecay, 0.35), SV(kClapTone, 3), SV(kHatTone, -5) };
constexpr EnginePresetValue kVintageWarm[] = { SV(kTone, 0.6), SV(kDrive, 0.1), SV(kHatTone, -1), SV(kCymTone, 0.35), SV(kVelocity, 0.7) };
constexpr EnginePresetValue kHardAccent[] = { SV(kVelocity, 1.0), SV(kKickAttack, 0.6), SV(kSnareSnappy, 0.7) };
constexpr EnginePresetValue kSubKick[] = { SV(kKickDecay, 5.0), SV(kKickTune, -7), SV(kKickAttack, 0.1), SV(kKickSweep, 0.2), SV(kKickLevel, 1.2) };
constexpr EnginePresetValue kPingKit[] = { SV(kTune, 7), SV(kKickDecay, 0.3), SV(kKickSweep, 0.6), SV(kTomDecay, 0.25), SV(kBellDecay, 0.2), SV(kRimTune, 5), SV(kSnareDecay, 0.1) };
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kKit8Presets[] = {
    PRESET("Classic Kit", kClassic),
    PRESET("Long Boom", kLongBoom),
    PRESET("Tight Electro", kTightElectro),
    PRESET("Dusty Hip Hop", kHipHopDusty),
    PRESET("Bass Coast", kMiamiBass),
    PRESET("Trap Sub", kTrapSub),
    PRESET("House Kit", kHouseKit),
    PRESET("Acid Kit", kAcidKit),
    PRESET("Lo-Fi Tape", kLoFiTape),
    PRESET("Conga Jam", kCongaJam),
    PRESET("Deep Toms", kDeepToms),
    PRESET("Synth Pop", kSynthPopKit),
    PRESET("Minimal Click", kMinimalClick),
    PRESET("Distorted", kDistorted),
    PRESET("Boom Bap", kBoomBap),
    PRESET("Motor City", kDetroit),
    PRESET("High Tuned", kHighTuned),
    PRESET("Low Tuned", kLowTuned),
    PRESET("Wide Stereo", kWideStereo),
    PRESET("Mono Club", kMonoClub),
    PRESET("Soft Brush", kSoftBrush),
    PRESET("Crisp Snap", kCrispSnap),
    PRESET("Big Clap", kGatedClap),
    PRESET("More Cowbell", kCowbellMore),
    PRESET("Latin Perc", kLatinPerc),
    PRESET("Metal Hats", kMetalHats),
    PRESET("Sizzle", kSizzle),
    PRESET("Dub Kit", kDubKit),
    PRESET("Breakbeat", kBreakbeat),
    PRESET("Industrial", kIndustrial),
    PRESET("Vintage Warm", kVintageWarm),
    PRESET("Hard Accent", kHardAccent),
    PRESET("Sub Kick", kSubKick),
    PRESET("Ping Kit", kPingKit),
};
#undef PRESET
#undef SV
} // namespace

std::span<const EnginePreset> kit8Presets()
{
    return kKit8Presets;
}

std::unique_ptr<InstrumentType> createKit8Synth()
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = "KIT8",
                      .createMetadata = &Kit8SynthVoice::createMetadata,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<Kit8SynthVoice>(voiceIdx); } });
}

} // namespace polysynth

#endif // FEATURE_SYNTH
