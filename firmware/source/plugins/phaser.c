// PTFX_NAME: Phaser
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 0

// 2 to 12 stage phaser with an LFO (sine, triangle or random), free rate or
// tempo sync, feedback (resonance) and a stereo phase offset.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[10] = {
    PTFX_PARAM_LIST("Stages", 1, "2|4|6|8|12"),
    PTFX_PARAM_FLOAT("Rate", 0.02f, 10.0f, 0.4f, 0.02f, "Hz"),
    PTFX_PARAM_LIST("Sync", 0, "Off|8 bars|4 bars|2 bars|1 bar|1/2|1/4|1/8|1/16"),
    PTFX_PARAM_INT("Depth", 0.0f, 100.0f, 70.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Center", 100.0f, 4000.0f, 700.0f, 10.0f, "Hz"),
    PTFX_PARAM_INT("Fdbk", -90.0f, 90.0f, 40.0f, 1.0f, "%"),
    PTFX_PARAM_LIST("Shape", 0, "Sine|Triangle|Random"),
    PTFX_PARAM_INT("Width", 0.0f, 100.0f, 50.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 50.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

static const int kStages[5] = { 2, 4, 6, 8, 12 };

static const PtfxHostApi* s_host;
static float s_p[10];
static float s_x1[2][12], s_y1[2][12];
static float s_fb[2], s_coef[2], s_ph;
static SfLfoRnd s_rnd[2];

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    (void)scratch_mem;
    (void)scratch_size;
    s_host = host;
    for (int i = 0; i < 10; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    for (int c = 0; c < 2; c++)
    {
        for (int k = 0; k < 12; k++)
            s_x1[c][k] = s_y1[c][k] = 0.0f;
        s_fb[c] = 0.0f;
        s_coef[c] = 0.0f;
        s_rnd[c].rndA = s_rnd[c].rndB = 0.0f;
        s_rnd[c].seed = 0x7F4A7C15u + 0x3000u * (uint32_t)c;
        s_rnd[c].lastPh = 0.0f;
    }
    s_ph = 0.0f;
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
    int si = (int)(s_p[0] + 0.5f);
    if (si < 0) si = 0;
    if (si > 4) si = 4;
    const int stages = kStages[si];
    const float hz = sf_sync_hz((int)(s_p[2] + 0.5f), s_p[1], h);
    const float inc = hz / SF_SR;
    const float depth = s_p[3] * 0.01f;
    const float center = s_p[4];
    const float fb = s_p[5] * 0.01f;
    const int shape = (int)(s_p[6] + 0.5f);
    const float width = s_p[7] * 0.01f;
    const float mix = s_p[8] * 0.01f;
    const float outGain = sf_db(s_p[9], h);
    // sweep +-3 octaves around Center at full Depth
    const float octaves = 3.0f * depth;

    for (uint32_t i = 0; i < samples; i++)
    {
        if ((i & 15u) == 0)
        {
            for (int c = 0; c < 2; c++)
            {
                float ph = sf_wrap01(s_ph + (c ? 0.5f * width : 0.0f));
                float m = sf_lfo(shape, ph, &s_rnd[c], h);
                float f = center * h->powf(2.0f, octaves * m);
                f = sf_clamp(f, 30.0f, 18000.0f);
                float t = h->tanf(SF_PI * f / SF_SR);
                s_coef[c] = (t - 1.0f) / (t + 1.0f);
            }
        }
        float x[2];
        x[0] = sf_in(in, 0, i);
        x[1] = (channels > 1) ? sf_in(in, 1, i) : x[0];
        float w[2];
        for (int c = 0; c < 2; c++)
        {
            float a = s_coef[c];
            float v = x[c] + fb * s_fb[c];
            for (int k = 0; k < stages; k++)
            {
                float y = a * v + s_x1[c][k] - a * s_y1[c][k];
                s_x1[c][k] = v;
                s_y1[c][k] = y;
                v = y;
            }
            s_fb[c] = sf_softclip(v * (1.0f / 32768.0f)) * 32768.0f;
            w[c] = v;
        }
        s_ph = sf_wrap01(s_ph + inc);
        float g = (1.0f - 0.4f * sf_abs(fb)) * outGain;
        out[0][i] = sf_to16((x[0] * (1.0f - mix) + w[0] * mix) * g);
        if (channels > 1 && out[1])
            out[1][i] = sf_to16((x[1] * (1.0f - mix) + w[1] * mix) * g);
    }
    return (int32_t)samples;
}
