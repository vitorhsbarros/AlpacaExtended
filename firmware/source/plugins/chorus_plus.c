// PTFX_NAME: Chorus+
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 32768

// Modulated chorus: 1-4 voices swept by an LFO (sine, triangle or random),
// free rate or tempo sync, stereo spread. Ensemble adds a fast shimmer on top;
// Vibrato is wet only, so it bends the pitch.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[10] = {
    PTFX_PARAM_LIST("Mode", 0, "Chorus|Ensemble|Vibrato"),
    PTFX_PARAM_FLOAT("Rate", 0.05f, 10.0f, 0.6f, 0.05f, "Hz"),
    PTFX_PARAM_LIST("Sync", 0, "Off|8 bars|4 bars|2 bars|1 bar|1/2|1/4|1/8|1/16"),
    PTFX_PARAM_INT("Depth", 0.0f, 100.0f, 50.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Voices", 1.0f, 4.0f, 2.0f, 1.0f, ""),
    PTFX_PARAM_FLOAT("Delay", 3.0f, 40.0f, 12.0f, 0.5f, "ms"),
    PTFX_PARAM_LIST("Shape", 0, "Sine|Triangle|Random"),
    PTFX_PARAM_INT("Width", 0.0f, 100.0f, 80.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Fdbk", 0.0f, 70.0f, 0.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 50.0f, 1.0f, "%")
};

#define RING 4096u

typedef struct
{
    float ring[2][RING];
} ChMem;

static const PtfxHostApi* s_host;
static ChMem* s_mem;
static float s_p[10];
static uint32_t s_head;
static float s_ph, s_fastPh, s_fb[2];
static SfLfoRnd s_rnd[4];

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(ChMem)) ? (ChMem*)scratch_mem : 0;
    for (int i = 0; i < 10; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    s_head = 0;
    s_ph = s_fastPh = 0.0f;
    s_fb[0] = s_fb[1] = 0.0f;
    for (int v = 0; v < 4; v++)
    {
        s_rnd[v].rndA = s_rnd[v].rndB = 0.0f;
        s_rnd[v].seed = 0x9E3779B9u * (uint32_t)(v + 1);
        s_rnd[v].lastPh = 0.0f;
    }
    if (s_mem && host && host->memset)
        host->memset(s_mem, 0, sizeof(ChMem));
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 10)
        s_p[index] = value;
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
    const int mode = (int)(s_p[0] + 0.5f);
    const float hz = sf_sync_hz((int)(s_p[2] + 0.5f), s_p[1], h);
    const float inc = hz / SF_SR;
    const float depth = s_p[3] * 0.01f;
    int voices = (int)(s_p[4] + 0.5f);
    if (voices < 1) voices = 1;
    if (voices > 4) voices = 4;
    const float base = s_p[5] * 44.1f;
    const int shape = (int)(s_p[6] + 0.5f);
    const float width = s_p[7] * 0.01f;
    const float fb = s_p[8] * 0.01f;
    float mix = s_p[9] * 0.01f;
    if (mode == 2)
        mix = 1.0f; // vibrato: wet only
    // sweep in samples: up to 0.9 x the base delay, never reaching 0
    const float sweep = depth * base * 0.85f;
    const float vNorm = 1.0f / h->sqrtf((float)voices);

    for (uint32_t i = 0; i < samples; i++)
    {
        float xl = sf_in(in, 0, i);
        float xr = (channels > 1) ? sf_in(in, 1, i) : xl;
        s_mem->ring[0][s_head & (RING - 1)] = xl + s_fb[0] * fb;
        s_mem->ring[1][s_head & (RING - 1)] = xr + s_fb[1] * fb;

        float wl = 0.0f, wr = 0.0f;
        float fast = 0.0f;
        if (mode == 1)
        {
            s_fastPh = sf_wrap01(s_fastPh + 6.3f / SF_SR);
            fast = 0.12f * h->sinf(SF_TWO_PI * s_fastPh);
        }
        for (int v = 0; v < voices; v++)
        {
            float off = (float)v / (float)voices;
            // left and right of each voice sit apart by Width (up to 90 degrees)
            float phL = sf_wrap01(s_ph + off);
            float phR = sf_wrap01(s_ph + off + 0.25f * width);
            float ml = sf_lfo(shape, phL, &s_rnd[v], h) + fast;
            float mr = (shape == 2) ? ml : sf_lfo(shape, phR, 0, h) + fast;
            float dl = 2.0f + base + 0.5f * sweep * ml;
            float dr = 2.0f + base + 0.5f * sweep * mr;
            wl += sf_ring_read(s_mem->ring[0], RING - 1, s_head, sf_clamp(dl, 2.0f, (float)(RING - 4)));
            wr += sf_ring_read(s_mem->ring[1], RING - 1, s_head, sf_clamp(dr, 2.0f, (float)(RING - 4)));
        }
        wl *= vNorm;
        wr *= vNorm;
        s_fb[0] = wl;
        s_fb[1] = wr;
        s_ph = sf_wrap01(s_ph + inc);
        s_head++;

        out[0][i] = sf_to16(xl * (1.0f - mix) + wl * mix);
        if (channels > 1 && out[1])
            out[1][i] = sf_to16(xr * (1.0f - mix) + wr * mix);
    }
    return (int32_t)samples;
}
