#include "masterSpectrum.h"

#include <math.h>

#if defined(__has_include)
#if __has_include(<cr_section_macros.h>)
#include <cr_section_macros.h>
#endif
#endif
#ifndef __BSS
#define __BSS(x)
#endif

namespace
{
constexpr float kPi = 3.14159265358979f;
__BSS(SRAM_OC) float s_im[kSpectrumFft];

// In-place radix-2 complex FFT (decimation in time).
void fft(float* re, float* im, int n)
{
    for (int i = 1, j = 0; i < n; i++)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
        {
            float t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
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
                const int a = i + k, b = a + len / 2;
                const float xr = re[b] * cr - im[b] * ci;
                const float xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr;
                im[b] = im[a] - xi;
                re[a] += xr;
                im[a] += xi;
                const float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}
} // namespace

void masterSpectrumCompute(float* in, float fs, float* outDb, int points)
{
    const int n = kSpectrumFft;
    // Hann window (coherent gain 0.5).
    for (int i = 0; i < n; i++)
    {
        in[i] *= 0.5f - 0.5f * cosf(2.0f * kPi * (float)i / (float)(n - 1));
        s_im[i] = 0.0f;
    }
    fft(in, s_im, n);
    // Power per bin into in[0..n/2], normalised so a full-scale sine reads 0 dB.
    const float norm = 1.0f / ((float)n * 0.25f);
    for (int k = 0; k <= n / 2; k++)
    {
        const float m = sqrtf(in[k] * in[k] + s_im[k] * s_im[k]) * norm;
        in[k] = m;
    }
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
            m = in[k] + (in[k + 1] - in[k]) * fr;
        }
        else
        {
            // Wider: the loudest bin in it.
            m = 0.0f;
            int k0 = (int)ceilf(b0), k1 = (int)b1;
            if (k1 > n / 2)
                k1 = n / 2;
            for (int k = k0; k <= k1; k++)
                m = m > in[k] ? m : in[k];
        }
        float db = m > 1e-6f ? 20.0f * log10f(m) : -120.0f;
        db += 3.0f * log2f(fc / 1000.0f);
        // Instant rise, about 30 dB/s fall at 10 frames a second.
        const float prev = outDb[p];
        outDb[p] = db > prev ? db : (prev - 3.0f > db ? prev - 3.0f : db);
    }
}
