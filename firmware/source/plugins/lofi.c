// PTFX_NAME: Lo-Fi
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO
// PTFX_SCRATCH: 32768

// Sample-rate and bit reduction, vinyl crackle, wobble and a tone filter.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[8] = {
    PTFX_PARAM_INT("Rate", 1000.0f, 44100.0f, 22050.0f, 250.0f, "Hz"),
    PTFX_PARAM_INT("Bits", 3.0f, 16.0f, 12.0f, 1.0f, ""),
    PTFX_PARAM_INT("Crackle", 0.0f, 100.0f, 25.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Wobble", 0.0f, 100.0f, 20.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Tone", 500.0f, 20000.0f, 7000.0f, 100.0f, "Hz"),
    PTFX_PARAM_INT("Noise", 0.0f, 100.0f, 10.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

#define WOB_LEN 8192u

typedef struct
{
    float line[2][WOB_LEN];
} LofiMem;

static const PtfxHostApi* s_host;
static LofiMem* s_mem;
static float s_p[8];
static uint32_t s_head, s_rng;
static float s_phase, s_held[2], s_wobPh, s_drift, s_driftT;
static float s_crackEnv, s_crackAmp;
static SfBiquadState s_aa[2][2], s_tone[2][2], s_hp[2], s_noiseLp[2], s_crackBp;

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(LofiMem)) ? (LofiMem*)scratch_mem : 0;
    for (int i = 0; i < 8; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    s_head = 0;
    s_rng = 0xBEEF123u;
    s_phase = s_wobPh = s_drift = s_driftT = 0.0f;
    s_crackEnv = s_crackAmp = 0.0f;
    s_crackBp.z1 = s_crackBp.z2 = 0.0f;
    for (int c = 0; c < 2; c++)
    {
        s_held[c] = 0.0f;
        for (int k = 0; k < 2; k++)
        {
            s_aa[c][k].z1 = s_aa[c][k].z2 = 0.0f;
            s_tone[c][k].z1 = s_tone[c][k].z2 = 0.0f;
        }
        s_hp[c].z1 = s_hp[c].z2 = 0.0f;
        s_noiseLp[c].z1 = s_noiseLp[c].z2 = 0.0f;
    }
    if (s_mem && host && host->memset)
        host->memset(s_mem, 0, sizeof(LofiMem));
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 8)
        s_p[index] = value;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels)
{
    if (!out || !out[0] || samples == 0)
        return 0;
    const PtfxHostApi* h = s_host;
    const float rate = sf_clamp(s_p[0], 1000.0f, 44100.0f);
    const int bits = (int)(s_p[1] + 0.5f);
    const float crackle = s_p[2] * 0.01f;
    const float wobble = s_p[3] * 0.01f;
    const float toneHz = s_p[4];
    const float noise = s_p[5] * 0.01f;
    const float mix = s_p[6] * 0.01f;
    const float outGain = sf_db(s_p[7], h);

    // anti-alias before the rate reduction, so it sounds like an old sampler
    SfBiquad aa, tone, hp, noiseLp, crackBp;
    sf_biquad_set(&aa, SF_BQ_LP, rate * 0.45f, 0.707f, 0.0f, h);
    sf_biquad_set(&tone, SF_BQ_LP, toneHz, 0.707f, 0.0f, h);
    sf_biquad_set(&hp, SF_BQ_HP, 40.0f + 60.0f * crackle, 0.707f, 0.0f, h);
    sf_biquad_set(&noiseLp, SF_BQ_LP, 5000.0f, 0.707f, 0.0f, h);
    sf_biquad_set(&crackBp, SF_BQ_PEAK, 3000.0f, 1.0f, 6.0f, h);
    const float step = rate / SF_SR;
    const float levels = (bits >= 16) ? 0.0f : (float)(1 << (bits - 1));
    const float noiseAmp = noise * noise * 1200.0f;
    // crackle: random clicks, more and louder as the control goes up
    const float clickProb = crackle * crackle * 0.0012f;
    const float wobDepth = wobble * 90.0f;
    const int useLine = s_mem && wobDepth > 0.0f;

    for (uint32_t i = 0; i < samples; i++)
    {
        float mod = 0.0f;
        if (useLine)
        {
            s_wobPh += SF_TWO_PI * 0.45f / SF_SR;
            if (s_wobPh > SF_TWO_PI) s_wobPh -= SF_TWO_PI;
            if ((i & 2047u) == 0)
                s_driftT = sf_rand(&s_rng);
            s_drift += 0.00008f * (s_driftT - s_drift);
            mod = 2.0f + wobDepth * (1.0f + 0.7f * h->sinf(s_wobPh) + 0.3f * s_drift);
        }
        // crackle event
        float crack = 0.0f;
        if (crackle > 0.0f)
        {
            float r = sf_rand(&s_rng);
            if (r > 1.0f - 2.0f * clickProb)
            {
                s_crackAmp = (0.3f + 0.7f * sf_abs(sf_rand(&s_rng))) * 9000.0f * crackle;
                s_crackEnv = 1.0f;
            }
            if (s_crackEnv > 0.001f)
            {
                crack = sf_biquad(&crackBp, &s_crackBp, sf_rand(&s_rng) * s_crackAmp * s_crackEnv);
                s_crackEnv *= 0.82f;
            }
            // constant surface rumble
            crack += sf_rand(&s_rng) * 60.0f * crackle;
        }

        s_phase += step;
        int hold = 1;
        if (s_phase >= 1.0f)
        {
            s_phase -= 1.0f;
            hold = 0;
        }
        for (uint8_t c = 0; c < channels && c < 2; c++)
        {
            if (!out[c])
                continue;
            float x = sf_in(in, c, i);
            float dryX = x;
            if (useLine)
            {
                s_mem->line[c][s_head & (WOB_LEN - 1)] = x;
                uint32_t w = (uint32_t)mod;
                float fr = mod - (float)w;
                float a = s_mem->line[c][(s_head - w) & (WOB_LEN - 1)];
                float b = s_mem->line[c][(s_head - w - 1) & (WOB_LEN - 1)];
                x = a + (b - a) * fr;
            }
            if (rate < 44000.0f)
            {
                x = sf_biquad(&aa, &s_aa[c][0], x);
                x = sf_biquad(&aa, &s_aa[c][1], x);
                if (!hold)
                    s_held[c] = x;
                x = s_held[c];
            }
            if (levels > 0.0f)
            {
                float q = x * (1.0f / 32768.0f) * levels;
                // round to the nearest step
                float r = (float)(int32_t)(q + (q >= 0.0f ? 0.5f : -0.5f));
                x = r / levels * 32768.0f;
            }
            if (noiseAmp > 0.0f)
                x += sf_biquad(&noiseLp, &s_noiseLp[c], sf_rand(&s_rng) * noiseAmp);
            x += crack;
            x = sf_biquad(&tone, &s_tone[c][0], x);
            x = sf_biquad(&hp, &s_hp[c], x);
            out[c][i] = sf_to16((dryX * (1.0f - mix) + x * mix) * outGain);
        }
        s_head++;
    }
    return (int32_t)samples;
}
