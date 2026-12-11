#include "busComp.h"

#include <atomic>
#include <math.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("config.h")
#include "config.h"
// Per-block loops: run from flash (cached), leaving ITCM to the 224X's per-pass code.
#ifndef AUDIO_CORE_FLASH
#define AUDIO_CORE_FLASH
#endif
#endif
#endif
#ifndef AUDIO_CORE_RAM
#define AUDIO_CORE_RAM
#endif

namespace masterEq
{

namespace
{
constexpr float kPi = 3.14159265358979f;
constexpr float kRatios[kBusCompRatios] = { 2.0f, 4.0f, 10.0f };
constexpr float kKnees[kBusCompRatios] = { 10.0f, 6.0f, 2.0f };
constexpr float kAttacksMs[kBusCompAttacks] = { 0.1f, 0.3f, 1.0f, 3.0f, 10.0f, 30.0f };
constexpr float kReleasesS[kBusCompReleases] = { 0.1f, 0.3f, 0.6f, 1.2f, -1.0f };
constexpr float kHpfHz[kBusCompHpfs] = { 0.0f, 60.0f, 90.0f, 150.0f };

// Auto release: a fast release for transients riding on a slow one that only builds up while
// the compression lasts.
constexpr float kAutoFastReleaseS = 0.08f;
constexpr float kAutoSlowAttackS = 0.30f;
constexpr float kAutoSlowReleaseS = 1.5f;

constexpr float kFadeS = 0.015f;     // on/off fade
constexpr float kParamGlideS = 0.02f; // smoothing time constant of make-up and mix
constexpr float kSilence = 1e-5f;    // -100 dBFS: below this the detector reads silence
constexpr float kDbPerLog2 = 6.0205999f;
constexpr int kCtl = 4; // samples per detector / gain-computer step

inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
inline int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
inline float coefFor(float seconds, float fs)
{
    return expf(-1.0f / (seconds * fs));
}
inline float absf(float v)
{
    return v < 0.0f ? -v : v;
}

// log2 for positive normal floats, within 3e-5 (0.0002 dB).
inline float fastLog2(float x)
{
    uint32_t u;
    memcpy(&u, &x, 4);
    float e = (float)((int)((u >> 23) & 255) - 127);
    u = (u & 0x007FFFFFu) | 0x3F800000u;
    float m;
    memcpy(&m, &u, 4);
    float t = m - 1.0f;
    return e +
           t * (1.44182512f +
                t * (-0.70867494f + t * (0.41539777f + t * (-0.19439043f + t * 0.04587075f))));
}

// 2^x for -126 < x < 0 (gain reduction), relative error under 3e-7.
inline float fastExp2(float x)
{
    if (x < -120.0f)
        return 0.0f;
    float fl = floorf(x);
    float f = x - fl;
    float p = 1.0f + f * (0.69315275f +
                          f * (0.24015312f + f * (0.05582842f + f * (0.00898864f + f * 0.00187679f))));
    int32_t i = (int32_t)fl;
    uint32_t u;
    memcpy(&u, &p, 4);
    u += (uint32_t)i << 23;
    memcpy(&p, &u, 4);
    return p;
}

// Soft-knee static curve: gain reduction in dB for a level in dB.
inline float curve(float levelDb, float thr, float slope, float knee)
{
    float over = levelDb - thr;
    if (2.0f * over <= -knee)
        return 0.0f;
    if (2.0f * over >= knee)
        return over * slope;
    float t = over + 0.5f * knee;
    return slope * t * t / (2.0f * knee);
}
} // namespace

float busCompRatio(int idx)
{
    return kRatios[clampi(idx, 0, kBusCompRatios - 1)];
}
float busCompKneeDb(int idx)
{
    return kKnees[clampi(idx, 0, kBusCompRatios - 1)];
}
float busCompAttackMs(int idx)
{
    return kAttacksMs[clampi(idx, 0, kBusCompAttacks - 1)];
}
float busCompReleaseS(int idx)
{
    return kReleasesS[clampi(idx, 0, kBusCompReleases - 1)];
}
float busCompHpfHz(int idx)
{
    return kHpfHz[clampi(idx, 0, kBusCompHpfs - 1)];
}

float busCompStaticGr(float levelDb, const BusCompSettings& s)
{
    float slope = 1.0f - 1.0f / busCompRatio(s.ratio);
    return curve(levelDb, s.thresholdDb, slope, busCompKneeDb(s.ratio));
}

BusCompSettings busCompClamp(const BusCompSettings& in)
{
    BusCompSettings s = in;
    s.thresholdDb = clampf(s.thresholdDb, kBusCompThresholdMin, kBusCompThresholdMax);
    s.ratio = (uint8_t)clampi(s.ratio, 0, kBusCompRatios - 1);
    s.attack = (uint8_t)clampi(s.attack, 0, kBusCompAttacks - 1);
    s.release = (uint8_t)clampi(s.release, 0, kBusCompReleases - 1);
    s.makeupDb = clampf(s.makeupDb, 0.0f, kBusCompMakeupMax);
    s.hpf = (uint8_t)clampi(s.hpf, 0, kBusCompHpfs - 1);
    s.mix = clampf(s.mix, 0.0f, 1.0f);
    s.color = clampf(s.color, 0.0f, 1.0f);
    return s;
}

void BusCompEngine::init(float sampleRate)
{
    fs = sampleRate;
    target = BusCompSettings();
    cur = target;
    version = 0;
    seen = 0;
    grFast = grSlow = 0.0f;
    gainNow = 1.0f;
    onLevel = 0.0f;
    makeupLin = 1.0f;
    mixNow = cur.mix;
    hpf = Hpf();
    Oversampler2x::design(osTaps);
    for (int c = 0; c < 2; c++)
        os[c].reset();
    colorNow = 0.0f;
    colorHqNow = false;
    colorDcCoef = expf(-2.0f * kPi * 10.0f / fs);
    applySettings();
}

void BusCompEngine::set(const BusCompSettings& s)
{
    target = busCompClamp(s);
    std::atomic_thread_fence(std::memory_order_release);
    version = version + 1;
}

void BusCompEngine::designHpf(float hz)
{
    // Second-order Butterworth high-pass (RBJ).
    float w = 2.0f * kPi * hz / fs;
    float cw = cosf(w), sw = sinf(w);
    float alpha = sw / (2.0f * 0.70710678f);
    float a0 = 1.0f + alpha;
    hpf.b0 = (1.0f + cw) * 0.5f / a0;
    hpf.b1 = -(1.0f + cw) / a0;
    hpf.b2 = hpf.b0;
    hpf.a1 = -2.0f * cw / a0;
    hpf.a2 = (1.0f - alpha) / a0;
}

void BusCompEngine::applySettings()
{
    thr = cur.thresholdDb;
    slope = 1.0f - 1.0f / busCompRatio(cur.ratio);
    knee = busCompKneeDb(cur.ratio);
    // Smoothing runs once per kCtl samples.
    const float ctlFs = fs / (float)kCtl;
    atkCoef = coefFor(busCompAttackMs(cur.attack) * 0.001f, ctlFs);
    float rel = busCompReleaseS(cur.release);
    autoRelease = rel < 0.0f;
    relCoef = coefFor(autoRelease ? kAutoFastReleaseS : rel, ctlFs);
    autoFastRel = coefFor(kAutoFastReleaseS, ctlFs);
    autoSlowAtk = coefFor(kAutoSlowAttackS, ctlFs);
    autoSlowRel = coefFor(kAutoSlowReleaseS, ctlFs);
    float hz = busCompHpfHz(cur.hpf);
    bool wasOn = hpfOn;
    hpfOn = hz > 0.0f;
    if (hpfOn)
    {
        designHpf(hz);
        if (!wasOn)
        {
            hpf.z1[0] = hpf.z1[1] = hpf.z2[0] = hpf.z2[1] = 0.0f;
        }
    }
}

// One channel through the Color stage (at 1x or 2x, called in time order).
AUDIO_CORE_FLASH float BusCompEngine::colorSample(int c, float u)
{
    // Second harmonic, DC removed, then a rational soft clip whose knee comes closer with more
    // Color. Small signals keep unity gain.
    const float e = colorEven * u * u;
    const float hp = e - colorDcX[c] + colorDcCoef * colorDcY[c];
    colorDcX[c] = e;
    colorDcY[c] = hp;
    const float v = (u + hp) * colorDrv;
    float s;
    if (v > 3.0f)
        s = 1.0f;
    else if (v < -3.0f)
        s = -1.0f;
    else
    {
        const float v2 = v * v;
        s = v * (27.0f + v2) / (27.0f + 9.0f * v2);
    }
    return u + colorNow * (s * colorInvDrv - u);
}

AUDIO_CORE_FLASH void BusCompEngine::process(float* left, float* right, const float* keyL,
                                           const float* keyR, int n)
{
    uint32_t v = version;
    if (v != seen)
    {
        std::atomic_thread_fence(std::memory_order_acquire);
        cur = target;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (version == v)
        {
            seen = v;
            applySettings();
        }
    }

    // On/off fade, linear over kFadeS, stepped once per call (n is small).
    float fadeStep = (float)n / (kFadeS * fs);
    float on0 = onLevel;
    float on1 = cur.enabled ? on0 + fadeStep : on0 - fadeStep;
    on1 = clampf(on1, 0.0f, 1.0f);
    onLevel = on1;
    if (on0 <= 0.0f && on1 <= 0.0f)
    {
        grFast = grSlow = 0.0f;
        gainNow = 1.0f;
        return;
    }

    // Make-up and mix glide per call, then ramp linearly across the samples.
    float mk0 = makeupLin;
    float mkT = powf(10.0f, cur.makeupDb / 20.0f);
    float glide = 1.0f - expf(-(float)n / (kParamGlideS * fs));
    float mk1 = mk0 + (mkT - mk0) * glide;
    if (absf(mk1 - mkT) < 1e-5f)
        mk1 = mkT;
    makeupLin = mk1;
    float mx0 = mixNow;
    float mx1 = mx0 + (cur.mix - mx0) * glide;
    if (absf(mx1 - cur.mix) < 1e-5f)
        mx1 = cur.mix;
    mixNow = mx1;

    // Color: amount glides per call; 2x switches only while Color is at zero or on a new start.
    float colTarget = cur.color;
    if (cur.colorHq != colorHqNow)
        colTarget = 0.0f; // fade out, switch, fade back in
    colorNow += (colTarget - colorNow) * glide;
    if (absf(colorNow - colTarget) < 1e-4f)
        colorNow = colTarget;
    if (colorNow <= 0.0f && cur.colorHq != colorHqNow)
    {
        colorHqNow = cur.colorHq;
        for (int c = 0; c < 2; c++)
        {
            os[c].reset();
            colorDcX[c] = colorDcY[c] = 0.0f;
        }
    }
    const bool colorOn = colorNow > 0.0f;
    const float colDrv = 1.0f + 1.5f * colorNow;
    colorDrv = colDrv;
    colorInvDrv = 1.0f / colDrv;
    const float* taps = osTaps;

    const float* kl = keyL ? keyL : left;
    const float* kr = keyR ? keyR : right;
    float invN = 1.0f / (float)n;
    float gF = grFast, gS = grSlow;
    float grMax = grHold, inMax = inHold, outMax = outHold;

    float gPrev = gainNow;
    for (int i0 = 0; i0 < n; i0 += kCtl)
    {
        const int m = n - i0 < kCtl ? n - i0 : kCtl;
        // Detector: linked peak over this step, through the optional sidechain high-pass.
        float peak = 0.0f;
        for (int k = 0; k < m; k++)
        {
            float a = kl[i0 + k], b = kr[i0 + k];
            if (hpfOn)
            {
                float ya = hpf.b0 * a + hpf.z1[0];
                hpf.z1[0] = hpf.b1 * a - hpf.a1 * ya + hpf.z2[0];
                hpf.z2[0] = hpf.b2 * a - hpf.a2 * ya;
                float yb = hpf.b0 * b + hpf.z1[1];
                hpf.z1[1] = hpf.b1 * b - hpf.a1 * yb + hpf.z2[1];
                hpf.z2[1] = hpf.b2 * b - hpf.a2 * yb;
                a = ya;
                b = yb;
            }
            const float pa = absf(a), pb = absf(b);
            if (pa > peak)
                peak = pa;
            if (pb > peak)
                peak = pb;
        }

        float want = 0.0f;
        if (peak > kSilence)
            want = curve(kDbPerLog2 * fastLog2(peak), thr, slope, knee);

        if (autoRelease)
        {
            gF = want > gF ? want + (gF - want) * atkCoef : want + (gF - want) * autoFastRel;
            gS = want > gS ? want + (gS - want) * autoSlowAtk : want + (gS - want) * autoSlowRel;
        }
        else
        {
            gF = want > gF ? want + (gF - want) * atkCoef : want + (gF - want) * relCoef;
        }
        const float gr = (autoRelease && gS > gF) ? gS : gF;
        if (gr > grMax)
            grMax = gr;
        const float gNext = fastExp2(-gr * (1.0f / kDbPerLog2));
        // More even harmonics the harder it works, as a VCA does.
        colorEven = 0.05f + 0.15f * (gr > 12.0f ? 1.0f : gr * (1.0f / 12.0f));
        const float gStep = (gNext - gPrev) / (float)m;

        for (int k = 0; k < m; k++)
        {
            const int i = i0 + k;
            const float g = gPrev + gStep * (float)(k + 1);
            const float t = ((float)i + 1.0f) * invN;
            const float w = (on0 + (on1 - on0) * t) * (mx0 + (mx1 - mx0) * t);
            const float mk = mk0 + (mk1 - mk0) * t;
            const float total = 1.0f + w * (g * mk - 1.0f);

            const float inL = left[i], inR = right[i];
            const float ip = absf(inL) > absf(inR) ? absf(inL) : absf(inR);
            if (ip > inMax)
                inMax = ip;
            float oL = inL * total, oR = inR * total;
            if (colorOn)
            {
                if (colorHqNow)
                {
                    oL = os[0].run(taps, oL, [&](float u) { return colorSample(0, u); });
                    oR = os[1].run(taps, oR, [&](float u) { return colorSample(1, u); });
                }
                else
                {
                    oL = colorSample(0, oL);
                    oR = colorSample(1, oR);
                }
            }
            left[i] = oL;
            right[i] = oR;
            const float op = absf(oL) > absf(oR) ? absf(oL) : absf(oR);
            if (op > outMax)
                outMax = op;
        }
        gPrev = gNext;
    }
    gainNow = gPrev;
    // Keep denormals out of the HPF state in long silences.
    if (hpfOn)
    {
        for (int c = 0; c < 2; c++)
        {
            if (absf(hpf.z1[c]) < 1e-20f)
                hpf.z1[c] = 0.0f;
            if (absf(hpf.z2[c]) < 1e-20f)
                hpf.z2[c] = 0.0f;
        }
    }
    for (int c = 0; c < 2; c++)
    {
        if (absf(colorDcX[c]) < 1e-20f)
            colorDcX[c] = 0.0f;
        if (absf(colorDcY[c]) < 1e-20f)
            colorDcY[c] = 0.0f;
    }
    grFast = gF;
    grSlow = gS;
    grHold = grMax;
    inHold = inMax;
    outHold = outMax;
}

float BusCompEngine::takeGrDb()
{
    float v = grHold;
    grHold = 0.0f;
    return active() ? v : 0.0f;
}
float BusCompEngine::takeInPeak()
{
    float v = inHold;
    inHold = 0.0f;
    return v;
}
float BusCompEngine::takeOutPeak()
{
    float v = outHold;
    outHold = 0.0f;
    return v;
}

} // namespace masterEq
