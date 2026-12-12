// PTFX_NAME: Granular Cloud
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 0

// Turns the selection into a cloud of short grains: size, density, pitch
// spread, reverse grains, scatter in time and stereo width. Grains read from
// anywhere in the selection (needs Snake Leg firmware; on other firmware the
// sound passes through unchanged).
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[10] = {
    PTFX_PARAM_INT("Size", 10.0f, 500.0f, 90.0f, 5.0f, "ms"),
    PTFX_PARAM_INT("Density", 1.0f, 100.0f, 25.0f, 1.0f, "/s"),
    PTFX_PARAM_INT("Pitch", -24.0f, 24.0f, 0.0f, 1.0f, "st"),
    PTFX_PARAM_INT("Spread", 0.0f, 24.0f, 0.0f, 1.0f, "st"),
    PTFX_PARAM_LIST("PitchMd", 0, "Free|Octaves|Oct+5th"),
    PTFX_PARAM_INT("Reverse", 0.0f, 100.0f, 25.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Scatter", 0.0f, 1000.0f, 150.0f, 10.0f, "ms"),
    PTFX_PARAM_INT("Width", 0.0f, 100.0f, 70.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

#define MAX_GRAINS 48

typedef struct
{
    float pos;  // read position in the source (samples)
    float rate; // + forward, - reverse
    float inv;  // 1 / length
    float t;    // 0..1 through the grain
    float gl, gr;
    int active;
} Grain;

static const PtfxHostApi* s_host;
static float s_p[10];
static Grain s_g[MAX_GRAINS];
static uint32_t s_rng, s_pos;
static float s_next; // samples until the next grain

static void updateTail(void)
{
    if (s_host && s_host->set_extra_samples)
        s_host->set_extra_samples(0, (uint32_t)(s_p[0] * 44.1f * 4.0f) + 64u);
}

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    (void)scratch_mem;
    (void)scratch_size;
    s_host = host;
    for (int i = 0; i < 10; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    for (int i = 0; i < MAX_GRAINS; i++)
        s_g[i].active = 0;
    s_rng = 0x51A3E9u;
    s_pos = 0;
    s_next = 0.0f;
    updateTail();
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 10)
        s_p[index] = value;
    updateTail();
}

static float pickSemis(void)
{
    float spread = s_p[3];
    int mode = (int)(s_p[4] + 0.5f);
    float r = sf_rand(&s_rng) * spread;
    if (mode == 1)
    {
        // whole octaves within the spread
        int oct = (int)(r / 12.0f + (r >= 0.0f ? 0.5f : -0.5f));
        return s_p[2] + 12.0f * (float)oct;
    }
    if (mode == 2)
    {
        // octaves and fifths
        static const float steps[5] = { -12.0f, -5.0f, 0.0f, 7.0f, 12.0f };
        int k = (int)((sf_rand(&s_rng) * 0.5f + 0.5f) * 4.999f);
        float s = steps[k];
        if (sf_abs(s) > spread)
            s = 0.0f;
        return s_p[2] + s;
    }
    return s_p[2] + r;
}

static inline float fetch(const int16_t* src, uint32_t len, float pos)
{
    if (pos < 0.0f)
        return 0.0f;
    uint32_t i = (uint32_t)pos;
    if (i + 1 >= len)
        return 0.0f;
    float fr = pos - (float)i;
    float a = src[i], b = src[i + 1];
    return a + (b - a) * fr;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels)
{
    if (!out || !out[0] || samples == 0)
        return 0;
    const PtfxHostApi* h = s_host;
    uint32_t len0, len1;
    const int16_t* src0 = sf_source(h, 0, &len0);
    const int16_t* src1 = sf_source(h, 1, &len1);
    if (!src0)
    {
        for (uint8_t c = 0; c < channels; c++)
            if (out[c])
                for (uint32_t i = 0; i < samples; i++)
                    out[c][i] = (int16_t)sf_in(in, c, i);
        return (int32_t)samples;
    }
    if (!src1)
    {
        src1 = src0;
        len1 = len0;
    }
    const float size = s_p[0] * 44.1f;
    const float density = s_p[1];
    const float reverse = s_p[5] * 0.01f;
    const float scatter = s_p[6] * 44.1f;
    const float width = s_p[7] * 0.01f;
    const float mix = s_p[8] * 0.01f;
    const float outGain = sf_db(s_p[9], h);
    const float interval = SF_SR / density;
    // grains overlapping on average -> keep the level steady
    float overlap = size / interval;
    if (overlap < 1.0f)
        overlap = 1.0f;
    const float level = 1.0f / h->sqrtf(overlap);

    for (uint32_t i = 0; i < samples; i++)
    {
        int haveIn = in && (in[0] || in[1]);
        if (haveIn)
        {
            s_next -= 1.0f;
            if (s_next <= 0.0f)
            {
                s_next += interval * (1.0f + 0.3f * sf_rand(&s_rng));
                for (int g = 0; g < MAX_GRAINS; g++)
                {
                    if (s_g[g].active)
                        continue;
                    Grain* gr = &s_g[g];
                    float semis = pickSemis();
                    float rate = h->powf(2.0f, semis / 12.0f);
                    int rev = (sf_rand(&s_rng) * 0.5f + 0.5f) < reverse;
                    float centre = (float)s_pos + sf_rand(&s_rng) * scatter;
                    float span = size * rate; // source samples the grain covers
                    gr->rate = rev ? -rate : rate;
                    gr->pos = rev ? centre + 0.5f * span : centre - 0.5f * span;
                    gr->inv = 1.0f / size;
                    gr->t = 0.0f;
                    float pan = sf_rand(&s_rng) * width; // -1..1
                    gr->gl = level * (pan > 0.0f ? 1.0f - pan : 1.0f);
                    gr->gr = level * (pan < 0.0f ? 1.0f + pan : 1.0f);
                    gr->active = 1;
                    break;
                }
            }
        }
        float l = 0.0f, r = 0.0f;
        for (int g = 0; g < MAX_GRAINS; g++)
        {
            Grain* gr = &s_g[g];
            if (!gr->active)
                continue;
            float t = gr->t;
            float e = 4.0f * t * (1.0f - t);
            e *= e; // smooth bell, zero at both ends
            l += fetch(src0, len0, gr->pos) * e * gr->gl;
            r += fetch(src1, len1, gr->pos) * e * gr->gr;
            gr->pos += gr->rate;
            gr->t += gr->inv;
            if (gr->t >= 1.0f)
                gr->active = 0;
        }
        // the bell's average is 8/15: bring a single grain back near unity
        l *= 1.6f;
        r *= 1.6f;
        float dl = sf_in(in, 0, i), dr = (channels > 1) ? sf_in(in, 1, i) : dl;
        out[0][i] = sf_to16((dl * (1.0f - mix) + l * mix) * outGain);
        if (channels > 1 && out[1])
            out[1][i] = sf_to16((dr * (1.0f - mix) + r * mix) * outGain);
        if (haveIn)
            s_pos++;
    }
    return (int32_t)samples;
}
