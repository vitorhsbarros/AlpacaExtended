// Shared helpers for the Snake Leg Sample Editor effects (.ptfx).
// Plugins are built without libc or libgcc: maths goes through the host table,
// and everything here is single-precision float (no doubles).
#ifndef SNAKE_FX_H_
#define SNAKE_FX_H_

#include "tracker_plugin.h"

#define SF_PI 3.14159265f
#define SF_TWO_PI 6.28318531f
#define SF_SR 44100.0f

static inline float sf_clamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline float sf_abs(float x)
{
    return x < 0.0f ? -x : x;
}

static inline int16_t sf_to16(float x)
{
    if (x > 32767.0f)
        return 32767;
    if (x < -32768.0f)
        return -32768;
    return (int16_t)x;
}

// input sample of channel ch, 0 when the host gives none (prepend/append areas)
static inline float sf_in(const int16_t** in, uint8_t ch, uint32_t i)
{
    if (!in)
        return 0.0f;
    const int16_t* p = in[ch] ? in[ch] : in[0];
    return p ? (float)p[i] : 0.0f;
}

// tanh-like soft clip, exact +-1 beyond |u| = 3
static inline float sf_softclip(float u)
{
    if (u > 3.0f)
        return 1.0f;
    if (u < -3.0f)
        return -1.0f;
    float u2 = u * u;
    return u * (27.0f + u2) / (27.0f + 9.0f * u2);
}

// integral of sf_softclip, for first-order anti-aliased clipping (ADAA)
static inline float sf_softclip_int(float u, const PtfxHostApi* h)
{
    float a = sf_abs(u);
    if (a > 3.0f)
    {
        // value at 3 plus the straight part
        float at3 = 0.5f + (8.0f / 3.0f) * 0.69314718f; // F(3) = 9/18 + 4/3 ln 4
        return at3 + (a - 3.0f);
    }
    // integral of u(27+u^2)/(27+9u^2) = u^2/18 + (4/3) ln(27+9u^2) - const
    return u * u / 18.0f + (4.0f / 3.0f) * h->logf(1.0f + u * u / 3.0f);
}

typedef struct
{
    float prev;
} SfAdaa;

static inline float sf_adaa_clip(SfAdaa* st, float u, const PtfxHostApi* h)
{
    float d = u - st->prev;
    float y;
    if (sf_abs(d) < 1e-4f)
        y = sf_softclip(0.5f * (u + st->prev));
    else
        y = (sf_softclip_int(u, h) - sf_softclip_int(st->prev, h)) / d;
    st->prev = u;
    return y;
}

// one-pole low-pass, coefficient from cutoff
static inline float sf_lp_coeff(float hz, const PtfxHostApi* h)
{
    return 1.0f - h->expf(-SF_TWO_PI * hz / SF_SR);
}

// RBJ biquad
typedef struct
{
    float b0, b1, b2, a1, a2;
} SfBiquad;
typedef struct
{
    float z1, z2;
} SfBiquadState;

static inline float sf_biquad(const SfBiquad* c, SfBiquadState* s, float x)
{
    float y = c->b0 * x + s->z1;
    s->z1 = c->b1 * x - c->a1 * y + s->z2;
    s->z2 = c->b2 * x - c->a2 * y;
    return y;
}

enum
{
    SF_BQ_LP,
    SF_BQ_HP,
    SF_BQ_PEAK,
    SF_BQ_LOWSHELF,
    SF_BQ_HIGHSHELF
};

