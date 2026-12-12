// PTFX_NAME: Reverse Swell
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 409600

// Reverse reverb: the reverb tail of every hit is played backwards, so it
// swells up into the hit. The sample grows at the front by Length.
// Needs Snake Leg firmware (reads ahead in the selection); on other firmware
// the sound passes through unchanged.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[8] = {
    PTFX_PARAM_FLOAT("Length", 0.3f, 4.0f, 1.5f, 0.1f, "s"),
    PTFX_PARAM_INT("Size", 0.0f, 100.0f, 60.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Tone", 0.0f, 100.0f, 55.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Diffuse", 0.0f, 100.0f, 70.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Width", 0.0f, 100.0f, 80.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Wet", 0.0f, 100.0f, 80.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Dry", 0.0f, 100.0f, 100.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

#define NLINES 8
#define LINE_MAX 6000u
#define AP_MAX 800u
#define NAP 4
#define CHUNK 32768u

static const uint32_t kLineBase[NLINES] = { 1031, 1327, 1523, 1871, 2053, 2347, 2621, 2953 };
static const uint32_t kApBase[NAP] = { 142, 107, 379, 277 };

typedef struct
{
    float line[NLINES][LINE_MAX];
    float ap[2][NAP][AP_MAX];
    int16_t chunk[2][CHUNK];
} SwellMem;

static const PtfxHostApi* s_host;
static SwellMem* s_mem;
static float s_p[8];

// reverb state
static uint32_t s_len[NLINES], s_idx[NLINES];
static float s_fbGain[NLINES], s_damp[NLINES];
static uint32_t s_apLen[NAP], s_apIdx[2][NAP];
static float s_dampK, s_apG;

// timeline
static int32_t s_t;          // current output time relative to the selection start
static int32_t s_chunkStart; // first t held in the chunk buffer
static int s_chunkValid;
static uint32_t s_pre;

static uint32_t preSamples(void)
{
    return (uint32_t)(s_p[0] * SF_SR);
}

static void updateExtra(void)
{
    if (s_host && s_host->set_extra_samples)
    {
        uint32_t len;
        int have = sf_source(s_host, 0, &len) != 0;
        s_host->set_extra_samples(have ? preSamples() : 0, 0);
    }
}

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(SwellMem)) ? (SwellMem*)scratch_mem : 0;
    for (int i = 0; i < 8; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    s_chunkValid = 0;
    s_t = 0;
    s_pre = 0;
    updateExtra();
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 8)
        s_p[index] = value;
    updateExtra();
}

static void reverbSetup(void)
{
    const PtfxHostApi* h = s_host;
    float size = 0.5f + 1.5f * s_p[1] * 0.01f;
    float t60 = s_p[0];
    for (int l = 0; l < NLINES; l++)
    {
        uint32_t n = (uint32_t)((float)kLineBase[l] * size);
        if (n >= LINE_MAX)
            n = LINE_MAX - 1;
        if (n < 16)
            n = 16;
        s_len[l] = n;
        s_fbGain[l] = h->powf(10.0f, -3.0f * (float)n / (t60 * SF_SR));
    }
    for (int a = 0; a < NAP; a++)
        s_apLen[a] = (uint32_t)((float)kApBase[a] * (0.6f + 0.8f * size * 0.5f));
    s_dampK = sf_lp_coeff(1500.0f + 16000.0f * s_p[2] * 0.01f * s_p[2] * 0.01f, h);
    s_apG = 0.75f * s_p[3] * 0.01f;
}

static void reverbReset(void)
{
    s_host->memset(s_mem->line, 0, sizeof(s_mem->line));
    s_host->memset(s_mem->ap, 0, sizeof(s_mem->ap));
    for (int l = 0; l < NLINES; l++)
    {
        s_idx[l] = 0;
        s_damp[l] = 0.0f;
    }
    for (int c = 0; c < 2; c++)
        for (int a = 0; a < NAP; a++)
            s_apIdx[c][a] = 0;
}

static inline float allpass(float* buf, uint32_t len, uint32_t* idx, float g, float x)
{
    float d = buf[*idx];
    float v = x + g * d;
    buf[*idx] = v;
    if (++(*idx) >= len)
        *idx = 0;
    return d - g * v;
}

