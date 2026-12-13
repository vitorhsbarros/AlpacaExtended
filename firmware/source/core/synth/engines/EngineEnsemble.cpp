// Snake Leg: string-machine ensemble and phaser for STRG (original design).
//
// Ensemble: one delay line per instrument read by three taps. Each tap's delay is swept by a
// slow and a fast sine, the three taps 120 degrees apart, which gives the dense, never-still
// shimmer of 70s string machines. Left = tap 1 + half of tap 2, right = tap 3 + half of tap 2.
// A one-pole low-pass on the wet signal stands in for the darkening of bucket-brigade delays.
// Phaser: 4 or 8 first-order all-pass stages per side with feedback, the two sides swept
// 90 degrees apart.
// Delay memory is a small SDRAM pool keyed by the instrument's Patch, as in EngineChorus.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "EngineEnsemble.h"
#include "EngineDsp.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__arm__) && __has_include(<cr_section_macros.h>)
#include <cr_section_macros.h>
#define ENGINE_ENS_RAM __NOINIT(EXTERNAL_RAM)
#else
#define ENGINE_ENS_RAM
#endif

namespace polysynth::engines
{
namespace
{
struct EnsMode
{
    float slowHz, slowMs, fastHz, fastMs, centreMs;
};
constexpr EnsMode kEnsModes[4] = {
    { 0.f, 0.f, 0.f, 0.f, 0.f },          // Off
    { 0.6f, 1.6f, 6.3f, 0.22f, 6.5f },    // Classic
    { 0.38f, 2.4f, 5.1f, 0.16f, 8.5f },   // Wide: slower, deeper sweep, more stereo
    { 0.85f, 3.0f, 7.4f, 0.32f, 10.f },   // Deep: thick, seasick
};
constexpr int kSlots = 4;            // instruments with the ensemble on at the same time
constexpr int kLen = 1024;           // > 2 x 13.7 ms max delay at 44.1 kHz, power of two
constexpr uint32_t kStale = 4000;    // calls without use before a slot can be taken over
constexpr int kCtl = 8;              // samples between LFO updates (delays are interpolated)
constexpr int kMaxStages = 8;
constexpr int kPhCtl = 32;           // samples between phaser sweep updates

ENGINE_ENS_RAM float gEnsBuf[kSlots][kLen];

struct Slot
{
    const void* owner = nullptr;
    uint32_t lastUse = 0;
    int pos = 0;
    float slowPh = 0.f, fastPh = 0.f;
    float d[3] = { 0.f, 0.f, 0.f }; // current tap delays (samples)
    float wetL = 0.f, wetR = 0.f;   // wet tone filter state
    float mix = 0.f;                // smoothed
};
Slot gSlots[kSlots];

struct PhaserState
{
    const void* owner = nullptr;
    uint32_t lastUse = 0;
    float ph = 0.f;
    float z[2][kMaxStages] = {};
    float fb[2] = { 0.f, 0.f };
};
PhaserState gPhasers[kSlots];

struct ClockSlot
{
    const void* owner = nullptr;
    uint32_t lastUse = 0;
    uint64_t samples = 0;
};
constexpr int kClockSlots = 16;
ClockSlot gClocks[kClockSlots];
uint32_t gTick = 0;

template<typename T, int N>
T* slotFor(T (&slots)[N], const void* owner, bool& fresh)
{
    fresh = false;
    T* take = nullptr;
    for (auto& c : slots)
    {
        if (c.owner == owner)
        {
            c.lastUse = gTick;
            return &c;
        }
        if (take == nullptr && (c.owner == nullptr || gTick - c.lastUse > kStale))
        {
            take = &c;
        }
    }
    if (take != nullptr)
    {
        *take = T{};
        take->owner = owner;
        take->lastUse = gTick;
        fresh = true;
    }
    return take;
}

ClockSlot* clockFor(const void* owner)
{
    bool fresh;
    return slotFor(gClocks, owner, fresh);
}

void runEnsemble(const void* owner, const EnsembleSettings& s, AudioBufferStereoRef out)
{
    bool fresh;
    Slot* c = slotFor(gSlots, owner, fresh);
    if (c == nullptr)
    {
        return; // pool full: stay dry
    }
    float* buf = gEnsBuf[c - gSlots];
    if (fresh)
    {
        std::memset(buf, 0, sizeof(gEnsBuf[0]));
    }
    const EnsMode& m = kEnsModes[s.mode];
    const float ms = 0.001f * kSr;
    const float centre = m.centreMs * ms;
    const float slowD = m.slowMs * ms * s.depth;
    const float fastD = m.fastMs * ms * s.depth;
    const float slowInc = m.slowHz * s.speed * kInvSr * kCtl;
    const float fastInc = m.fastHz * s.speed * kInvSr * kCtl;
    const float toneHz = 2500.f * std::exp2(s.tone * 2.6f); // 2.5 .. 15 kHz
    const float toneK = std::min(1.f, 2.f * kPi * toneHz * kInvSr);
    auto l = out[0];
    auto r = out[1];
    const int n = static_cast<int>(l.size());
    int pos = c->pos;
    const float mixStep = (s.mix - c->mix) / static_cast<float>(n);
    float mix = c->mix;
    for (int i0 = 0; i0 < n; i0 += kCtl)
    {
        c->slowPh += slowInc;
        c->slowPh -= std::floor(c->slowPh);
        c->fastPh += fastInc;
        c->fastPh -= std::floor(c->fastPh);
        float target[3], step[3];
        for (int t = 0; t < 3; ++t)
        {
            const float off = static_cast<float>(t) * (1.f / 3.f);
            target[t] = centre + slowD * sin2pi(c->slowPh + off) + fastD * sin2pi(c->fastPh + off);
            if (fresh)
            {
                c->d[t] = target[t];
            }
            step[t] = (target[t] - c->d[t]) * (1.f / kCtl);
        }
        fresh = false;
        for (int i = i0; i < i0 + kCtl && i < n; ++i)
        {
            buf[pos] = 0.5f * (l[i] + r[i]);
            float tap[3];
            for (int t = 0; t < 3; ++t)
            {
                c->d[t] += step[t];
                const float rp = static_cast<float>(pos) - c->d[t] + static_cast<float>(kLen);
                const int k = static_cast<int>(rp);
                const float fr = rp - static_cast<float>(k);
                const float a = buf[k & (kLen - 1)];
                const float b = buf[(k + 1) & (kLen - 1)];
                tap[t] = a + (b - a) * fr;
            }
            const float wl = 0.62f * (tap[0] + 0.5f * tap[1]);
            const float wr = 0.62f * (tap[2] + 0.5f * tap[1]);
            c->wetL += toneK * (wl - c->wetL);
            c->wetR += toneK * (wr - c->wetR);
            mix += mixStep;
            const float dry = 1.f - mix;
            const float wet = mix * 1.35f;
            l[i] = l[i] * dry + c->wetL * wet;
            r[i] = r[i] * dry + c->wetR * wet;
            pos = (pos + 1) & (kLen - 1);
        }
    }
    c->pos = pos;
    c->mix = s.mix;
}

void runPhaser(const void* owner, const EnsembleSettings& s, AudioBufferStereoRef out)
{
    bool fresh;
    PhaserState* p = slotFor(gPhasers, owner, fresh);
    if (p == nullptr)
    {
        return;
    }
    const int stages = s.phaser == 2 ? 8 : 4;
    const float inc = s.phRate * kInvSr * kPhCtl;
    const float lo = std::log2(180.f), span = 4.2f * s.phDepth; // sweep up to ~ 3.3 kHz
    const float fb = std::clamp(s.phFeedback, 0.f, 0.9f);
    const float wet = 0.5f * s.phMix, dry = 1.f - 0.5f * s.phMix;
    const int n = static_cast<int>(out[0].size());
    for (int i0 = 0; i0 < n; i0 += kPhCtl)
    {
        p->ph += inc;
        p->ph -= std::floor(p->ph);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float lfo = 0.5f + 0.5f * sin2pi(p->ph + (ch ? 0.25f : 0.f)); // 0..1
            const float f = std::exp2(lo + span * lfo);
            const float w = std::tan(kPi * std::min(f, 12000.f) * kInvSr);
            const float a = (w - 1.f) / (w + 1.f);
            float* buf = out[ch].data();
            float z[kMaxStages];
            for (int k = 0; k < stages; ++k) z[k] = p->z[ch][k];
            float last = p->fb[ch];
            const int end = std::min(i0 + kPhCtl, n);
            for (int i = i0; i < end; ++i)
            {
                const float x = buf[i];
                float y = x + fb * last;
                for (int k = 0; k < stages; ++k)
                {
                    const float o = a * y + z[k];
                    z[k] = y - a * o;
                    y = o;
                }
                last = y;
                buf[i] = x * dry + y * wet;
            }
            for (int k = 0; k < stages; ++k) p->z[ch][k] = z[k];
            p->fb[ch] = last;
        }
    }
}
} // namespace

double ensembleClock(const void* owner)
{
    ClockSlot* c = clockFor(owner);
    return c == nullptr ? 0.0 : static_cast<double>(c->samples) * (1.0 / kSr);
}

void ensembleProcess(const void* owner, const EnsembleSettings& s, AudioBufferStereoRef buf)
{
    ++gTick;
    if (ClockSlot* c = clockFor(owner))
    {
        c->samples += buf[0].size();
    }
    if (s.mode > 0 && s.mode < 4 && s.mix > 0.001f)
    {
        runEnsemble(owner, s, buf);
    }
    if (s.phaser > 0 && s.phMix > 0.001f)
    {
        runPhaser(owner, s, buf);
    }
}
} // namespace polysynth::engines

#endif
