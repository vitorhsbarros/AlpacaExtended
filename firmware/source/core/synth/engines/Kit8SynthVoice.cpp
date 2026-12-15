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
    kKickLevel = 0, kKickTune, kKickDecay, kKickTone, kKickSweep,
    kSnareLevel, kSnareTune, kSnareTone, kSnareSnappy, kSnareDecay,
    kTomMode, kTomLevel, kTomTune, kTomDecay,
    kClapLevel, kClapTone, kClapDecay, kClapSpread,
    kRimMode, kRimLevel, kRimTune, kMaracasLevel, kMaracasDecay,
    kHatLevel, kHatClosed, kHatOpen, kHatTone,
    kCymLevel, kCymTone, kCymDecay,
    kBellLevel, kBellTune, kBellDecay,
    kRideLevel, kRideTone, kRideDecay,
    kVolume, kVelocity, kDrive, kTone, kWidth, kTune,
};

enum Drum : uint8_t
{
    kKick, kRim, kSnare, kClap, kBell, kLowTom, kClosedHat, kMidTom, kMaracas, kHiTom, kOpenHat, kCymbal,
};

enum Machine : uint8_t { k808 = 0, k909 = 1, k606 = 2 };

// What a voice renders after its trigger.
enum Render : uint8_t
{
    rNone, rKick808, rSnare, rTom, rClaves, rRim, rClap, rMaracas, rBell, rHat, rCymbal,
    rKick909, rHat909, rMetal909, rTom909,
};

constexpr std::array<const char*, 2> kTomModeNames = { "Toms", "Congas" };
constexpr std::array<const char*, 2> kRimModeNames = { "Rim", "Claves" };

// Stereo position of each drum at full Width (-1 left .. +1 right), like a drummer's view.
constexpr std::array<float, 12> kPan = { 0.f, -0.2f, 0.f, 0.1f, -0.3f, -0.45f, 0.3f, -0.05f, 0.35f, 0.4f, 0.3f, -0.35f };

// The six metal oscillators (Hz). Inharmonic ratios give the classic clangy hat/cymbal hash.
constexpr std::array<float, 6> kMetalHz = { 211.5f, 313.5f, 380.7f, 538.4f, 556.2f, 824.0f };

// 909-style metal: a brighter, less clangy set for the synthesized hats, crash and ride.
constexpr std::array<float, 6> kMetal909Hz = { 263.f, 400.f, 421.f, 474.f, 587.f, 845.f };
constexpr std::array<float, 6> kRide909Hz = { 236.f, 349.f, 467.f, 693.f, 781.f, 1043.f };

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

// polyBLEP residual for a rising step of 2 at phase 0 (t: phase 0..1, dt: phase step).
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

// Band-limited square (+-1) with duty 0.5.
inline float blepSquare(float ph, float dt)
{
    float s = ph < 0.5f ? 1.f : -1.f;
    s += blep(ph, dt);
    float p2 = ph + 0.5f;
    if (p2 >= 1.f) p2 -= 1.f;
    s -= blep(p2, dt);
    return s;
}

inline float timeCoef(float sec) { return std::exp(-1.f / (std::max(sec, 1e-5f) * kSr)); }