// one reverb step: in (L,R) -> out (L,R)
static inline void reverbStep(float inL, float inR, float* outL, float* outR)
{
    for (int a = 0; a < 2; a++)
    {
        inL = allpass(s_mem->ap[0][a], s_apLen[a], &s_apIdx[0][a], s_apG, inL);
        inR = allpass(s_mem->ap[1][a], s_apLen[a + 2], &s_apIdx[1][a], s_apG, inR);
    }
    float y[NLINES];
    for (int l = 0; l < NLINES; l++)
    {
        float v = s_mem->line[l][s_idx[l]];
        s_damp[l] += s_dampK * (v - s_damp[l]);
        y[l] = s_damp[l];
    }
    // outputs before mixing: even lines left, odd lines right
    *outL = y[0] + y[2] + y[4] + y[6];
    *outR = y[1] + y[3] + y[5] + y[7];
    // 8-point Hadamard, scaled to stay lossless
    for (int s = 1; s < NLINES; s <<= 1)
        for (int i = 0; i < NLINES; i += s << 1)
            for (int j = i; j < i + s; j++)
            {
                float a = y[j], b = y[j + s];
                y[j] = a + b;
                y[j + s] = a - b;
            }
    const float k = 0.35355339f;
    for (int l = 0; l < NLINES; l++)
    {
        float inj = (l & 1) ? inR : inL;
        s_mem->line[l][s_idx[l]] = (y[l] * k) * s_fbGain[l] + inj;
        if (++s_idx[l] >= s_len[l])
            s_idx[l] = 0;
    }
}

static void computeChunk(int32_t start, const int16_t* src0, const int16_t* src1, uint32_t len)
{
    const float width = s_p[4] * 0.01f;
    const float wet = s_p[5] * 0.01f;
    // a reverse tail from Length seconds of input sums a lot of energy
    const float norm = 0.22f / s_host->sqrtf(s_p[0]);
    reverbReset();
    int32_t warm = (int32_t)preSamples();
    int32_t endT = start + (int32_t)CHUNK + warm;
    for (int32_t k = endT - 1; k >= start; k--)
    {
        float xl = 0.0f, xr = 0.0f;
        if (k >= 0 && (uint32_t)k < len)
        {
            xl = src0[k];
            xr = src1[k];
        }
        float ol, orr;
        reverbStep(xl, xr, &ol, &orr);
        if (k < start + (int32_t)CHUNK)
        {
            float mid = 0.5f * (ol + orr);
            float l = mid + width * (ol - mid);
            float r = mid + width * (orr - mid);
            s_mem->chunk[0][k - start] = sf_to16(l * norm * wet);
            s_mem->chunk[1][k - start] = sf_to16(r * norm * wet);
        }
    }
    s_chunkStart = start;
    s_chunkValid = 1;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels)
{
    if (!out || !out[0] || samples == 0)
        return 0;
    const PtfxHostApi* h = s_host;
    uint32_t len0, len1;
    const int16_t* src0 = sf_source(h, 0, &len0);
    const int16_t* src1 = sf_source(h, 1, &len1);
    if (!src0 || !s_mem)
    {
        for (uint8_t c = 0; c < channels; c++)
            if (out[c])
                for (uint32_t i = 0; i < samples; i++)
                    out[c][i] = (int16_t)sf_in(in, c, i);
        return (int32_t)samples;
    }
    if (!src1 || len1 != len0)
    {
        src1 = src0;
        len1 = len0;
    }
    if (!s_chunkValid)
    {
        // first call: the timeline starts Length before the selection
        s_pre = preSamples();
        s_t = -(int32_t)s_pre;
        reverbSetup();
    }
    const float dry = s_p[6] * 0.01f;
    const float outGain = sf_db(s_p[7], h);
    for (uint32_t i = 0; i < samples; i++)
    {
        if (!s_chunkValid || s_t < s_chunkStart || s_t >= s_chunkStart + (int32_t)CHUNK)
            computeChunk(s_t, src0, src1, len0);
        uint32_t ci = (uint32_t)(s_t - s_chunkStart);
        float wl = s_mem->chunk[0][ci], wr = s_mem->chunk[1][ci];
        float dl = 0.0f, dr = 0.0f;
        if (s_t >= 0 && (uint32_t)s_t < len0)
        {
            dl = src0[s_t];
            dr = src1[s_t];
        }
        out[0][i] = sf_to16((dl * dry + wl) * outGain);
        if (channels > 1 && out[1])
            out[1][i] = sf_to16((dr * dry + wr) * outGain);
        s_t++;
    }
    return (int32_t)samples;
}
