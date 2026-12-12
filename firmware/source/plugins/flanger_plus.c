// PTFX_NAME: Flanger+
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 16384

// Flanger with an LFO (sine, triangle or random), free rate or tempo sync,
// positive or negative feedback and a stereo phase offset.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[9] = {
    PTFX_PARAM_FLOAT("Rate", 0.02f, 10.0f, 0.25f, 0.02f, "Hz"),
    PTFX_PARAM_LIST("Sync", 0, "Off|8 bars|4 bars|2 bars|1 bar|1/2|1/4|1/8|1/16"),
    PTFX_PARAM_INT("Depth", 0.0f, 100.0f, 70.0f, 1.0f, "%"),
    PTFX_PARAM_FLOAT("Manual", 0.1f, 10.0f, 1.5f, 0.1f, "ms"),
    PTFX_PARAM_INT("Fdbk", -95.0f, 95.0f, 60.0f, 1.0f, "%"),
    PTFX_PARAM_LIST("Shape", 1, "Sine|Triangle|Random"),
    PTFX_PARAM_INT("Width", 0.0f, 100.0f, 50.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 50.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

#define RING 2048u

typedef struct
{
    float ring[2][RING];
} FlMem;

static const PtfxHostApi* s_host;
static FlMem* s_mem;
static float s_p[9];
static uint32_t s_head;
static float s_ph, s_fb[2];
static SfLfoRnd s_rnd[2];

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(FlMem)) ? (FlMem*)scratch_mem : 0;
    for (int i = 0; i < 9; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    s_head = 0;
    s_ph = 0.0f;
    s_fb[0] = s_fb[1] = 0.0f;
    for (int c = 0; c < 2; c++)
    {
        s_rnd[c].rndA = s_rnd[c].rndB = 0.0f;
        s_rnd[c].seed = 0x2545F491u + 0x1000u * (uint32_t)c;
        s_rnd[c].lastPh = 0.0f;
    }
    if (s_mem && host && host->memset)
        host->memset(s_mem, 0, sizeof(FlMem));
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 9)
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
    const float hz = sf_sync_hz((int)(s_p[1] + 0.5f), s_p[0], h);
    const float inc = hz / SF_SR;
    const float depth = s_p[2] * 0.01f;
    const float manual = s_p[3] * 44.1f;
    const float fb = s_p[4] * 0.01f;
    const int shape = (int)(s_p[5] + 0.5f);
    const float width = s_p[6] * 0.01f;
    const float mix = s_p[7] * 0.01f;
    const float outGain = sf_db(s_p[8], h);
    // sweep from Manual up to Manual + 8 ms x Depth (exponential feel)
    const float sweep = depth * 8.0f * 44.1f;

    for (uint32_t i = 0; i < samples; i++)
    {
        float x[2];
        x[0] = sf_in(in, 0, i);
        x[1] = (channels > 1) ? sf_in(in, 1, i) : x[0];
        float ph[2] = { s_ph, sf_wrap01(s_ph + 0.5f * width) };
        float w[2];
        for (int c = 0; c < 2; c++)
        {
            float m = sf_lfo(shape, ph[c], &s_rnd[c], h);
            float u = 0.5f + 0.5f * m; // 0..1
            float d = 1.0f + manual + sweep * u * u;
            d = sf_clamp(d, 1.0f, (float)(RING - 4));
            // write input + feedback, then read
            s_mem->ring[c][s_head & (RING - 1)] = x[c] + fb * s_fb[c];
            w[c] = sf_ring_read(s_mem->ring[c], RING - 1, s_head, d);
            // keep the loop bounded
            s_fb[c] = sf_softclip(w[c] * (1.0f / 32768.0f)) * 32768.0f;
        }
        s_ph = sf_wrap01(s_ph + inc);
        s_head++;
        // equal-gain mix; negative feedback flips the wet polarity for the hollow sound
        float g = (1.0f - 0.5f * sf_abs(fb)) * outGain;
        out[0][i] = sf_to16((x[0] * (1.0f - mix) + w[0] * mix) * g);
        if (channels > 1 && out[1])
            out[1][i] = sf_to16((x[1] * (1.0f - mix) + w[1] * mix) * g);
    }
    return (int32_t)samples;
}