class Kit8SynthVoice : public sdk::CustomSynthVoice<Kit8SynthVoice, K8ParamId>
{
  public:
    Kit8SynthVoice(int voiceIdx, Machine m) : machine(m) { rng = 0x9E3779B9u * static_cast<uint32_t>(voiceIdx + 7); }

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
            // A closed hat cut the open hat: fast fade.
            choking = true;
            chokeTag = gHatChoke;
        }
        float* L = outL.data();
        switch (render)
        {
            case rKick808: renderKick(L); break;
            case rSnare: renderSnare(L); break;
            case rTom: renderTom(L); break;
            case rClaves: renderClaves(L); break;
            case rRim: renderRim(L); break;
            case rClap: renderClap(L); break;
            case rMaracas: renderMaracas(L); break;
            case rBell: renderBell(L); break;
            case rHat: renderHat(L); break;
            case rCymbal: renderCymbal(L); break;
            case rKick909: renderKick909(L); break;
            case rHat909: renderHat909(L); break;
            case rMetal909: renderMetal909(L); break;
            case rTom909: renderTom909(L); break;
            default: std::fill(L, L + kAudioBufferSize, 0.f); e1 = e2 = e3 = 0.f; break;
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
        count += kAudioBufferSize;
        if (count > minLen && e1 < 3e-5f && e2 < 3e-5f && e3 < 3e-5f)
        {
            active = false;
        }
    }

    static void buildMetadata(Machine m, Patch::Metadata& metadata);
    template<Machine M>
    static void createMetadataFor(const Patch& /*patch*/, Patch::Metadata& metadata) { buildMetadata(M, metadata); }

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
        choking = false;
        count = 0;
        minLen = 0;
        e1 = e2 = e3 = 0.f;
        s1 = s2 = 0.f;
        f1 = f2 = f3 = f4 = 0.f;
        svA.reset(); svB.reset(); svC.reset();
        toneZ = 0.f;
        n0 = 0;
        for (auto& p : ph) p = 0.f;
        sweep1 = sweep2 = 0.f; tomShape = 0.f; quant = 0.f; clickLeft = 0; clickLp = 0.f;
        cymLo = 1.f; cymTail = 0.f; u = 0.f; ramp = 0.f; clapHand = 0.62f; rimMix2 = 0.9f; tomEven = 0.f; c3k = 1.f; clapAir = 0.f;
        const float accent = 1.f - velSens * (1.f - vel);
        float level = 1.f;
        const float t = kitTune;
        if (machine == k909) level = trigger909(d, vel, t);
        else if (machine == k606) level = trigger606(d, vel, t);
        else level = trigger808(d, vel, t);
        if (render == rNone)
        {
            active = false;
            return;
        }
        const float g = 0.75f * level * accent * volume;
        const float p = std::clamp(kPan[d] * width, -1.f, 1.f);
        gainL = g * std::sqrt(0.5f * (1.f - p)) * 1.4142f;
        gainR = g * std::sqrt(0.5f * (1.f + p)) * 1.4142f;
    }

    // ---- 808: measured against a real unit (see the header) ----
    float trigger808(Drum d, float vel, float t)
    {
        float level = 1.f;
        switch (d)
        {
            case kKick:
            {
                // Bridged-T resonator pinged by the trigger: ~50 Hz, starts near its peak after
                // a ~1 ms charge, with a fast and a slow downward pitch glide (measured: about
                // 60 Hz at 20 ms, 52 Hz at 50 ms, 50 Hz after 100 ms).
                level = kickLevel;
                inc1 = 50.f * t * kickTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(kickDecay);
                s1 = 1.f; cs1 = timeCoef(0.02f + 0.015f * std::min(kickDecay, 4.f));
                s2 = 1.f; cs2 = timeCoef(0.003f);
                sweep1 = 0.6f * kickSweep; sweep2 = 7.f * kickSweep;
                r1 = 1.f; cr1 = timeCoef(0.0009f - 0.0008f * kickTone); // charge time
                e2 = 1.f; c2 = timeCoef(0.002f);                          // trigger hump
                clickLeft = static_cast<int>(0.0008f * kSr);
                clickAmp = 0.28f * kickTone * (0.7f + 0.3f * vel);
                clickLp = 0.f;
                // Long decays push the resonator loop into mild asymmetric saturation.
                kickSat = 0.6f * std::clamp((kickDecay - 1.f) / 2.6f, 0.f, 1.f);
                ph[0] = 0.1f;
                render = rKick808;
                break;
            }
            case kSnare:
                // Two pinged resonators (about 172 and 340 Hz; Tone brings in the upper one)
                // plus white noise through a band-pass for the snares.
                level = snareLevel;
                inc1 = 172.f * t * snareTune * kInvSr;
                inc2 = 340.f * t * snareTune * kInvSr;
                e1 = 1.f - 0.8f * snareTone; c1 = timeToCoef(0.19f);
                e2 = 0.02f + 1.3f * std::pow(snareTone, 2.2f); c2 = timeToCoef(0.08f);
                e3 = 1.f; c3 = timeToCoef(snareDecay);
                r1 = 1.f; cr1 = timeCoef(0.0003f);
                sA.set(1800.f * t, 1.1f);           // noise high-pass
                lpA = onePoleCoef(7000.f * t);       // and two gentle low-pass poles
                clickLeft = static_cast<int>(0.001f * kSr);
                snareNoiseGain = 2.2f;
                render = rSnare;
                break;
            case kLowTom: case kMidTom: case kHiTom:
            {
                // Pinged resonators, almost pure sines with a tiny glide.
                const int i = d == kLowTom ? 0 : d == kMidTom ? 1 : 2;
                static constexpr float kTomHz[2][3] = { { 89.f, 136.f, 189.f }, { 200.f, 281.f, 413.f } };
                static constexpr float kTomLen[2][3] = { { 1.f, 0.68f, 0.55f }, { 0.94f, 0.51f, 0.45f } };
                level = tomLevel;
                inc1 = kTomHz[congas][i] * t * tomTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(tomDecay * kTomLen[congas][i]);
                s1 = 1.f; cs1 = timeCoef(0.03f); sweep1 = 0.025f;
                r1 = 1.f; cr1 = timeCoef(0.0003f);
                // Toms carry a little filtered noise ("skin"); congas are clean.
                e2 = congas ? 0.f : 0.3f; c2 = timeToCoef(0.15f);
                lpA = onePoleCoef(kTomHz[congas][i] * 10.f);
                tomShape = congas ? 0.06f : 0.15f;
                render = rTom;
                break;
            }
            case kRim:
                level = rimLevel;
                if (claves)
                {
                    inc1 = 2424.f * t * rimTune * kInvSr;
                    e1 = 1.f; c1 = timeToCoef(0.05f); gateAt = static_cast<int>(0.03f * kSr);
                    render = rClaves;
                }
                else
                {
                    // Two resonators (about 476 Hz and 1.7 kHz) hard-switched by a VCA,
                    // then high-passed: a short, clicky, square-edged knock.
                    inc1 = 476.f * t * rimTune * kInvSr;
                    inc2 = 1713.f * t * rimTune * kInvSr;
                    e1 = 1.f; c1 = timeToCoef(0.03f); gateAt = static_cast<int>(0.011f * kSr);
                    hpA = onePoleCoef(900.f);
                    rimDrive = 4.f;
                    render = rRim;
                }
                break;
            case kClap:
                // Band-passed noise; a sawtooth envelope fires three quick "hands", then a
                // reverb-like tail with a long quiet end.
                level = clapLevel;
                sA.set(1200.f * clapTone * t, 0.45f);
                sB.set(1050.f * clapTone * t, 0.4f);
                clapSpace = std::max(64, static_cast<int>(clapSpreadSec * kSr));
                clapTailAt = 2 * clapSpace + clapSpace / 2;
                e1 = 1.f; c1 = timeToCoef(0.02f); // hands
                c2 = timeToCoef(clapDecay);       // tail
                c3 = timeToCoef(1.f);             // long quiet end
                clapLong = 0.1f;
                minLen = clapTailAt + 64;
                render = rClap;
                break;
            case kMaracas:
                // High-passed noise with a ~15 ms shake-in.
                level = maracasLevel;
                sA.set(6000.f * t, 1.1f);
                e1 = 0.06f; c1 = timeToCoef(maracasDecay);
                e2 = 1.f; // attack stage flag
                render = rMaracas;
                break;
            case kBell:
                // Two square oscillators (about 559 and 824 Hz) through a band-pass,
                // a loud short strike and a quieter ring.
                level = bellLevel;
                inc1 = 559.f * t * bellTune * kInvSr;
                inc2 = 824.f * t * bellTune * kInvSr;
                sA.set(1100.f * t * bellTune, 0.4f);
                e1 = 0.88f; c1 = timeToCoef(0.08f);
                e2 = 0.12f; c2 = timeToCoef(bellDecay);
                render = rBell;
                break;
            case kClosedHat: case kOpenHat:
                // Six square oscillators through a high-pass.
                level = hatLevel;
                for (int i = 0; i < 6; ++i) metalInc[i] = kMetalHz[i] * t * kInvSr;
                sA.set(6800.f * hatTone * t, 1.0f);
                sB.set(5200.f * hatTone * t, 1.3f);
                if (d == kClosedHat)
                {
                    e1 = 1.f; c1 = timeToCoef(hatClosed);
                    ++gHatChoke;
                }
                else
                {
                    // Open hat: the 808's VCA lets the level fall almost linearly, then cuts.
                    e1 = e2 = 1.f; u = 0.f; ramp = 1.f / (hatOpen * kSr);
                }
                chokeTag = gHatChoke;
                render = rHat;
                break;
            default: // cymbal
                level = cymLevel;
                for (int i = 0; i < 6; ++i) metalInc[i] = kMetalHz[i] * t * kInvSr;
                sA.set(3300.f * t, 0.7f);  // low band: long
                sB.set(6800.f * t, 1.1f);  // high band: short
                sC.set(2200.f * t, 1.3f);  // high-pass in front of both bands
                e1 = 1.f; c1 = timeToCoef(1.3f * cymDecay);
                e2 = 1.f; c2 = timeToCoef((0.3f + 0.35f * (1.f - cymTone)) * 1.3f * cymDecay);
                render = rCymbal;
                break;
        }
        return level;
    }

    // ---- 909: analog kick/snare/toms/rim/clap, synthesized hats and cymbals ----
    float trigger909(Drum d, float /*vel*/, float t)
    {
        float level = 1.f;
        switch (d)
        {
            case kKick:
                // Sine VCO driven into a soft clip, a big fast pitch drop (about +200 Hz falling
                // to 50 Hz; Sweep sets how slowly it falls), a click and noise at the attack.
                render = rKick909; level = kickLevel;
                inc1 = 50.f * t * kickTune * kInvSr;
                sweep1 = 4.f; s1 = 1.f; cs1 = timeCoef(0.0115f * std::exp(1.054f * kickSweep)); // tau 11.5..33 ms
                e1 = 1.f; c1 = timeToCoef(kickDecay);
                holdLeft = static_cast<int>(0.05f * kSr); // body holds ~50 ms before decaying
                e2 = 1.f; c2 = timeToCoef(0.01f);
                clickAmp = 0.15f + 0.45f * kickTone;
                lpA = onePoleCoef(2200.f); lpB = onePoleCoef(1500.f);
                ph[0] = 0.25f;
                break;
            case kSnare:
                // Two oscillators that drop into place, plus bright noise. Tone opens the noise.
                render = rSnare; level = 0.75f * snareLevel;
                inc1 = 230.f * t * snareTune * kInvSr;
                inc2 = 395.f * t * snareTune * kInvSr;
                sweep1 = 0.45f; s1 = 1.f; cs1 = timeCoef(0.008f);
                e1 = 1.f; c1 = timeToCoef(0.17f);
                e2 = 0.25f; c2 = timeToCoef(0.1f);
                // Measured: the snares fall away like a bell curve (dB = -60 (t/T)^2), not exponentially.
                e3 = 1.f; c3 = 1.f; c3k = std::exp(-2.f * 6.9078f / (snareDecay * snareDecay * kSr * kSr));
                c3 = std::exp(-6.9078f / (snareDecay * snareDecay * kSr * kSr));
                r1 = 1.f; cr1 = timeCoef(0.0002f);
                sA.set(2500.f * t, 1.2f);
                lpA = onePoleCoef((2500.f + 6000.f * snareTone) * t);
                snareNoiseGain = 1.5f;
                break;
            case kLowTom: case kMidTom: case kHiTom:
            {
                // Measured: two oscillators, the second about 0.65x the first and 6 dB down (their
                // beating gives the 909 tom its wobble), both clipped (strong 3rd harmonic), a fast
                // downward glide, a noisy attack and long decays (LT t60 0.55-1.0 s).
                const int i = d == kLowTom ? 0 : d == kMidTom ? 1 : 2;
                static constexpr float kHz[3] = { 67.f, 100.f, 158.f };
                static constexpr float kLen[3] = { 1.f, 0.7f, 0.65f };
                render = rTom909; level = 0.5f * tomLevel;
                inc1 = kHz[i] * t * tomTune * kInvSr;
                inc2 = 0.65f * inc1;
                e1 = 1.f; c1 = timeToCoef(tomDecay * kLen[i]);
                s1 = 1.f; cs1 = timeCoef(0.015f); sweep1 = 0.8f;
                r1 = 1.f; cr1 = timeCoef(0.0003f);
                e2 = 0.5f; c2 = timeToCoef(0.04f);
                lpA = onePoleCoef(5000.f);
                break;
            }
            case kRim:
                render = rRim; level = rimLevel;
                inc1 = 220.f * t * rimTune * kInvSr;
                inc2 = 505.f * t * rimTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(0.06f); gateAt = static_cast<int>(0.032f * kSr);
                hpA = onePoleCoef(300.f);
                rimDrive = 8.f; rimMix2 = 0.35f;
                break;
            case kClap:
                render = rClap; level = clapLevel;
                sA.set(1400.f * clapTone * t, 1.2f);
                sB.set(750.f * clapTone * t, 0.8f);
                clapSpace = std::max(64, static_cast<int>(clapSpreadSec * kSr));
                clapTailAt = 3 * clapSpace + clapSpace / 2; // four hands on the 909
                e1 = 1.f; c1 = timeToCoef(0.04f); clapHand = 1.f;
                c2 = timeToCoef(clapDecay);
                c3 = timeToCoef(1.1f);
                clapLong = 0.25f; clapAir = 0.2f;
                minLen = clapTailAt + 64;
                break;
            case kBell: // ride
                // On the real unit the ride and crash are short samples that end with a fade;
                // here: metal + noise through bands, a slow decay, then a fade-out at the end.
                render = rMetal909; level = rideLevel;
                for (int k = 0; k < 6; ++k) metalInc[k] = kRide909Hz[k] * t * kInvSr;
                metalMix = 0.75f; noiseMix = 0.3f; rawMix = 0.12f;
                sC.set(500.f * t, 1.3f);
                sA.set((4500.f + 2000.f * rideTone) * t, 1.2f); bandA = 0.6f;
                sB.set(7000.f * t, 1.2f); bandB = 0.9f + 0.6f * rideTone;
                lpA = onePoleCoef(8500.f);
                e1 = 1.f; c1 = timeToCoef(2.5f * rideDecay);
                u = 0.f; ramp = 1.f / (rideDecay * kSr);
                quant = 32.f;
                break;
            case kClosedHat: case kOpenHat:
                render = rHat909; level = hatLevel;
                for (int k = 0; k < 6; ++k) metalInc[k] = kMetal909Hz[k] * 1.6f * t * kInvSr;
                sC.set(300.f * t, 1.3f);
                sB.set(3200.f * hatTone * t, 1.2f);
                if (d == kClosedHat)
                {
                    e1 = 1.f; c1 = timeToCoef(2.f * hatClosed);
                    u = 0.f; ramp = 1.f / (hatClosed * kSr);
                    ++gHatChoke;
                }
                else
                {
                    e1 = 1.f; c1 = timeToCoef(2.f * hatOpen);
                    u = 0.f; ramp = 1.f / (hatOpen * kSr);
                }
                chokeTag = gHatChoke;
                quant = 32.f;
                break;
            case kCymbal: // crash
                render = rMetal909; level = cymLevel;
                for (int k = 0; k < 6; ++k) metalInc[k] = kMetal909Hz[k] * t * kInvSr;
                metalMix = 0.5f; noiseMix = 0.6f; rawMix = 0.45f;
                sC.set(400.f * t, 1.3f);
                sA.set(4500.f * t, 1.2f); bandA = 0.5f + 0.5f * (1.f - cymTone);
                sB.set(7000.f * t, 1.2f); bandB = 0.6f + 0.6f * cymTone;
                lpA = onePoleCoef(6500.f + 4000.f * cymTone);
                e1 = 1.f; c1 = timeToCoef(3.f * cymDecay);
                u = 0.f; ramp = 1.f / (cymDecay * kSr);
                quant = 32.f;
                break;
            default:
                render = rNone;
                break;
        }
        return level;
    }

    // ---- 606: small analog kit ----
    float trigger606(Drum d, float /*vel*/, float t)
    {
        float level = 1.f;
        switch (d)
        {
            case kKick:
                // A short, almost pure 55 Hz sine that starts downward.
                render = rTom; level = 0.75f * kickLevel;
                inc1 = 55.f * t * kickTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(kickDecay);
                s1 = 1.f; cs1 = timeCoef(0.02f); sweep1 = 0.1f * kickSweep * 2.f;
                r1 = 1.f; cr1 = timeCoef(0.0002f);
                ph[0] = 0.5f;
                tomShape = 0.5f + 0.5f * kickTone; tomEven = 0.5f;
                e2 = 0.35f; c2 = timeToCoef(0.012f); lpA = onePoleCoef(900.f); // beater thump
                break;
            case kSnare:
                // One oscillator gliding from about 300 to 210 Hz, plus band-passed noise.
                render = rSnare; level = snareLevel;
                inc1 = 210.f * t * snareTune * kInvSr;
                inc2 = 0.f;
                sweep1 = 0.45f; s1 = 1.f; cs1 = timeCoef(0.012f);
                e1 = 1.f - 0.5f * snareTone; c1 = timeToCoef(0.12f);
                e3 = 1.f; c3 = timeToCoef(snareDecay);
                r1 = 1.f; cr1 = timeCoef(0.0002f);
                sA.set(1500.f * t, 1.1f);
                lpA = onePoleCoef((4500.f + 4000.f * snareTone) * t);
                snareNoiseGain = 2.2f;
                break;
            case kLowTom: case kHiTom:
            {
                // Low tom glides down slowly (about 190 to 131 Hz); high tom is steady.
                const bool low = d == kLowTom;
                render = rTom; level = tomLevel;
                inc1 = (low ? 131.f : 205.f) * t * tomTune * kInvSr;
                e1 = 1.f; c1 = timeToCoef(tomDecay * (low ? 1.f : 0.93f));
                s1 = 1.f; cs1 = timeCoef(low ? 0.06f : 0.01f); sweep1 = low ? 0.45f : 0.25f;
                r1 = 1.f; cr1 = timeCoef(0.0002f);
                ph[0] = 0.5f;
                tomShape = 0.4f;
                e2 = 0.12f; c2 = timeToCoef(0.08f); lpA = onePoleCoef(3000.f);
                break;
            }
            case kClosedHat: case kOpenHat:
                render = rHat; level = hatLevel;
                for (int k = 0; k < 6; ++k) metalInc[k] = kMetalHz[k] * 1.05f * t * kInvSr;
                sA.set(6000.f * hatTone * t, 1.0f);
                sB.set(4600.f * hatTone * t, 1.3f);
                if (d == kClosedHat)
                {
                    e1 = 1.f; c1 = timeToCoef(hatClosed);
                    ++gHatChoke;
                }
                else
                {
                    e1 = e2 = 1.f; u = 0.f; ramp = 1.f / (hatOpen * kSr);
                }
                chokeTag = gHatChoke;
                break;
            case kCymbal:
                // A loud bright first ~100 ms, then a long quiet shimmer.
                render = rCymbal; level = cymLevel;
                for (int k = 0; k < 6; ++k) metalInc[k] = kMetalHz[k] * 1.05f * t * kInvSr;
                sA.set(4200.f * t, 0.8f);
                sB.set(6200.f * t, 1.1f);
                sC.set(2600.f * t, 1.3f);
                e1 = 1.f; c1 = timeToCoef(1.3f * cymDecay);
                e2 = 1.f; c2 = timeToCoef(0.25f + 0.15f * (1.f - cymTone));
                cymLo = 0.12f; cymTail = 0.13f;
                break;
            default:
                render = rNone;
                break;
        }
        return level;
    }

    void renderKick(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1 * (1.f + sweep1 * s1 + sweep2 * s2);
            if (ph[0] >= 1.f) ph[0] -= 1.f;
            const float charge = 1.f - r1;
            float s = sin2pi(ph[0]) * e1 * charge + 0.4f * charge * e2;
            float clk = 0.f;
            if (clickLeft > 0)
            {
                clk = clickAmp;
                --clickLeft;
            }
            clickLp += 0.6f * (clk - clickLp);
            s += clickLp;
            if (kickSat > 0.f) s += kickSat * (s * s - 0.5f * e1 * e1);
            out[n] = s;
            e1 *= c1; e2 *= c2; s1 *= cs1; s2 *= cs2; r1 *= cr1;
        }
        e2 = e3 = 0.f;
    }

    void renderSnare(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float bend = 1.f + sweep1 * s1;
            ph[0] += inc1 * bend; if (ph[0] >= 1.f) ph[0] -= 1.f;
            ph[1] += inc2 * bend; if (ph[1] >= 1.f) ph[1] -= 1.f;
            const float charge = 1.f - r1;
            float s = (sin2pi(ph[0]) * e1 + sin2pi(ph[1]) * e2) * charge;
            s1 *= cs1;
            if (clickLeft > 0)
            {
                s -= 0.4f; // the trigger pulse leaks through, inverted
                --clickLeft;
            }
            float bp, hp;
            svA.tick(noise(), sA.g, sA.k, sA.a1, bp, hp);
            f1 += lpA * (hp - f1);
            f2 += lpA * (f1 - f2);
            s += snareNoiseGain * snappyAmt * f2 * e3;
            out[n] = s;
            e1 *= c1; e2 *= c2; e3 *= c3; c3 *= c3k; r1 *= cr1;
        }
    }

    void renderTom(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1 * (1.f + sweep1 * s1);
            if (ph[0] >= 1.f) ph[0] -= 1.f;
            float s = sin2pi(ph[0]) * e1 * (1.f - r1);
            s += tomShape * s * std::fabs(s);
            if (tomEven > 0.f) s += tomEven * (s * s - 0.5f * e1 * e1);
            if (e2 > 1e-5f)
            {
                f1 += lpA * (noise() - f1);
                f2 += lpA * (f1 - f2);
                s += 2.f * f2 * e2;
                e2 *= c2;
            }
            out[n] = s;
            e1 *= c1; s1 *= cs1; r1 *= cr1;
        }
    }

    void renderClaves(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1; if (ph[0] >= 1.f) ph[0] -= 1.f;
            out[n] = 0.8f * sin2pi(ph[0]) * e1;
            e1 *= (n0++ < gateAt) ? c1 : 0.8f;
        }
    }

    void renderRim(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1; if (ph[0] >= 1.f) ph[0] -= 1.f;
            ph[1] += inc2; if (ph[1] >= 1.f) ph[1] -= 1.f;
            const float x = sin2pi(ph[0]) + rimMix2 * sin2pi(ph[1]);
            const float y = fastTanh(rimDrive * x) * e1;
            f1 += hpA * (y - f1);
            out[n] = 0.8f * (y - f1);
            e1 *= (n0++ < gateAt) ? c1 : 0.85f;
        }
    }

    void renderClap(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n, ++n0)
        {
            const float w = noise();
            float bp, hp, bp2, hp2;
            svA.tick(w, sA.g, sA.k, sA.a1, bp, hp);
            float s;
            if (n0 < clapTailAt)
            {
                if (n0 % clapSpace == 0) e1 = clapHand; // next hand
                s = (bp + clapAir * w) * e1;
                e1 *= c1;
            }
            else
            {
                if (n0 == clapTailAt) { e2 = 1.f; e3 = clapLong; e1 = 0.f; } // room tail
                svB.tick(w, sB.g, sB.k, sB.a1, bp2, hp2);
                if (clapAir > 0.f)
                {
                    // 909: bright short tail plus a dark long one
                    f1 += 0.16f * (bp2 - f1);
                    s = (0.6f * bp + clapAir * w) * e2 + f1 * e3;
                }
                else
                {
                    s = 0.6f * bp * e2 + bp2 * e3;
                }
                e2 *= c2; e3 *= c3;
            }
            out[n] = 1.7f * s;
        }
    }

    void renderMaracas(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float bp, hp;
            svA.tick(noise(), sA.g, sA.k, sA.a1, bp, hp);
            if (e2 > 0.f)
            {
                e1 += 1.f / (0.016f * kSr); // shake-in
                if (e1 >= 1.f) { e1 = 1.f; e2 = 0.f; }
            }
            else
            {
                e1 *= c1;
            }
            out[n] = 0.9f * hp * e1;
        }
    }

    void renderBell(float* out)
    {
        const float d1 = inc1, d2 = inc2;
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += d1; if (ph[0] >= 1.f) ph[0] -= 1.f;
            ph[1] += d2; if (ph[1] >= 1.f) ph[1] -= 1.f;
            const float sq = 0.5f * (blepSquare(ph[0], d1) + blepSquare(ph[1], d2));
            float bp, hp;
            svA.tick(sq, sA.g, sA.k, sA.a1, bp, hp);
            out[n] = 0.75f * bp * (e1 + e2);
            e1 *= c1; e2 *= c2;
        }
    }

    void renderTom909(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float bend = 1.f + sweep1 * s1;
            ph[0] += inc1 * bend; if (ph[0] >= 1.f) ph[0] -= 1.f;
            ph[1] += inc2 * bend; if (ph[1] >= 1.f) ph[1] -= 1.f;
            const float x = fastTanh(2.2f * sin2pi(ph[0])) + 0.55f * fastTanh(2.2f * sin2pi(ph[1]));
            float s = 0.6f * x * e1 * (1.f - r1);
            f1 += lpA * (noise() - f1);
            s += f1 * e2;
            out[n] = s;
            e1 *= c1; e2 *= c2; s1 *= cs1; r1 *= cr1;
        }
    }

    void renderKick909(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            ph[0] += inc1 * (1.f + sweep1 * s1);
            if (ph[0] >= 1.f) ph[0] -= 1.f;
            // louder while the pitch is still high (about -5 dB by 30 ms)
            float s = fastTanh(1.6f * sin2pi(ph[0])) * 1.08f * e1 * (0.55f + 0.45f * s1);
            f2 += lpB * (s - f2); s = f2; // the body's top end rolls off
            // attack: a short, dull noisy click in front of the body
            clickLp += lpA * (clickAmp * e2 * (0.6f * noise() + 0.4f) - clickLp);
            s += clickLp;
            out[n] = s;
            if (holdLeft > 0) --holdLeft; else e1 *= c1;
            e2 *= c2; s1 *= cs1;
        }
    }

    // Metal + noise through a high-pass, a mid band and a high band; quantized to a few bits
    // like the 909's sampled cymbals.
    void renderMetal909(float* out)
    {
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float x = metalMix * metal() + noiseMix * noise();
            float bp, hp, bpA2, hpA2, bpB, hpB;
            svC.tick(x, sC.g, sC.k, sC.a1, bp, hp);
            svA.tick(hp, sA.g, sA.k, sA.a1, bpA2, hpA2);
            svB.tick(hp, sB.g, sB.k, sB.a1, bpB, hpB);
            float y = rawMix * hp + bandA * bpA2 + bandB * hpB;
            if (quant > 0.f) y = std::round(y * quant) / quant;
            f1 += lpA * (y - f1);
            y = f1;
            // slow decay, then the end of the "sample" fades away (1 - u^2)
            u = std::min(1.f, u + ramp);
            const float end = 1.f - u * u;
            out[n] = cymGain * 0.8f * y * e1 * end;
            e1 *= c1;
            if (u >= 1.f) e1 = 0.f;
        }
        e2 = e3 = 0.f;
    }

    void renderHat909(float* out)
    {
        const bool open = drum == kOpenHat;
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float x = 0.6f * metal() + 0.5f * noise();
            float bp, hp, bp2, hp2;
            svC.tick(x, sC.g, sC.k, sC.a1, bp, hp);
            svB.tick(hp, sB.g, sB.k, sB.a1, bp2, hp2);
            float y = 0.35f * hp + hp2;
            y = std::round(y * quant) / quant;
            f1 += 0.42f * (y - f1); // top end rolls off near 7 kHz
            e3 = (open && choking) ? std::max(0.f, e3 - 1.f / (0.006f * kSr)) : 1.f;
            u = std::min(1.f, u + ramp);
            const float env = e1 * (1.f - u * u) * e3;
            if (e3 <= 0.f || u >= 1.f) e1 = 0.f;
            out[n] = hatGain * 0.55f * f1 * env;
            e1 *= c1;
        }
        e2 = e3 = 0.f;
    }

    inline float metal()
    {
        float s = 0.f;
        for (int i = 0; i < 6; ++i)
        {
            const float dt = metalInc[i];
            ph[i] += dt;
            if (ph[i] >= 1.f) ph[i] -= 1.f;
            s += blepSquare(ph[i], dt);
        }
        return s * (1.f / 6.f);
    }

    void renderHat(float* out)
    {
        const bool open = drum == kOpenHat;
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            float bp, hp, bp2, hp2;
            svA.tick(metal(), sA.g, sA.k, sA.a1, bp, hp);
            svB.tick(hp, sB.g, sB.k, sB.a1, bp2, hp2);
            float env;
            if (open)
            {
                if (choking) e3 = std::max(0.f, e3 - 1.f / (0.006f * kSr));
                else e3 = 1.f;
                // 808 open hat: holds up, then falls away faster and faster (1 - u^1.5).
                u = std::min(1.f, u + ramp);
                e1 = 1.f - u * std::sqrt(u);
                e2 += 0.03f * (e1 - e2);
                env = e2 * e3;
                if (e3 <= 0.f || (u >= 1.f && e2 < 1e-4f)) e1 = e2 = 0.f;
            }
            else
            {
                env = e1;
                e1 *= c1;
            }
            float y = hatGain * hp2 * env;
            if (open)
            {
                f1 += 0.76f * (y - f1); // open hat is a little darker at the very top
                y = f1;
            }
            out[n] = y;
        }
    }

    void renderCymbal(float* out)
    {
        const float lo = 0.2f - 0.08f * cymTone, hi = 0.7f + 0.6f * cymTone;
        for (int n = 0; n < kAudioBufferSize; ++n)
        {
            const float m = metal();
            float bpA, hpA2, bpB, hpB, bpC, hpC;
            svC.tick(m, sC.g, sC.k, sC.a1, bpC, hpC);
            svA.tick(hpC, sA.g, sA.k, sA.a1, bpA, hpA2);
            svB.tick(hpC, sB.g, sB.k, sB.a1, bpB, hpB);
            out[n] = cymGain * (cymLo * lo * bpA * e1 + hi * hpB * (e2 + cymTail * e1));
            e1 *= c1; e2 *= c2;
        }
    }

    // ---- parameters ----
    float kickLevel = 1.f, kickTune = 1.f, kickDecay = 0.9f, kickTone = 0.f, kickSweep = 0.5f;
    float snareLevel = 0.8f, snareTune = 1.f, snareTone = 0.5f, snareSnappy = 0.5f, snareDecay = 0.24f;
    int congas = 0;
    float tomLevel = 0.8f, tomTune = 1.f, tomDecay = 0.6f;
    float clapLevel = 0.8f, clapTone = 1.f, clapDecay = 0.18f, clapSpreadSec = 0.0115f;
    bool claves = false;
    float rimLevel = 0.7f, rimTune = 1.f, maracasLevel = 0.6f, maracasDecay = 0.02f;
    float hatGain = 3.f, cymGain = 3.f;
    float hatLevel = 0.7f, hatClosed = 0.13f, hatOpen = 0.36f, hatTone = 1.f;
    float cymLevel = 0.6f, cymTone = 0.5f, cymDecay = 2.2f;
    float bellLevel = 0.6f, bellTune = 1.f, bellDecay = 0.8f;
    float rideLevel = 0.6f, rideTone = 0.5f, rideDecay = 1.2f;
    float volume = 1.f, velSens = 0.5f, kitTune = 1.f, width = 0.5f;
    bool useDrive = false, useTone = false;
    float driveGain = 1.f, driveNorm = 1.f, toneCoef = 1.f;

    // ---- state ----
    Machine machine = k808;
    Render render = rNone;
    Drum drum = kKick;
    bool active = false, choking = false;
    int count = 0, minLen = 0, n0 = 0, gateAt = 0, clapSpace = 507, clapTailAt = 1267, clickLeft = 0;
    float inc1 = 0.f, inc2 = 0.f;
    std::array<float, 6> ph{}, metalInc{};
    float e1 = 0.f, e2 = 0.f, e3 = 0.f, c1 = 0.f, c2 = 0.f, c3 = 0.f;
    float s1 = 0.f, s2 = 0.f, cs1 = 0.f, cs2 = 0.f, sweep1 = 0.f, sweep2 = 0.f, r1 = 0.f, cr1 = 0.f;
    float snareNoiseGain = 2.2f, snappyAmt = 0.6f, rimDrive = 4.f, clapLong = 0.1f, metalMix = 0.5f, noiseMix = 0.5f, bandA = 1.f, bandB = 1.f, rawMix = 0.15f, tomEven = 0.f, c3k = 1.f, clapAir = 0.f, quant = 0.f, cymLo = 1.f, cymTail = 0.f;
    int holdLeft = 0;
    float u = 0.f, tomShape = 0.f, clickAmp = 0.f, clickLp = 0.f, kickSat = 0.f, ramp = 0.f;
    float f1 = 0.f, f2 = 0.f, f3 = 0.f, f4 = 0.f, lpA = 1.f, lpB = 1.f, hpA = 0.f, clapHand = 0.62f, rimMix2 = 0.9f, hatShape = 0.f;
    SvfCoef sA, sB, sC;
    Svf svA, svB, svC;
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

