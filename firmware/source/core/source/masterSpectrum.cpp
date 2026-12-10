#include "masterSpectrum.h"

#include <math.h>

#if defined(__has_include)
#if __has_include(<cr_section_macros.h>)
#include <cr_section_macros.h>
#endif
#endif
#ifndef __NOINIT
#define __NOINIT(x)
#endif

namespace
{
constexpr float kPi = 3.14159265358979f;
constexpr int kMaxPoints = 128;

// Tables, built on the first call (SDRAM: not cleared at startup, so s_tablesFor guards them).
__NOINIT(EXTERNAL_RAM) float s_window[kSpectrumFft];
__NOINIT(EXTERNAL_RAM) float s_twiddle[kSpectrumFft / 2]; // cos, sin pairs for k = 1..n/4
struct PointMap
{
    int16_t k0, k1; // bins to take the loudest of; k1 < 0: interpolate k0..k0+1 by frac
    float frac;
    float tiltDb;
};
__NOINIT(EXTERNAL_RAM) PointMap s_points[kMaxPoints];
float s_tablesFs = 0.0f;
int s_tablesPoints = 0;

// In-place radix-2 complex FFT (decimation in time) on interleaved re/im pairs.
void fft(float* z, int n)
{
    for (int i = 1, j = 0; i < n; i++)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
        {
            float t = z[2 * i];
            z[2 * i] = z[2 * j];
            z[2 * j] = t;
            t = z[2 * i + 1];
            z[2 * i + 1] = z[2 * j + 1];
            z[2 * j + 1] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1)
    {
        const float ang = -2.0f * kPi / (float)len;
        const float wr = cosf(ang), wi = sinf(ang);
        for (int i = 0; i < n; i += len)
        {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; k++)
            {
                float* a = z + 2 * (i + k);
                float* b = z + 2 * (i + k + len / 2);
                const float xr = b[0] * cr - b[1] * ci;
                const float xi = b[0] * ci + b[1] * cr;
                b[0] = a[0] - xr;
                b[1] = a[1] - xi;
                a[0] += xr;
                a[1] += xi;
                const float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}

// Real-input FFT of n samples as an n/2-point complex FFT, magnitudes left in place:
// bin 0 at in[0], bin n/2 at in[1], bin k (1..n/2-1) at in[2k].
void realMagnitudes(float* in, int n, float norm)
{
    const int h = n / 2;
    fft(in, h);
    const float r0 = in[0], i0 = in[1];
    in[0] = fabsf(r0 + i0) * norm;
    in[1] = fabsf(r0 - i0) * norm;
    for (int k = 1; k <= h / 2; k++)
    {
        const int m = h - k;
        const float ar = in[2 * k], ai = in[2 * k + 1];
        const float br = in[2 * m], bi = in[2 * m + 1];
        // Even/odd halves: E = (Z[k] + conj Z[m]) / 2, O = (Z[k] - conj Z[m]) / 2i.
        const float er = 0.5f * (ar + br), ei = 0.5f * (ai - bi);
        const float orr = 0.5f * (ai + bi), oi = -0.5f * (ar - br);
        const float wr = s_twiddle[2 * (k - 1)], wi = s_twiddle[2 * (k - 1) + 1];
        const float tr = wr * orr - wi * oi, ti = wr * oi + wi * orr;
        const float xkR = er + tr, xkI = ei + ti;
        // X[h-k] = conj(E[k]) - conj(W^k O[k])
        const float xmR = er - tr, xmI = -ei + ti;
        in[2 * k] = sqrtf(xkR * xkR + xkI * xkI) * norm;
        in[2 * m] = sqrtf(xmR * xmR + xmI * xmI) * norm;
    }
}

inline float mag(const float* in, int k, int n)
{
    return k == 0 ? in[0] : (k >= n / 2 ? in[1] : in[2 * k]);
}

void buildTables(float fs, int points)
{
    const int n = kSpectrumFft;
    for (int i = 0; i < n; i++)
        s_window[i] = 0.5f - 0.5f * cosf(2.0f * kPi * (float)i / (float)(n - 1)); // Hann
    for (int k = 1; k <= n / 4; k++)
    {
        const float ang = -2.0f * kPi * (float)k / (float)n;
        s_twiddle[2 * (k - 1)] = cosf(ang);
        s_twiddle[2 * (k - 1) + 1] = sinf(ang);
    }
    const float binHz = fs / (float)n;
    for (int p = 0; p < points; p++)
    {
        // This point's frequency span (log-spaced, 20 Hz .. 20 kHz).
        const float t0 = (float)p / (float)points, t1 = (float)(p + 1) / (float)points;
        const float f0 = 20.0f * powf(1000.0f, t0), f1 = 20.0f * powf(1000.0f, t1);
        const float fc = sqrtf(f0 * f1);
        const float b0 = f0 / binHz, b1 = f1 / binHz;
        PointMap& m = s_points[p];
        // +3 dB/octave around 1 kHz so a typical mix reads roughly flat.
        m.tiltDb = 3.0f * log2f(fc / 1000.0f);
        if (b1 - b0 < 1.0f)
        {
            // Narrower than a bin: interpolate.
            const float b = fc / binHz;
            int k = (int)b;
            if (k >= n / 2)
                k = n / 2 - 1;
            m.k0 = (int16_t)k;
            m.k1 = -1;
            m.frac = b - (float)k;
        }
        else
        {
            // Wider: the loudest bin in it.
            int k1 = (int)b1;
            m.k0 = (int16_t)ceilf(b0);
            m.k1 = (int16_t)(k1 > n / 2 ? n / 2 : k1);
            m.frac = 0.0f;
        }
    }
    s_tablesFs = fs;
    s_tablesPoints = points;
}
} // namespace

void masterSpectrumCompute(float* in, float fs, float* outDb, int points)
{
    const int n = kSpectrumFft;
    if (points > kMaxPoints)
        points = kMaxPoints;
    if (fs != s_tablesFs || points != s_tablesPoints)
        buildTables(fs, points);
    for (int i = 0; i < n; i++)
        in[i] *= s_window[i];
    // Normalised so a full-scale sine reads 0 dB.
    realMagnitudes(in, n, 1.0f / ((float)n * 0.25f));
    for (int p = 0; p < points; p++)
    {
        const PointMap& pm = s_points[p];
        float m;
        if (pm.k1 < 0)
        {
            const float a = mag(in, pm.k0, n), c = mag(in, pm.k0 + 1, n);
            m = a + (c - a) * pm.frac;
        }
        else
        {
            m = 0.0f;
            for (int k = pm.k0; k <= pm.k1; k++)
            {
                const float v = mag(in, k, n);
                m = m > v ? m : v;
            }
        }
        float db = (m > 1e-6f ? 20.0f * log10f(m) : -120.0f) + pm.tiltDb;
        db = db < -70.0f ? -70.0f : db; // just under the graph's floor, so rises start close
        // Ballistics per frame (about 25 frames a second): quick rise, smooth fall, which also
        // evens out the frame-to-frame flicker of a short FFT.
        const float prev = outDb[p] < -70.0f ? -70.0f : outDb[p];
        outDb[p] = prev + (db - prev) * (db > prev ? 0.7f : 0.18f);
    }
}
