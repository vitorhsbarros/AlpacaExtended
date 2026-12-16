// Snake Leg: built-in stereo chorus for the open-source synth engines.
//
// One delay line per instrument, read by two taps with opposite LFO phase (left/right).
// Delay memory is a small pool in SDRAM shared by all engines: a slot is claimed by the
// instrument (keyed by its Patch) on first use and can be taken over once unused for a while.
// If every slot is busy, the instrument stays dry.
#include "config.h"
#ifdef FEATURE_SYNTH

#include "EngineChorus.h"
#include "EngineDsp.h"

#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__arm__) && __has_include(<cr_section_macros.h>)
#include <cr_section_macros.h>
#define ENGINE_CHORUS_RAM __NOINIT(EXTERNAL_RAM)
#else
#define ENGINE_CHORUS_RAM
#endif

namespace polysynth::engines
{
namespace
{
struct ChorusMode
{
    float rateHz, centreMs, depthMs;
};
constexpr ChorusMode kChorusModes[4] = {
    { 0.f, 0.f, 0.f },     // Off
    { 0.45f, 5.5f, 1.5f }, // Light: slow, shallow
    { 0.8f, 7.f, 2.6f },   // Deep: wider sweep
    { 5.f, 4.f, 0.35f },   // Shimmer: fast, small
};
constexpr int kChorusSlots = 4;          // instruments with chorus on at the same time
constexpr int kChorusLen = 512;          // > 9.6 ms at 44.1 kHz, power of two
constexpr uint32_t kChorusStale = 4000;  // calls without use before a slot can be taken over

ENGINE_CHORUS_RAM float gChorusBuf[kChorusSlots][kChorusLen];
struct ChorusSlot
{
    const void* owner = nullptr;
    uint32_t lastUse = 0;
    int pos = 0;
    float lfoPhase = 0.f;
    float centre = 0.f, depth = 0.f; // samples, smoothed towards the mode's values
};
ChorusSlot gChorusSlots[kChorusSlots];
uint32_t gChorusClock = 0;

int chorusSlotFor(const void* owner)
{
    ++gChorusClock;
    int take = -1;
    for (int i = 0; i < kChorusSlots; ++i)
    {
        ChorusSlot& c = gChorusSlots[i];
        if (c.owner == owner)
        {
            c.lastUse = gChorusClock;
            return i;
        }
        if (take < 0 && (c.owner == nullptr || gChorusClock - c.lastUse > kChorusStale))
        {
            take = i;
        }
    }
    if (take >= 0)
    {
        ChorusSlot& c = gChorusSlots[take];
        c = ChorusSlot{};
        c.owner = owner;
        c.lastUse = gChorusClock;
        std::memset(gChorusBuf[take], 0, sizeof(gChorusBuf[take]));
    }
    return take;
}
} // namespace

void chorusProcess(const void* owner, int mode, float mix, AudioBufferStereoRef outputBuffer)
{
    if (mode <= 0 || mode > 3)
    {
        return;
    }
    const int slot = chorusSlotFor(owner);
    if (slot < 0)
    {
        return; // pool full: stay dry
    }
    ChorusSlot& c = gChorusSlots[slot];
    float* buf = gChorusBuf[slot];
    const ChorusMode& m = kChorusModes[mode];
    const float centreT = m.centreMs * 0.001f * kSr;
    const float depthT = m.depthMs * 0.001f * kSr;
    const float lfoInc = m.rateHz * kInvSr;
    const float dryG = 1.f - 0.4f * mix;
    const float wetG = 0.7f * mix;
    auto l = outputBuffer[0];
    auto r = outputBuffer[1];
    const size_t n = l.size();
    // Smooth mode changes over the block so the delay taps don't jump.
    const float centreStep = (centreT - c.centre) / static_cast<float>(n);
    const float depthStep = (depthT - c.depth) / static_cast<float>(n);
    int pos = c.pos;
    float ph = c.lfoPhase;
    float centre = c.centre, depth = c.depth;
    for (size_t i = 0; i < n; ++i)
    {
        buf[pos] = 0.5f * (l[i] + r[i]);
        ph += lfoInc;
        ph -= static_cast<float>(ph >= 1.f);
        const float tri = 4.f * std::fabs(ph - 0.5f) - 1.f; // -1..1
        centre += centreStep;
        depth += depthStep;
        auto tap = [&](float d)
        {
            const float rp = static_cast<float>(pos) - d + static_cast<float>(kChorusLen);
            const int i0 = static_cast<int>(rp);
            const float fr = rp - static_cast<float>(i0);
            const float a = buf[i0 & (kChorusLen - 1)];
            const float b = buf[(i0 + 1) & (kChorusLen - 1)];
            return a + (b - a) * fr;
        };
        const float w1 = tap(centre + depth * tri);
        const float w2 = tap(centre - depth * tri);
        l[i] = l[i] * dryG + w1 * wetG;
        r[i] = r[i] * dryG + w2 * wetG;
        pos = (pos + 1) & (kChorusLen - 1);
    }
    c.pos = pos;
    c.lfoPhase = ph;
    c.centre = centreT;
    c.depth = depthT;
}
} // namespace polysynth::engines

#endif