void Kit8SynthVoice::buildMetadata(Machine machine, Patch::Metadata& metadata)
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
    h.addParam(*P::kKickDecay, timeParam("Kick Decay", 0.9f, 0, 5), [](V& v, X x) { v.kickDecay = std::max(0.05f, *x); });
    h.addParam(*P::kKickTone, percentParam("Kick Tone", 0.f), [](V& v, X x) { v.kickTone = pct(x); });
    h.addParam(*P::kKickSweep, percentParam("Sweep", 0.5f), [](V& v, X x) { v.kickSweep = pct(x); });
    // Snare
    h.addParam(*P::kSnareLevel, percentParam("Snare Level", 0.8f), [](V& v, X x) { v.snareLevel = lvl(x); });
    h.addParam(*P::kSnareTune, tuneParam("Snare Tune"), [](V& v, X x) { v.snareTune = semis(x); });
    h.addParam(*P::kSnareTone, percentParam("Tone", 0.5f), [](V& v, X x) { v.snareTone = pct(x); });
    h.addParam(*P::kSnareSnappy, percentParam("Snappy", 0.5f), [](V& v, X x) { v.snareSnappy = pct(x); v.snappyAmt = std::pow(v.snareSnappy, 0.7f); });
    h.addParam(*P::kSnareDecay, timeParam("Snare Decay", 0.24f, 0, 2), [](V& v, X x) { v.snareDecay = std::max(0.03f, *x); });
    // Toms / congas
    h.addParam(*P::kTomMode, enumParam("Type", kTomModeNames, 0), [](V& v, X x) { v.congas = enumIdx(x, 1); });
    h.addParam(*P::kTomLevel, percentParam("Tom Level", 0.8f), [](V& v, X x) { v.tomLevel = lvl(x); });
    h.addParam(*P::kTomTune, tuneParam("Tom Tune"), [](V& v, X x) { v.tomTune = semis(x); });
    h.addParam(*P::kTomDecay, timeParam("Tom Decay", 0.6f, 0, 3), [](V& v, X x) { v.tomDecay = std::max(0.04f, *x); });
    // Clap
    h.addParam(*P::kClapLevel, percentParam("Clap Level", 0.8f), [](V& v, X x) { v.clapLevel = lvl(x); });
    h.addParam(*P::kClapTone, tuneParam("Clap Tone"), [](V& v, X x) { v.clapTone = semis(x); });
    h.addParam(*P::kClapDecay, timeParam("Clap Decay", 0.18f, 0, 2), [](V& v, X x) { v.clapDecay = std::max(0.03f, *x); });
    h.addParam(*P::kClapSpread, percentParam("Spread", 0.5f),
               [](V& v, X x) { v.clapSpreadSec = 0.006f + 0.011f * pct(x); });
    // Rim / claves + maracas
    h.addParam(*P::kRimMode, enumParam("Rim Type", kRimModeNames, 0), [](V& v, X x) { v.claves = enumIdx(x, 1) == 1; });
    h.addParam(*P::kRimLevel, percentParam("Rim Level", 0.7f), [](V& v, X x) { v.rimLevel = lvl(x); });
    h.addParam(*P::kRimTune, tuneParam("Rim Tune"), [](V& v, X x) { v.rimTune = semis(x); });
    h.addParam(*P::kMaracasLevel, percentParam("Maracas", 0.6f), [](V& v, X x) { v.maracasLevel = lvl(x); });
    h.addParam(*P::kMaracasDecay, timeParam("Mrc Decay", 0.02f, 0, 1), [](V& v, X x) { v.maracasDecay = std::max(0.005f, *x); });
    // Hats
    h.addParam(*P::kHatLevel, percentParam("Hat Level", 0.7f), [](V& v, X x) { v.hatLevel = lvl(x); });
    h.addParam(*P::kHatClosed, timeParam("Closed", 0.13f, 0, 1), [](V& v, X x) { v.hatClosed = std::max(0.01f, *x); });
    h.addParam(*P::kHatOpen, timeParam("Open", 0.36f, 0, 4), [](V& v, X x) { v.hatOpen = std::max(0.05f, *x); });
    h.addParam(*P::kHatTone, tuneParam("Hat Tone"), [](V& v, X x) { v.hatTone = semis(x); });
    // Cymbal
    h.addParam(*P::kCymLevel, percentParam("Cym Level", 0.6f), [](V& v, X x) { v.cymLevel = lvl(x); });
    h.addParam(*P::kCymTone, percentParam("Cym Tone", 0.5f), [](V& v, X x) { v.cymTone = pct(x); });
    h.addParam(*P::kCymDecay, timeParam("Cym Decay", 2.2f, 0, 6), [](V& v, X x) { v.cymDecay = std::max(0.1f, *x); });
    // Cowbell
    h.addParam(*P::kBellLevel, percentParam("Bell Level", 0.6f), [](V& v, X x) { v.bellLevel = lvl(x); });
    h.addParam(*P::kBellTune, tuneParam("Bell Tune"), [](V& v, X x) { v.bellTune = semis(x); });
    h.addParam(*P::kBellDecay, timeParam("Bell Decay", 0.8f, 0, 3), [](V& v, X x) { v.bellDecay = std::max(0.03f, *x); });
    // Ride (909)
    h.addParam(*P::kRideLevel, percentParam("Ride Level", 0.6f), [](V& v, X x) { v.rideLevel = lvl(x); });
    h.addParam(*P::kRideTone, percentParam("Ride Tone", 0.5f), [](V& v, X x) { v.rideTone = pct(x); });
    h.addParam(*P::kRideDecay, timeParam("Ride Decay", 1.2f, 0, 5), [](V& v, X x) { v.rideDecay = std::max(0.1f, *x); });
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
    auto sec = [](const char* name, const char* shortName, std::vector<E> els)
    { return Patch::Metadata::EditorLayout::EditorSection{ .name = name, .shortName = shortName, .elements = std::move(els) }; };
    auto setDef = [&](P id, float v) { metadata.params[*id].defaultValue = v; };
    if (machine == k909)
    {
        // Measured 909 decays and pitch fall.
        setDef(P::kKickDecay, 0.3f); setDef(P::kKickSweep, 0.3f); setDef(P::kKickTone, 0.5f);
        setDef(P::kSnareDecay, 0.34f); setDef(P::kSnareTone, 0.5f); setDef(P::kSnareSnappy, 0.6f);
        setDef(P::kTomDecay, 0.9f); setDef(P::kClapDecay, 0.12f); setDef(P::kClapSpread, 0.6f);
        setDef(P::kRimLevel, 0.6f);
        setDef(P::kHatClosed, 0.09f); setDef(P::kHatOpen, 0.45f);
        setDef(P::kCymDecay, 1.1f); setDef(P::kCymTone, 0.5f); setDef(P::kCymLevel, 0.55f);
        setDef(P::kRideDecay, 1.0f);
        metadata.layoutFlat = Patch::Metadata::EditorLayout{
            .sections = {
              sec("Kick", "Kick", range(P::kKickLevel, P::kKickSweep)),
              sec("Snare", "Snare", range(P::kSnareLevel, P::kSnareDecay)),
              sec("Toms", "Toms", range(P::kTomLevel, P::kTomDecay)),
              sec("Clap", "Clap", range(P::kClapLevel, P::kClapSpread)),
              sec("Rim", "Rim", range(P::kRimLevel, P::kRimTune)),
              sec("Hats", "Hats", range(P::kHatLevel, P::kHatTone)),
              sec("Crash", "Crash", range(P::kCymLevel, P::kCymDecay)),
              sec("Ride", "Ride", range(P::kRideLevel, P::kRideDecay)),
              sec("Kit", "Kit", range(P::kVolume, P::kTune)),
            },
        };
    }
    else if (machine == k606)
    {
        setDef(P::kKickDecay, 0.25f); setDef(P::kKickSweep, 0.3f); setDef(P::kKickTone, 0.2f);
        setDef(P::kSnareDecay, 0.19f); setDef(P::kSnareTone, 0.4f);
        setDef(P::kTomDecay, 0.28f);
        setDef(P::kHatClosed, 0.12f); setDef(P::kHatOpen, 0.48f);
        setDef(P::kCymDecay, 1.4f);
        metadata.layoutFlat = Patch::Metadata::EditorLayout{
            .sections = {
              sec("Kick", "Kick", range(P::kKickLevel, P::kKickSweep)),
              sec("Snare", "Snare", range(P::kSnareLevel, P::kSnareDecay)),
              sec("Toms", "Toms", range(P::kTomLevel, P::kTomDecay)),
              sec("Hats", "Hats", range(P::kHatLevel, P::kHatTone)),
              sec("Cymbal", "Cymbal", range(P::kCymLevel, P::kCymDecay)),
              sec("Kit", "Kit", range(P::kVolume, P::kTune)),
            },
        };
    }
    else
    {
        metadata.layoutFlat = Patch::Metadata::EditorLayout{
            .sections = {
              sec("Kick", "Kick", range(P::kKickLevel, P::kKickSweep)),
              sec("Snare", "Snare", range(P::kSnareLevel, P::kSnareDecay)),
              sec("Toms", "Toms", range(P::kTomMode, P::kTomDecay)),
              sec("Clap", "Clap", range(P::kClapLevel, P::kClapSpread)),
              sec("Rim / Maracas", "Rim/Mrc", range(P::kRimMode, P::kMaracasDecay)),
              sec("Hats", "Hats", range(P::kHatLevel, P::kHatTone)),
              sec("Cymbal", "Cymbal", range(P::kCymLevel, P::kCymDecay)),
              sec("Cowbell", "Cowbell", range(P::kBellLevel, P::kBellDecay)),
              sec("Kit", "Kit", range(P::kVolume, P::kTune)),
            },
        };
    }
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

    metadata.instrumentTypeId = machine == k909 ? kKit9SynthTypeId : machine == k606 ? kKit6SynthTypeId : kKit8SynthTypeId;
    metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
}

} // namespace

