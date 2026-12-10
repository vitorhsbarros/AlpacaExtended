#include "masterSpectrum.h"

#include <math.h>

namespace
{
constexpr float kPi = 3.14159265358979f;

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
        const float ang = -2.0f * kPi * (float)k / (float)n;
        const float wr = cosf(ang), wi = sinf(ang);
        // X[k] = E + W^k O ; X[m] = conj(E) - conj(W^k O) * ... computed directly below.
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
} // namespace

void masterSpectrumCompute(float* in, float fs, float* outDb, int points)
{
    const int n = kSpectrumFft;
    // Hann window (coherent gain 0.5).
    for (int i = 0; i < n; i++)
        in[i] *= 0.5f - 0.5f * cosf(2.0f * kPi * (float)i / (float)(n - 1));
    // Normalised so a full-scale sine reads 0 dB.
    realMagnitudes(in, n, 1.0f / ((float)n * 0.25f));
    const float binHz = fs / (float)n;
    for (int p = 0; p < points; p++)
    {
        // This point's frequency span (log-spaced, 20 Hz .. 20 kHz).
        const float t0 = (float)p / (float)points, t1 = (float)(p + 1) / (float)points;
        const float f0 = 20.0f * powf(1000.0f, t0), f1 = 20.0f * powf(1000.0f, t1);
        const float fc = sqrtf(f0 * f1);
        float m;
        const float b0 = f0 / binHz, b1 = f1 / binHz;
        if (b1 - b0 < 1.0f)
        {
            // Narrower than a bin: interpolate.
            const float b = fc / binHz;
            int k = (int)b;
            if (k >= n / 2)
                k = n / 2 - 1;
            const float fr = b - (float)k;
            const float a = mag(in, k, n), c = mag(in, k + 1, n);
            m = a + (c - a) * fr;
        }
        else
        {
            // Wider: the loudest bin in it.
            m = 0.0f;
            int k0 = (int)ceilf(b0), k1 = (int)b1;
            if (k1 > n / 2)
                k1 = n / 2;
            for (int k = k0; k <= k1; k++)
            {
                const float v = mag(in, k, n);
                m = m > v ? m : v;
            }
        }
        float db = m > 1e-6f ? 20.0f * log10f(m) : -120.0f;
        db += 3.0f * log2f(fc / 1000.0f);
        // Instant rise, about 30 dB/s fall at 10 frames a second.
        const float prev = outDb[p];
        outDb[p] = db > prev ? db : (prev - 3.0f > db ? prev - 3.0f : db);
    }
}
