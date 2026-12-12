// PTFX_NAME: Pitch Shift
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 65536

// Pitch shift up to two octaves either way, plus an optional second voice at a
// set interval (harmonizer). Length stays the same.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[8] = {
    PTFX_PARAM_INT("Shift", -24.0f, 24.0f, 12.0f, 1.0f, "st"),
    PTFX_PARAM_INT("Fine", -100.0f, 100.0f, 0.0f, 1.0f, "ct"),
    PTFX_PARAM_LIST("Voice 2", 0, "Off|-12|-7|-5|-3|+3|+4|+5|+7|+12|+19|+24"),
    PTFX_PARAM_INT("V2 Lvl", 0.0f, 100.0f, 70.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Grain", 20.0f, 120.0f, 60.0f, 5.0f, "ms"),
    PTFX_PARAM_INT("Width", 0.0f, 100.0f, 30.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

static const float kV2Semis[12] = { 0, -12, -7, -5, -3, 3, 4, 5, 7, 12, 19, 24 };

#define BUF_LEN 8192u // > 120 ms * 1.0 + margin, power of two

typedef struct
{
    float line[2][BUF_LEN];
} PsMem;

static const PtfxHostApi* s_host;
static PsMem* s_mem;
static float s_p[8];
static uint32_t s_head, s_pos;
static float s_phase[2]; // per voice, 0..1 through the grain window

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(PsMem)) ? (PsMem*)scratch_mem : 0;
    for (int i = 0; i < 8; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    s_head = 0;
    s_pos = 0;
    s_phase[0] = 0.0f;
    s_phase[1] = 0.37f;
    if (s_mem && host && host->memset)
        host->memset(s_mem, 0, sizeof(PsMem));
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 8)
        s_p[index] = value;
}

static inline float readLine(const float* line, float delay)
{
    uint32_t w = (uint32_t)delay;
    float fr = delay - (float)w;
    // 4-point cubic (Hermite) for clean high shifts
    float xm1 = line[(s_head - w + 1) & (BUF_LEN - 1)];
    float x0 = line[(s_head - w) & (BUF_LEN - 1)];
    float x1 = line[(s_head - w - 1) & (BUF_LEN - 1)];
    float x2 = line[(s_head - w - 2) & (BUF_LEN - 1)];
    float c1 = 0.5f * (x1 - xm1);
    float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * fr + c2) * fr + c1) * fr + x0;
}

// one shifted voice: two taps half a window apart, sin^2 crossfade
static inline float voice(const float* line, float phase, float win)
{
    float p2 = phase + 0.5f;
    if (p2 >= 1.0f)
        p2 -= 1.0f;
    float d1 = 2.0f + phase * win;
    float d2 = 2.0f + p2 * win;
    // window: sin^2(pi * phase) -> the two taps always sum to 1
    float s1 = phase - 0.5f; // -0.5..0.5
    float g1 = 1.0f - 4.0f * s1 * s1; // parabola, close to sin^2, cheap
    float s2 = p2 - 0.5f;
    float g2 = 1.0f - 4.0f * s2 * s2;
    float norm = g1 + g2;
    if (norm < 1e-3f)
        norm = 1e-3f;
    return (readLine(line, d1) * g1 + readLine(line, d2) * g2) / norm;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels)
{
    if (!out || !out[0] || samples == 0)
        return 0;
    const PtfxHostApi* h = s_host;
    if (!s_mem)
    {
        for (uint8_t c = 0; c < channels; c++)
            if (out[c])
                for (uint32_t i = 0; i < samples; i++)
                    out[c][i] = (int16_t)sf_in(in, c, i);
        return (int32_t)samples;
    }
    const float semis1 = s_p[0] + s_p[1] * 0.01f;
    int v2i = (int)(s_p[2] + 0.5f);
    if (v2i < 0 || v2i > 11)
        v2i = 0;
    const float v2Lvl = v2i ? s_p[3] * 0.01f : 0.0f;
    const float ratio1 = h->powf(2.0f, semis1 / 12.0f);
    const float ratio2 = h->powf(2.0f, (kV2Semis[v2i] + s_p[1] * 0.01f) / 12.0f);
    const float win = s_p[4] * 44.1f;
    const float width = s_p[5] * 0.01f;
    const float mix = s_p[6] * 0.01f;
    const float outGain = sf_db(s_p[7], h);
    // delay change per sample, as a fraction of the window
    const float inc1 = (1.0f - ratio1) / win;
    const float inc2 = (1.0f - ratio2) / win;
    // voices pan apart with Width; keep level when the second voice is on
    const float pan1L = 1.0f - 0.5f * width * (v2i ? 1.0f : 0.0f);
    const float pan1R = 1.0f;
    const float pan2L = 1.0f, pan2R = 1.0f - 0.5f * width;
    const float sum = 1.0f / (1.0f + v2Lvl * 0.7f);

    // latency compensation: read the input ahead by the average tap delay
    uint32_t comp = (uint32_t)(2.0f + 0.5f * win);
    uint32_t srcLen[2];
    const int16_t* src[2];
    src[0] = sf_source(h, 0, &srcLen[0]);
    src[1] = sf_source(h, 1, &srcLen[1]);
    int haveSrc = src[0] != 0;

    for (uint32_t i = 0; i < samples; i++)
    {
        int haveIn = in && (in[0] || in[1]);
        for (int c = 0; c < 2; c++)
        {
            float x;
            if (haveSrc)
            {
                uint32_t p = s_pos + comp;
                x = (haveIn && p < srcLen[c]) ? (float)src[c][p] : 0.0f;
            }
            else
                x = sf_in(in, (uint8_t)c, i);
            s_mem->line[c][s_head & (BUF_LEN - 1)] = x;
        }
        float o[2];
        for (int c = 0; c < 2; c++)
        {
            float y = voice(s_mem->line[c], s_phase[0], win) * (c ? pan1R : pan1L);
            if (v2i)
                y += v2Lvl * voice(s_mem->line[c], s_phase[1], win) * (c ? pan2R : pan2L);
            o[c] = y * sum;
        }
        s_phase[0] += inc1;
        s_phase[1] += inc2;
        for (int v = 0; v < 2; v++)
        {
            while (s_phase[v] >= 1.0f)
                s_phase[v] -= 1.0f;
            while (s_phase[v] < 0.0f)
                s_phase[v] += 1.0f;
        }
        for (uint8_t c = 0; c < channels && c < 2; c++)
        {
            if (!out[c])
                continue;
            float dry = sf_in(in, c, i);
            out[c][i] = sf_to16((dry * (1.0f - mix) + o[c] * mix) * outGain);
        }
        s_head++;
        if (haveIn)
            s_pos++;
    }
    return (int32_t)samples;
}