namespace
{
using P = K8ParamId;
#define SV(id, v) EnginePresetValue{ *P::id, static_cast<float>(v) }
// Defaults = the classic kit: medium kick, bright snappy snare, toms, short closed hat.
constexpr EnginePresetValue kClassic[] = { SV(kWidth, 0.5) };
constexpr EnginePresetValue kLongBoom[] = { SV(kKickDecay, 3.0), SV(kKickTune, -2), SV(kKickTone, 0.2), SV(kKickSweep, 0.45), SV(kDrive, 0.15) };
constexpr EnginePresetValue kTightElectro[] = { SV(kKickDecay, 0.35), SV(kKickTone, 0.7), SV(kSnareTone, 0.6), SV(kSnareSnappy, 0.8), SV(kSnareDecay, 0.15), SV(kHatClosed, 0.035), SV(kHatTone, 2) };
constexpr EnginePresetValue kHipHopDusty[] = { SV(kKickDecay, 1.4), SV(kKickTune, -1), SV(kSnareTune, -2), SV(kSnareSnappy, 0.45), SV(kTone, 0.55), SV(kDrive, 0.25), SV(kHatTone, -2), SV(kWidth, 0.3) };
constexpr EnginePresetValue kMiamiBass[] = { SV(kKickDecay, 4.0), SV(kKickTune, -3), SV(kKickSweep, 0.55), SV(kKickTone, 0.5), SV(kSnareTone, 0.7), SV(kSnareDecay, 0.18), SV(kHatClosed, 0.04) };
constexpr EnginePresetValue kTrapSub[] = { SV(kKickDecay, 4.5), SV(kKickTune, -5), SV(kKickSweep, 0.6), SV(kKickTone, 0.55), SV(kDrive, 0.35), SV(kClapDecay, 0.45), SV(kHatClosed, 0.03), SV(kHatTone, 3) };
constexpr EnginePresetValue kHouseKit[] = { SV(kKickDecay, 0.5), SV(kKickTone, 0.6), SV(kKickTune, 1), SV(kClapLevel, 1.0), SV(kClapDecay, 0.35), SV(kHatOpen, 0.35), SV(kHatTone, 1) };
constexpr EnginePresetValue kAcidKit[] = { SV(kKickDecay, 0.55), SV(kKickTone, 0.65), SV(kDrive, 0.3), SV(kSnareSnappy, 0.75), SV(kHatClosed, 0.05), SV(kHatOpen, 0.4), SV(kCymDecay, 2.2) };
constexpr EnginePresetValue kLoFiTape[] = { SV(kTone, 0.4), SV(kDrive, 0.3), SV(kKickDecay, 0.9), SV(kSnareTune, -1), SV(kHatTone, -3), SV(kCymTone, 0.3), SV(kWidth, 0.2) };
constexpr EnginePresetValue kCongaJam[] = { SV(kTomMode, 1), SV(kTomDecay, 0.6), SV(kTomLevel, 0.9), SV(kRimMode, 1), SV(kMaracasLevel, 0.8), SV(kBellLevel, 0.7), SV(kWidth, 0.8) };
constexpr EnginePresetValue kDeepToms[] = { SV(kTomDecay, 1.4), SV(kTomTune, -4), SV(kTomLevel, 1.0), SV(kKickDecay, 1.2), SV(kKickTune, -2) };
constexpr EnginePresetValue kSynthPopKit[] = { SV(kSnareTone, 0.65), SV(kSnareSnappy, 0.7), SV(kSnareDecay, 0.3), SV(kTomDecay, 0.7), SV(kTomTune, 2), SV(kClapDecay, 0.4), SV(kWidth, 0.7) };
constexpr EnginePresetValue kMinimalClick[] = { SV(kKickDecay, 0.25), SV(kKickTone, 0.9), SV(kKickTune, 3), SV(kSnareDecay, 0.1), SV(kHatClosed, 0.02), SV(kHatTone, 4), SV(kRimTune, 3) };
constexpr EnginePresetValue kDistorted[] = { SV(kDrive, 0.85), SV(kKickDecay, 1.0), SV(kSnareSnappy, 0.8), SV(kHatLevel, 0.6), SV(kTone, 0.75) };
constexpr EnginePresetValue kBoomBap[] = { SV(kKickDecay, 0.8), SV(kKickTune, -1), SV(kKickTone, 0.5), SV(kSnareTune, -3), SV(kSnareTone, 0.3), SV(kSnareDecay, 0.3), SV(kTone, 0.6), SV(kDrive, 0.2) };
constexpr EnginePresetValue kDetroit[] = { SV(kKickDecay, 0.6), SV(kKickTone, 0.55), SV(kClapSpread, 0.7), SV(kClapDecay, 0.4), SV(kHatOpen, 0.3), SV(kCymDecay, 2.5), SV(kBellLevel, 0.7) };
constexpr EnginePresetValue kHighTuned[] = { SV(kTune, 5), SV(kKickDecay, 0.4), SV(kSnareDecay, 0.15), SV(kTomDecay, 0.35) };
constexpr EnginePresetValue kLowTuned[] = { SV(kTune, -5), SV(kKickDecay, 1.2), SV(kSnareDecay, 0.3), SV(kTomDecay, 0.7), SV(kHatClosed, 0.08) };
constexpr EnginePresetValue kWideStereo[] = { SV(kWidth, 1.0), SV(kTomDecay, 0.6), SV(kHatOpen, 0.6), SV(kCymDecay, 2.0) };
constexpr EnginePresetValue kMonoClub[] = { SV(kWidth, 0.0), SV(kKickDecay, 0.6), SV(kKickTone, 0.7), SV(kDrive, 0.2) };
constexpr EnginePresetValue kSoftBrush[] = { SV(kSnareSnappy, 0.9), SV(kSnareTone, 0.15), SV(kSnareDecay, 0.45), SV(kSnareLevel, 0.6), SV(kTone, 0.5), SV(kHatTone, -4), SV(kKickTone, 0.15) };
constexpr EnginePresetValue kCrispSnap[] = { SV(kSnareTone, 0.8), SV(kSnareSnappy, 0.85), SV(kSnareDecay, 0.12), SV(kSnareTune, 2), SV(kClapSpread, 0.3), SV(kClapDecay, 0.18) };
constexpr EnginePresetValue kGatedClap[] = { SV(kClapLevel, 1.0), SV(kClapDecay, 0.8), SV(kClapSpread, 0.8), SV(kClapTone, -2), SV(kDrive, 0.2) };
constexpr EnginePresetValue kCowbellMore[] = { SV(kBellLevel, 1.0), SV(kBellDecay, 0.6), SV(kBellTune, 0), SV(kWidth, 0.6) };
constexpr EnginePresetValue kLatinPerc[] = { SV(kTomMode, 1), SV(kTomTune, 2), SV(kRimMode, 1), SV(kRimTune, -2), SV(kMaracasDecay, 0.12), SV(kBellTune, 2), SV(kWidth, 0.9) };
constexpr EnginePresetValue kMetalHats[] = { SV(kHatTone, -2), SV(kHatOpen, 1.0), SV(kHatLevel, 0.85), SV(kCymTone, 0.8), SV(kCymDecay, 3.0) };
constexpr EnginePresetValue kSizzle[] = { SV(kHatTone, 5), SV(kHatClosed, 0.09), SV(kHatOpen, 0.8), SV(kCymTone, 1.0), SV(kCymDecay, 4.0) };
constexpr EnginePresetValue kDubKit[] = { SV(kKickDecay, 2.0), SV(kKickTune, -2), SV(kSnareTune, -4), SV(kSnareDecay, 0.4), SV(kRimLevel, 0.9), SV(kTone, 0.45), SV(kWidth, 0.6) };
constexpr EnginePresetValue kBreakbeat[] = { SV(kKickDecay, 0.45), SV(kKickTone, 0.6), SV(kSnareTone, 0.55), SV(kSnareSnappy, 0.7), SV(kSnareDecay, 0.2), SV(kDrive, 0.4), SV(kTone, 0.7) };
constexpr EnginePresetValue kIndustrial[] = { SV(kDrive, 1.0), SV(kKickTune, -3), SV(kKickDecay, 0.9), SV(kSnareSnappy, 1.0), SV(kSnareDecay, 0.35), SV(kClapTone, 3), SV(kHatTone, -5) };
constexpr EnginePresetValue kVintageWarm[] = { SV(kTone, 0.6), SV(kDrive, 0.1), SV(kHatTone, -1), SV(kCymTone, 0.35), SV(kVelocity, 0.7) };
constexpr EnginePresetValue kHardAccent[] = { SV(kVelocity, 1.0), SV(kKickTone, 0.6), SV(kSnareSnappy, 0.7) };
constexpr EnginePresetValue kSubKick[] = { SV(kKickDecay, 5.0), SV(kKickTune, -7), SV(kKickTone, 0.1), SV(kKickSweep, 0.2), SV(kKickLevel, 1.2) };
constexpr EnginePresetValue kPingKit[] = { SV(kTune, 7), SV(kKickDecay, 0.3), SV(kKickSweep, 0.6), SV(kTomDecay, 0.25), SV(kBellDecay, 0.2), SV(kRimTune, 5), SV(kSnareDecay, 0.1) };
#define PRESET(name, arr) EnginePreset{ name, arr, static_cast<int>(std::size(arr)) }
constexpr EnginePreset kKit8Presets[] = {
    PRESET("808 Classic", kClassic),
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
constexpr EnginePresetValue kK9_0[] = { SV(kWidth, 0.5) };
constexpr EnginePresetValue kK9_1[] = { SV(kKickDecay, 0.6), SV(kKickTone, 0.7), SV(kKickSweep, 0.2), SV(kDrive, 0.2), SV(kHatClosed, 0.06), SV(kHatOpen, 0.35) };
constexpr EnginePresetValue kK9_2[] = { SV(kKickDecay, 0.5), SV(kClapLevel, 1.0), SV(kClapDecay, 0.4), SV(kHatOpen, 0.4), SV(kRideLevel, 0.7) };
constexpr EnginePresetValue kK9_3[] = { SV(kKickDecay, 0.8), SV(kKickTone, 0.9), SV(kDrive, 0.6), SV(kKickTune, -1), SV(kSnareSnappy, 0.8), SV(kHatClosed, 0.05) };
constexpr EnginePresetValue kK9_4[] = { SV(kKickDecay, 1.2), SV(kKickTune, -2), SV(kKickSweep, 0.6), SV(kDrive, 1.0), SV(kKickTone, 1.0) };
constexpr EnginePresetValue kK9_5[] = { SV(kKickDecay, 0.35), SV(kSnareTune, 2), SV(kSnareDecay, 0.2), SV(kRimLevel, 0.9), SV(kHatClosed, 0.07), SV(kWidth, 0.7) };
constexpr EnginePresetValue kK9_6[] = { SV(kKickDecay, 1.4), SV(kKickTune, -4), SV(kKickSweep, 0.4), SV(kKickTone, 0.2) };
constexpr EnginePresetValue kK9_7[] = { SV(kKickDecay, 0.2), SV(kKickTone, 0.8), SV(kSnareDecay, 0.15), SV(kTomDecay, 0.3), SV(kHatClosed, 0.04) };
constexpr EnginePresetValue kK9_8[] = { SV(kKickDecay, 0.9), SV(kKickSweep, 0.5), SV(kClapDecay, 0.6), SV(kClapSpread, 0.8), SV(kCymDecay, 2.5), SV(kWidth, 0.9) };
constexpr EnginePresetValue kK9_9[] = { SV(kKickDecay, 0.5), SV(kDrive, 0.3), SV(kHatClosed, 0.06), SV(kHatOpen, 0.3), SV(kRideDecay, 0.9) };
constexpr EnginePresetValue kK9_10[] = { SV(kSnareTone, 0.8), SV(kSnareSnappy, 0.9), SV(kSnareDecay, 0.18), SV(kSnareTune, 1) };
constexpr EnginePresetValue kK9_11[] = { SV(kSnareTone, 0.25), SV(kSnareSnappy, 0.5), SV(kSnareDecay, 0.4), SV(kSnareTune, -2), SV(kDrive, 0.2) };
constexpr EnginePresetValue kK9_12[] = { SV(kTomDecay, 0.8), SV(kTomLevel, 1.0), SV(kTomTune, -1), SV(kWidth, 0.9) };
constexpr EnginePresetValue kK9_13[] = { SV(kTomTune, 5), SV(kTomDecay, 0.35), SV(kRimTune, 3) };
constexpr EnginePresetValue kK9_14[] = { SV(kClapLevel, 1.0), SV(kClapDecay, 0.5), SV(kClapSpread, 0.9), SV(kClapTone, -1) };
constexpr EnginePresetValue kK9_15[] = { SV(kRideLevel, 0.9), SV(kRideDecay, 2.0), SV(kRideTone, 0.7), SV(kCymDecay, 2.5) };
constexpr EnginePresetValue kK9_16[] = { SV(kHatTone, -3), SV(kCymTone, 0.2), SV(kRideTone, 0.2), SV(kTone, 0.6) };
constexpr EnginePresetValue kK9_17[] = { SV(kHatTone, 3), SV(kCymTone, 0.9), SV(kRideTone, 0.9), SV(kHatLevel, 0.8) };
constexpr EnginePresetValue kK9_18[] = { SV(kHatOpen, 0.8), SV(kHatLevel, 0.85), SV(kKickDecay, 0.4), SV(kClapDecay, 0.35) };
constexpr EnginePresetValue kK9_19[] = { SV(kHatClosed, 0.03), SV(kHatOpen, 0.2), SV(kHatTone, 1) };
constexpr EnginePresetValue kK9_20[] = { SV(kTone, 0.45), SV(kDrive, 0.25), SV(kHatTone, -2), SV(kWidth, 0.3) };
constexpr EnginePresetValue kK9_21[] = { SV(kDrive, 0.9), SV(kKickTune, -3), SV(kSnareSnappy, 1.0), SV(kClapTone, 3), SV(kHatTone, -4) };
constexpr EnginePresetValue kK9_22[] = { SV(kKickDecay, 0.4), SV(kKickTone, 0.7), SV(kSnareTone, 0.6), SV(kSnareDecay, 0.22), SV(kDrive, 0.35), SV(kTone, 0.75) };
constexpr EnginePresetValue kK9_23[] = { SV(kKickDecay, 0.7), SV(kKickSweep, 0.7), SV(kSnareSnappy, 0.75), SV(kHatClosed, 0.05), SV(kWidth, 0.8) };
constexpr EnginePresetValue kK9_24[] = { SV(kKickDecay, 0.55), SV(kKickTone, 0.85), SV(kKickSweep, 0.35), SV(kKickTune, 1), SV(kHatOpen, 0.3) };
constexpr EnginePresetValue kK9_25[] = { SV(kKickDecay, 0.25), SV(kKickTune, 2), SV(kRimLevel, 0.9), SV(kHatClosed, 0.04), SV(kHatLevel, 0.5) };
constexpr EnginePresetValue kK9_26[] = { SV(kTune, -4), SV(kKickDecay, 0.7), SV(kSnareDecay, 0.35) };
constexpr EnginePresetValue kK9_27[] = { SV(kTune, 4), SV(kKickDecay, 0.3), SV(kSnareDecay, 0.2) };
constexpr EnginePresetValue kK9_28[] = { SV(kWidth, 1.0), SV(kCymDecay, 2.0), SV(kRideDecay, 1.6) };
constexpr EnginePresetValue kK9_29[] = { SV(kWidth, 0.0), SV(kKickTone, 0.6), SV(kDrive, 0.15) };
constexpr EnginePresetValue kK9_30[] = { SV(kVelocity, 1.0), SV(kKickTone, 0.7), SV(kSnareSnappy, 0.7) };
constexpr EnginePresetValue kK9_31[] = { SV(kVelocity, 0.8), SV(kKickTone, 0.2), SV(kSnareTone, 0.3), SV(kTone, 0.6) };
constexpr EnginePresetValue kK9_32[] = { SV(kCymDecay, 4.0), SV(kCymLevel, 0.7), SV(kCymTone, 0.6) };
constexpr EnginePresetValue kK9_33[] = { SV(kKickDecay, 0.7), SV(kDrive, 0.45), SV(kClapDecay, 0.7), SV(kTone, 0.7), SV(kHatOpen, 0.6) };
constexpr EnginePreset kK9Presets[] = {
    PRESET("909 Classic", kK9_0),
    PRESET("Techno Floor", kK9_1),
    PRESET("House Groove", kK9_2),
    PRESET("Hard Techno", kK9_3),
    PRESET("Gabber Boom", kK9_4),
    PRESET("Garage Shuffle", kK9_5),
    PRESET("Deep Sub 909", kK9_6),
    PRESET("Punchy Short", kK9_7),
    PRESET("Big Room", kK9_8),
    PRESET("Acid Night", kK9_9),
    PRESET("Snare Roll", kK9_10),
    PRESET("Fat Snare", kK9_11),
    PRESET("Tom Fills", kK9_12),
    PRESET("High Toms", kK9_13),
    PRESET("Clap Stack", kK9_14),
    PRESET("Ride Out", kK9_15),
    PRESET("Dark Metals", kK9_16),
    PRESET("Bright Metals", kK9_17),
    PRESET("Open Hat Disco", kK9_18),
    PRESET("Tight Hats", kK9_19),
    PRESET("Lo-Fi 909", kK9_20),
    PRESET("Industrial 909", kK9_21),
    PRESET("Breaks 909", kK9_22),
    PRESET("Electro 909", kK9_23),
    PRESET("Trance Kick", kK9_24),
    PRESET("Minimal 909", kK9_25),
    PRESET("Low Tuned 909", kK9_26),
    PRESET("High Tuned 909", kK9_27),
    PRESET("Wide 909", kK9_28),
    PRESET("Mono 909", kK9_29),
    PRESET("Hard Accent 909", kK9_30),
    PRESET("Soft Touch", kK9_31),
    PRESET("Long Crash", kK9_32),
    PRESET("Warehouse", kK9_33),
};
constexpr EnginePresetValue kK6_0[] = { SV(kWidth, 0.5) };
constexpr EnginePresetValue kK6_1[] = { SV(kKickDecay, 0.3), SV(kSnareSnappy, 0.7), SV(kHatClosed, 0.06) };
constexpr EnginePresetValue kK6_2[] = { SV(kKickDecay, 0.35), SV(kSnareDecay, 0.25), SV(kTomDecay, 0.4), SV(kWidth, 0.7) };
constexpr EnginePresetValue kK6_3[] = { SV(kKickDecay, 0.25), SV(kDrive, 0.35), SV(kHatClosed, 0.05), SV(kHatOpen, 0.35) };
constexpr EnginePresetValue kK6_4[] = { SV(kKickDecay, 0.8), SV(kKickTune, -3), SV(kKickSweep, 0.6) };
constexpr EnginePresetValue kK6_5[] = { SV(kKickDecay, 0.12), SV(kKickTone, 0.8), SV(kKickTune, 3) };
constexpr EnginePresetValue kK6_6[] = { SV(kSnareSnappy, 0.9), SV(kSnareTone, 0.7), SV(kSnareDecay, 0.15) };
constexpr EnginePresetValue kK6_7[] = { SV(kSnareSnappy, 0.3), SV(kSnareTone, 0.2), SV(kSnareDecay, 0.3), SV(kSnareTune, -2) };
constexpr EnginePresetValue kK6_8[] = { SV(kTomDecay, 0.6), SV(kTomTune, -4), SV(kTomLevel, 1.0) };
constexpr EnginePresetValue kK6_9[] = { SV(kTomDecay, 0.2), SV(kTomTune, 5) };
constexpr EnginePresetValue kK6_10[] = { SV(kHatClosed, 0.04), SV(kHatOpen, 0.3), SV(kHatLevel, 0.85) };
constexpr EnginePresetValue kK6_11[] = { SV(kHatOpen, 1.0), SV(kCymDecay, 2.0) };
constexpr EnginePresetValue kK6_12[] = { SV(kHatTone, 3), SV(kCymTone, 0.9) };
constexpr EnginePresetValue kK6_13[] = { SV(kHatTone, -3), SV(kCymTone, 0.2), SV(kTone, 0.7) };
constexpr EnginePresetValue kK6_14[] = { SV(kTone, 0.4), SV(kDrive, 0.3), SV(kWidth, 0.2) };
constexpr EnginePresetValue kK6_15[] = { SV(kDrive, 0.8), SV(kKickDecay, 0.3), SV(kSnareSnappy, 0.8) };
constexpr EnginePresetValue kK6_16[] = { SV(kKickDecay, 0.15), SV(kHatClosed, 0.03), SV(kHatLevel, 0.6), SV(kSnareLevel, 0.6) };
constexpr EnginePresetValue kK6_17[] = { SV(kWidth, 1.0), SV(kTomDecay, 0.4), SV(kCymDecay, 1.6) };
constexpr EnginePresetValue kK6_18[] = { SV(kWidth, 0.0) };
constexpr EnginePresetValue kK6_19[] = { SV(kTune, 5), SV(kKickDecay, 0.15) };
constexpr EnginePresetValue kK6_20[] = { SV(kTune, -5), SV(kKickDecay, 0.35), SV(kTomDecay, 0.4) };
constexpr EnginePresetValue kK6_21[] = { SV(kTune, 7), SV(kKickDecay, 0.1), SV(kSnareDecay, 0.1), SV(kHatClosed, 0.03) };
constexpr EnginePresetValue kK6_22[] = { SV(kVelocity, 0.8), SV(kTone, 0.55), SV(kKickTone, 0.0) };
constexpr EnginePresetValue kK6_23[] = { SV(kVelocity, 1.0), SV(kKickTone, 0.6), SV(kSnareSnappy, 0.7) };
constexpr EnginePresetValue kK6_24[] = { SV(kKickDecay, 1.2), SV(kKickTune, -6), SV(kKickSweep, 0.2), SV(kKickLevel, 1.2) };
constexpr EnginePresetValue kK6_25[] = { SV(kSnareSnappy, 1.0), SV(kSnareTone, 1.0), SV(kSnareDecay, 0.4), SV(kHatTone, 2) };
constexpr EnginePresetValue kK6_26[] = { SV(kKickDecay, 0.4), SV(kSnareDecay, 0.35), SV(kTone, 0.6), SV(kCymDecay, 1.8), SV(kWidth, 0.6) };
constexpr EnginePresetValue kK6_27[] = { SV(kKickTone, 0.9), SV(kKickTune, 4), SV(kTomTune, 7), SV(kTomDecay, 0.15), SV(kHatClosed, 0.02) };
constexpr EnginePresetValue kK6_28[] = { SV(kKickDecay, 0.6), SV(kSnareTune, -3), SV(kSnareDecay, 0.35), SV(kTone, 0.5), SV(kWidth, 0.7) };
constexpr EnginePresetValue kK6_29[] = { SV(kKickDecay, 0.3), SV(kDrive, 0.4), SV(kSnareSnappy, 0.75), SV(kTone, 0.75) };
constexpr EnginePresetValue kK6_30[] = { SV(kCymDecay, 3.0), SV(kCymLevel, 0.8), SV(kCymTone, 0.6) };
constexpr EnginePresetValue kK6_31[] = { SV(kTone, 0.65), SV(kDrive, 0.1), SV(kHatTone, -1) };
constexpr EnginePresetValue kK6_32[] = { SV(kDrive, 1.0), SV(kKickTune, -3), SV(kSnareSnappy, 1.0), SV(kHatTone, -4) };
constexpr EnginePresetValue kK6_33[] = { SV(kKickDecay, 0.25), SV(kSnareDecay, 0.17), SV(kTomDecay, 0.25), SV(kHatClosed, 0.08), SV(kWidth, 0.4) };
constexpr EnginePreset kK6Presets[] = {
    PRESET("606 Classic", kK6_0),
    PRESET("Tiny Electro", kK6_1),
    PRESET("Synth Pop 606", kK6_2),
    PRESET("Acid Box", kK6_3),
    PRESET("Boom 606", kK6_4),
    PRESET("Click Kick", kK6_5),
    PRESET("Snappy 606", kK6_6),
    PRESET("Body Snare", kK6_7),
    PRESET("Deep Toms 606", kK6_8),
    PRESET("Tom Ping", kK6_9),
    PRESET("Hat Machine", kK6_10),
    PRESET("Long Open", kK6_11),
    PRESET("Bright Hats", kK6_12),
    PRESET("Dark Hats", kK6_13),
    PRESET("Lo-Fi 606", kK6_14),
    PRESET("Crunch 606", kK6_15),
    PRESET("Minimal 606", kK6_16),
    PRESET("Wide 606", kK6_17),
    PRESET("Mono 606", kK6_18),
    PRESET("High Tuned 606", kK6_19),
    PRESET("Low Tuned 606", kK6_20),
    PRESET("Chip Beat", kK6_21),
    PRESET("Soft 606", kK6_22),
    PRESET("Hard Accent 606", kK6_23),
    PRESET("Sub 606", kK6_24),
    PRESET("Rattle", kK6_25),
    PRESET("Cold Wave", kK6_26),
    PRESET("Bleep Kit", kK6_27),
    PRESET("Dub 606", kK6_28),
    PRESET("Breakbeat 606", kK6_29),
    PRESET("Crash Ride", kK6_30),
    PRESET("Vintage 606", kK6_31),
    PRESET("Industrial 606", kK6_32),
    PRESET("Pocket Kit", kK6_33),
};
#undef PRESET
#undef SV
} // namespace

std::span<const EnginePreset> kit8Presets() { return kKit8Presets; }
std::span<const EnginePreset> kit9Presets() { return kK9Presets; }
std::span<const EnginePreset> kit6Presets() { return kK6Presets; }

namespace
{
template<Machine M>
std::unique_ptr<InstrumentType> createKit(const char* name)
{
    return std::make_unique<InstrumentType>(
      InstrumentType{ .name = name,
                      .createMetadata = &Kit8SynthVoice::createMetadataFor<M>,
                      .createVoice = [](int voiceIdx) -> std::unique_ptr<InstrumentVoice>
                      { return std::make_unique<Kit8SynthVoice>(voiceIdx, M); } });
}
} // namespace

std::unique_ptr<InstrumentType> createKit8Synth() { return createKit<k808>("808"); }
std::unique_ptr<InstrumentType> createKit9Synth() { return createKit<k909>("909"); }
std::unique_ptr<InstrumentType> createKit6Synth() { return createKit<k606>("606"); }

} // namespace polysynth

#endif // FEATURE_SYNTH