static inline void sf_biquad_set(SfBiquad* c, int type, float hz, float q, float gainDb,
                                 const PtfxHostApi* h)
{
    hz = sf_clamp(hz, 10.0f, 20000.0f);
    float w = SF_TWO_PI * hz / SF_SR;
    float cw = h->cosf(w), sw = h->sinf(w);
    float alpha = sw / (2.0f * q);
    float A = h->powf(10.0f, gainDb / 40.0f);
    float b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (type)
    {
    case SF_BQ_LP:
        b0 = (1 - cw) * 0.5f; b1 = 1 - cw; b2 = b0;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case SF_BQ_HP:
        b0 = (1 + cw) * 0.5f; b1 = -(1 + cw); b2 = b0;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case SF_BQ_PEAK:
        b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
        a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
        break;
    case SF_BQ_LOWSHELF:
    {
        float sq = 2.0f * h->sqrtf(A) * alpha;
        b0 = A * ((A + 1) - (A - 1) * cw + sq);
        b1 = 2 * A * ((A - 1) - (A + 1) * cw);
        b2 = A * ((A + 1) - (A - 1) * cw - sq);
        a0 = (A + 1) + (A - 1) * cw + sq;
        a1 = -2 * ((A - 1) + (A + 1) * cw);
        a2 = (A + 1) + (A - 1) * cw - sq;
        break;
    }
    case SF_BQ_HIGHSHELF:
    {
        float sq = 2.0f * h->sqrtf(A) * alpha;
        b0 = A * ((A + 1) + (A - 1) * cw + sq);
        b1 = -2 * A * ((A - 1) + (A + 1) * cw);
        b2 = A * ((A + 1) + (A - 1) * cw - sq);
        a0 = (A + 1) - (A - 1) * cw + sq;
        a1 = 2 * ((A - 1) - (A + 1) * cw);
        a2 = (A + 1) - (A - 1) * cw - sq;
        break;
    }
    }
    c->b0 = b0 / a0; c->b1 = b1 / a0; c->b2 = b2 / a0;
    c->a1 = a1 / a0; c->a2 = a2 / a0;
}

// small fast random generator, uniform -1..1
static inline float sf_rand(uint32_t* s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

static inline float sf_db(float db, const PtfxHostApi* h)
{
    return h->powf(10.0f, db / 20.0f);
}

// project tempo, if the firmware tells us (Snake Leg); 120 BPM otherwise
static inline float sf_tempo(const PtfxHostApi* h)
{
    if (h && h->ext_magic == PTFX_EXT_MAGIC && h->get_tempo)
    {
        float t = h->get_tempo();
        if (t >= 10.0f && t <= 1000.0f)
            return t;
    }
    return 120.0f;
}

static inline const int16_t* sf_source(const PtfxHostApi* h, uint8_t ch, uint32_t* len)
{
    *len = 0;
    if (h && h->ext_magic == PTFX_EXT_MAGIC && h->get_source)
        return h->get_source(ch, len);
    return 0;
}

// ---- LFO shared by the modulation effects ----
// Sync list used by Chorus+, Flanger+ and Phaser (index 0 = free, Rate in Hz):
// "Off|8 bars|4 bars|2 bars|1 bar|1/2|1/4|1/8|1/16". Write it out as a string literal in
// PLUGIN_PARAMS: ptfx_builder.py reads the source text and skips a parameter given by a macro.
static inline float sf_sync_hz(int idx, float freeHz, const PtfxHostApi* h)
{
    static const float beats[9] = { 0.0f, 32.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f };
    if (idx <= 0 || idx > 8)
        return freeHz;
    return sf_tempo(h) / 60.0f / beats[idx];
}

// shape 0 sine, 1 triangle, 2 smooth random; phase 0..1, returns -1..1
typedef struct
{
    float rndA, rndB;
    uint32_t seed;
    float lastPh;
} SfLfoRnd;

static inline float sf_lfo(int shape, float ph, SfLfoRnd* r, const PtfxHostApi* h)
{
    if (shape == 1)
        return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
    if (shape == 2 && r)
    {
        if (ph < r->lastPh)
        {
            r->rndA = r->rndB;
            r->rndB = sf_rand(&r->seed);
        }
        r->lastPh = ph;
        float t = ph * ph * (3.0f - 2.0f * ph);
        return r->rndA + (r->rndB - r->rndA) * t;
    }
    return h->sinf(SF_TWO_PI * ph);
}

static inline float sf_wrap01(float x)
{
    while (x >= 1.0f)
        x -= 1.0f;
    while (x < 0.0f)
        x += 1.0f;
    return x;
}

// fractional read from a power-of-two float ring, d samples behind head
static inline float sf_ring_read(const float* buf, uint32_t mask, uint32_t head, float d)
{
    uint32_t w = (uint32_t)d;
    float fr = d - (float)w;
    float a = buf[(head - w) & mask];
    float b = buf[(head - w - 1) & mask];
    return a + (b - a) * fr;
}

#endif
