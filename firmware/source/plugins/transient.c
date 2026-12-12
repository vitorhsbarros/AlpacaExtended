// PTFX_NAME: Transient Shaper
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO
// PTFX_SCRATCH: 0

// Boost or cut the attack and the sustain of hits. Uses a short look-ahead
// through the whole selection, so the attack boost lands on the first sample.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[6] = {
    PTFX_PARAM_INT("Attack", -100.0f, 100.0f, 50.0f, 5.0f, "%"),
    PTFX_PARAM_INT("Sustain", -100.0f, 100.0f, 0.0f, 5.0f, "%"),
    PTFX_PARAM_LIST("Speed", 1, "Fast|Medium|Slow"),
    PTFX_PARAM_LIST("Link", 0, "Stereo|L/R"),
    PTFX_PARAM_LIST("Clip", 1, "Off|Soft"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

#define LOOKAHEAD 64u

static const PtfxHostApi* s_host;
static float s_p[6];
static float s_fast[2], s_slow[2], s_gainSm[2];
static uint32_t s_pos; // samples processed inside the selection

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    (void)scratch_mem;
    (void)scratch_size;
    s_host = host;
    for (int i = 0; i < 6; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    for (int c = 0; c < 2; c++)
    {
        s_fast[c] = s_slow[c] = 0.0f;
        s_gainSm[c] = 1.0f;
    }
    s_pos = 0;
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 6)
        s_p[index] = value;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels)
{
    if (!out || !out[0] || samples == 0)
        return 0;
    const PtfxHostApi* h = s_host;
    const float att = s_p[0] * 0.01f;
    const float sus = s_p[1] * 0.01f;
    const int speed = (int)(s_p[2] + 0.5f);
    const int linked = s_p[3] < 0.5f;
    const int clip = s_p[4] >= 0.5f;
    const float outGain = sf_db(s_p[5], h);

    // envelope times (ms): fast follower attack, slow follower attack, release
    static const float fastMs[3] = { 0.5f, 1.0f, 2.0f };
    static const float slowMs[3] = { 10.0f, 25.0f, 60.0f };
    static const float relMs[3] = { 60.0f, 150.0f, 400.0f };
    const float kFastA = 1.0f - h->expf(-1000.0f / (fastMs[speed] * SF_SR));
    const float kSlowA = 1.0f - h->expf(-1000.0f / (slowMs[speed] * SF_SR));
    const float kRel = 1.0f - h->expf(-1000.0f / (relMs[speed] * SF_SR));
    const float kSusRel = 1.0f - h->expf(-1000.0f / (relMs[speed] * 4.0f * SF_SR));
    const float kGain = 1.0f - h->expf(-1000.0f / (0.3f * SF_SR));

    // look-ahead source (Snake Leg firmware); without it the detector runs on
    // the current sample, which is only a hair later.
    uint32_t srcLen[2];
    const int16_t* src[2];
    src[0] = sf_source(h, 0, &srcLen[0]);
    src[1] = sf_source(h, 1, &srcLen[1]);

    for (uint32_t i = 0; i < samples; i++)
    {
        int haveIn = in && (in[0] || in[1]);
        float det[2];
        for (int c = 0; c < 2; c++)
        {
            float v = 0.0f;
            if (haveIn)
            {
                uint32_t p = s_pos + LOOKAHEAD;
                if (src[c] && p < srcLen[c])
                    v = (float)src[c][p];
                else if (!src[c])
                    v = sf_in(in, (uint8_t)c, i);
            }
            det[c] = sf_abs(v) * (1.0f / 32768.0f);
        }
        if (linked)
        {
            float m = det[0] > det[1] ? det[0] : det[1];
            det[0] = det[1] = m;
        }
        for (uint8_t c = 0; c < channels && c < 2; c++)
        {
            float d = det[c];
            s_fast[c] += (d > s_fast[c] ? kFastA : kRel) * (d - s_fast[c]);
            s_slow[c] += (d > s_slow[c] ? kSlowA : kSusRel) * (d - s_slow[c]);
            // attack: how far the fast envelope is above the slow one (in dB)
            float f = s_fast[c] + 1e-6f, sl = s_slow[c] + 1e-6f;
            float diffDb = 20.0f * h->log10f(f / sl);
            if (diffDb < 0.0f)
                diffDb = 0.0f;
            float gDb = att * diffDb * 1.2f;
            // sustain: when the fast envelope sits under the slow one, the hit is decaying
            float tailDb = 20.0f * h->log10f(sl / f);
            if (tailDb < 0.0f)
                tailDb = 0.0f;
            if (tailDb > 24.0f)
                tailDb = 24.0f;
            gDb += sus * tailDb * 0.5f;
            gDb = sf_clamp(gDb, -24.0f, 18.0f);
            float g = sf_db(gDb, h);
            s_gainSm[c] += kGain * (g - s_gainSm[c]);
            if (!out[c])
                continue;
            float x = sf_in(in, c, i) * s_gainSm[c] * outGain;
            if (clip)
                x = sf_softclip(x * (1.0f / 32768.0f) * 1.1f) * 32768.0f / 1.1f;
            out[c][i] = sf_to16(x);
        }
        if (haveIn)
            s_pos++;
    }
    return (int32_t)samples;
}
