#include "masterStereo.h"

#include <atomic>
#include <math.h>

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
constexpr float kMonoHz[kStereoBassMonos] = { 0.0f, 60.0f, 100.0f, 150.0f, 250.0f };
constexpr float kCharQ[kStereoCharacters] = { 0.707f, 1.6f, 4.0f };
const char* const kCharName[kStereoCharacters] = { "Smooth", "Res", "Peak" };
constexpr float kGlideS = 0.03;    // width and filter smoothing
constexpr float kDeadZone = 0.01f; // filter positions this close to the middle are off

inline float clampf(float v, float lo, float hi)
{
    if (!(v == v))
        return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}
inline float tiny(float v)
{
    return (v < 1e-20f && v > -1e-20f) ? 0.0f : v;
}
} // namespace

float stereoBassMonoHz(int idx)
{
    return kMonoHz[idx < 0 ? 0 : (idx >= kStereoBassMonos ? kStereoBassMonos - 1 : idx)];
}

const char* stereoCharacterName(int idx)
{
    return kCharName[idx < 0 ? 0 : (idx >= kStereoCharacters ? kStereoCharacters - 1 : idx)];
}

// Low-pass from 20 kHz down to 80 Hz, high-pass from 20 Hz up to 8 kHz, both exponential.
float stereoFilterHz(float f)
{
    if (f <= -kDeadZone)
        return 20000.0f * powf(80.0f / 20000.0f, -f);
    if (f >= kDeadZone)
        return 20.0f * powf(8000.0f / 20.0f, f);
    return 0.0f;
}

bool stereoIsNeutral(const StereoSettings& s)
{
    return fabsf(s.width - 1.0f) < 1e-4f && s.bassMono == 0 && fabsf(s.filter) < kDeadZone;
}

StereoSettings stereoClamp(const StereoSettings& in)
{
    StereoSettings s = in;
    s.width = clampf(s.width, 0.0f, kStereoWidthMax);
    s.filter = clampf(s.filter, -1.0f, 1.0f);
    if (s.bassMono >= kStereoBassMonos)
        s.bassMono = 0;
    if (s.character >= kStereoCharacters)
        s.character = 0;
    return s;
}

void StereoEngine::init(float sampleRate)
{
    fs = sampleRate;
    target = cur = StereoSettings();
    version = seen = 0;
    neutralNow = true;
    widthNow = 1.0f;
    monoMix = 0.0f;
    monoIdx = 0;
    sideHp = Biquad();
    filterNow = 0.0f;
    filterDesigned = 2.0f;
    charDesigned = 255;
    filterOn = false;
    filt = Biquad();
}

void StereoEngine::set(const StereoSettings& s)
{
    target = stereoClamp(s);
    std::atomic_thread_fence(std::memory_order_release);
    version = version + 1;
}

void StereoEngine::design(Biquad& f, float hz, float q, bool highPass)
{
    hz = fminf(hz, fs * 0.45f);
    const float w0 = 2.0f * kPi * hz / fs;
    const float cs = cosf(w0), alpha = sinf(w0) / (2.0f * q);
    const float a0 = 1.0f + alpha;
    if (highPass)
    {
        f.b0 = (1.0f + cs) * 0.5f / a0;
        f.b1 = -(1.0f + cs) / a0;
    }
    else
    {
        f.b0 = (1.0f - cs) * 0.5f / a0;
        f.b1 = (1.0f - cs) / a0;
    }
    f.b2 = f.b0;
    f.a1 = -2.0f * cs / a0;
    f.a2 = (1.0f - alpha) / a0;
}

AUDIO_CORE_FLASH void StereoEngine::process(float* left, float* right, int n)
{
    const uint32_t v = version;
    if (v != seen)
    {
        std::atomic_thread_fence(std::memory_order_acquire);
        cur = target;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (version == v)
            seen = v;
    }

    const float k = 1.0f - expf(-(float)n / (kGlideS * fs));

    // Width
    const float w0 = widthNow;
    float w1 = w0 + (cur.width - w0) * k;
    if (fabsf(w1 - cur.width) < 1e-4f)
        w1 = cur.width;
    widthNow = w1;

    // Bass mono: fade out before a frequency change, then back in.
    const float monoTarget = (cur.bassMono != 0 && cur.bassMono == monoIdx) ? 1.0f : 0.0f;
    const float m0 = monoMix;
    float m1 = m0 + (monoTarget - m0) * k * 2.0f;
    if (fabsf(m1 - monoTarget) < 1e-3f)
        m1 = monoTarget;
    monoMix = m1;
    if (m1 <= 0.0f && cur.bassMono != monoIdx)
    {
        monoIdx = cur.bassMono;
        if (monoIdx != 0)
            design(sideHp, stereoBassMonoHz(monoIdx), 0.707f, true);
        sideHp.reset();
    }
    const bool monoOn = m0 > 0.0f || m1 > 0.0f;

    // Filter: glide the position; redesign while it moves.
    float f = filterNow + (cur.filter - filterNow) * k;
    if (fabsf(f - cur.filter) < 1e-4f)
        f = cur.filter;
    filterNow = f;
    const bool fOn = fabsf(f) >= kDeadZone;
    if (fOn && (f != filterDesigned || cur.character != charDesigned))
    {
        const bool hp = f > 0.0f;
        if (!filterOn || (filterDesigned > 0.0f) != hp)
            filt.reset();
        design(filt, stereoFilterHz(f), kCharQ[cur.character], hp);
        filterDesigned = f;
        charDesigned = cur.character;
    }
    if (!fOn && filterOn)
        filt.reset();
    filterOn = fOn;

    const bool widthOn = !(w0 == 1.0f && w1 == 1.0f);
    neutralNow = !widthOn && !monoOn && !fOn && stereoIsNeutral(cur);
    if (!widthOn && !monoOn && !fOn)
        return;

    const float invN = 1.0f / (float)n;
    for (int i = 0; i < n; i++)
    {
        float l = left[i], r = right[i];
        if (widthOn || monoOn)
        {
            const float t = (float)(i + 1) * invN;
            const float mid = 0.5f * (l + r);
            float side = 0.5f * (l - r);
            if (monoOn)
            {
                const float y = sideHp.b0 * side + sideHp.z1[0];
                sideHp.z1[0] = sideHp.b1 * side - sideHp.a1 * y + sideHp.z2[0];
                sideHp.z2[0] = sideHp.b2 * side - sideHp.a2 * y;
                const float mm = m0 + (m1 - m0) * t;
                side += mm * (y - side);
            }
            side *= w0 + (w1 - w0) * t;
            l = mid + side;
            r = mid - side;
        }
        if (fOn)
        {
            const float yl = filt.b0 * l + filt.z1[0];
            filt.z1[0] = filt.b1 * l - filt.a1 * yl + filt.z2[0];
            filt.z2[0] = filt.b2 * l - filt.a2 * yl;
            const float yr = filt.b0 * r + filt.z1[1];
            filt.z1[1] = filt.b1 * r - filt.a1 * yr + filt.z2[1];
            filt.z2[1] = filt.b2 * r - filt.a2 * yr;
            l = yl;
            r = yr;
        }
        left[i] = l;
        right[i] = r;
    }
    for (int c = 0; c < 2; c++)
    {
        sideHp.z1[c] = tiny(sideHp.z1[c]);
        sideHp.z2[c] = tiny(sideHp.z2[c]);
        filt.z1[c] = tiny(filt.z1[c]);
        filt.z2[c] = tiny(filt.z2[c]);
    }
}

} // namespace masterEq
