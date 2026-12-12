// PTFX_NAME: Saturator
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO
// PTFX_SCRATCH: 16384

// Analog or Tape saturation. Analog = clean soft clipping with a little warmth;
// Tape = uneven clipping, bass bump, top-end loss, wow & flutter and hiss.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[8] = {
    PTFX_PARAM_LIST("Mode", 1, "Analog|Tape"),
    PTFX_PARAM_INT("Drive", 0.0f, 100.0f, 40.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Tone", -100.0f, 100.0f, 0.0f, 5.0f, ""),
    PTFX_PARAM_INT("Wow", 0.0f, 100.0f, 20.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Flutter", 0.0f, 100.0f, 15.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Hiss", 0.0f, 100.0f, 0.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Output", -12.0f, 12.0f, 0.0f, 1.0f, "dB")
};

#define WOW_LEN 4096u // power of two

typedef struct
{
    float line[2][WOW_LEN];
} SatMem;

static const PtfxHostApi* s_host;
static SatMem* s_mem;
static float s_p[8];
static uint32_t s_head, s_rng;
static float s_wowPh, s_flutPh, s_wowRand, s_wowRandTarget;
static SfAdaa s_adaa[2];
static SfBiquadState s_bump[2], s_tilt[2], s_rolloff[2], s_dc[2], s_hissLp[2];

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(SatMem)) ? (SatMem*)scratch_mem : 0;
    for (int i = 0; i < 8; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    s_head = 0;
    s_rng = 0x1234567u;
    s_wowPh = s_flutPh = s_wowRand = s_wowRandTarget = 0.0f;
    for (int c = 0; c < 2; c++)
    {
        s_adaa[c].prev = 0.0f;
        s_bump[c].z1 = s_bump[c].z2 = 0.0f;
        s_tilt[c].z1 = s_tilt[c].z2 = 0.0f;
        s_rolloff[c].z1 = s_rolloff[c].z2 = 0.0f;
        s_dc[c].z1 = s_dc[c].z2 = 0.0f;
        s_hissLp[c].z1 = s_hissLp[c].z2 = 0.0f;
    }
    if (s_mem && host && host->memset)
        host->memset(s_mem, 0, sizeof(SatMem));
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
    const int tape = s_p[0] >= 0.5f;
    const float drive = s_p[1] * 0.01f;
    const float tone = s_p[2] * 0.01f;
    const float wow = tape ? s_p[3] * 0.01f : 0.0f;
    const float flut = tape ? s_p[4] * 0.01f : 0.0f;
    const float hiss = s_p[5] * 0.01f;
    const float mix = s_p[6] * 0.01f;
    const float outGain = sf_db(s_p[7], h);

    // up to +30 dB into the clipper, level compensated so Drive mostly changes colour
    const float preGain = sf_db(drive * 30.0f, h);
    // keep a -6 dBFS signal at the same level whatever the Drive
    const float post = 0.5f / sf_softclip(preGain * 0.5f);
    const float bias = tape ? 0.3f * drive : 0.05f * drive;
    const float biasOut = sf_softclip(bias);

    SfBiquad bump, tilt, rolloff, dc, hissLp;
    sf_biquad_set(&bump, SF_BQ_PEAK, 95.0f, 0.9f, tape ? 1.5f + 2.5f * drive : 0.5f * drive, h);
    // Tone tilts the top end: + brighter, - darker
    sf_biquad_set(&tilt, SF_BQ_HIGHSHELF, 2500.0f, 0.7f, tone * 8.0f, h);
    sf_biquad_set(&rolloff, SF_BQ_LP, tape ? 16000.0f - 6000.0f * drive : 19000.0f, 0.6f, 0.0f, h);
    sf_biquad_set(&dc, SF_BQ_HP, 12.0f, 0.7f, 0.0f, h);
    sf_biquad_set(&hissLp, SF_BQ_LP, 9000.0f, 0.7f, 0.0f, h);
    const float hissAmp = hiss * hiss * 900.0f; // int16 units, up to about -31 dBFS

    const float wowDepth = wow * 40.0f;   // samples
    const float flutDepth = flut * 2.5f;  // samples
    const float wowInc = SF_TWO_PI * 0.55f / SF_SR;
    const float flutInc = SF_TWO_PI * 7.3f / SF_SR;
    const int useLine = s_mem && (wowDepth > 0.0f || flutDepth > 0.0f);

    for (uint32_t i = 0; i < samples; i++)
    {
        float mod = 0.0f;
        if (useLine)
        {
            s_wowPh += wowInc;
            s_flutPh += flutInc;
            if (s_wowPh > SF_TWO_PI) s_wowPh -= SF_TWO_PI;
            if (s_flutPh > SF_TWO_PI) s_flutPh -= SF_TWO_PI;
            if ((i & 1023u) == 0)
                s_wowRandTarget = sf_rand(&s_rng);
            s_wowRand += 0.0002f * (s_wowRandTarget - s_wowRand);
            mod = 2.0f + wowDepth * (1.0f + 0.8f * h->sinf(s_wowPh) + 0.2f * s_wowRand) +
                  flutDepth * (1.0f + h->sinf(s_flutPh));
        }
        for (uint8_t c = 0; c < channels && c < 2; c++)
        {
            if (!out[c])
                continue;
            float x = sf_in(in, c, i);
            float dryX = x;
            if (useLine)
            {
                s_mem->line[c][s_head & (WOW_LEN - 1)] = x;
                float rd = mod;
                uint32_t w = (uint32_t)rd;
                float fr = rd - (float)w;
                float a = s_mem->line[c][(s_head - w) & (WOW_LEN - 1)];
                float b = s_mem->line[c][(s_head - w - 1) & (WOW_LEN - 1)];
                x = a + (b - a) * fr;
            }
            x = sf_biquad(&bump, &s_bump[c], x);
            float u = x * (1.0f / 32768.0f) * preGain + bias;
            float y = (sf_adaa_clip(&s_adaa[c], u, h) - biasOut) * post * 32768.0f;
            y = sf_biquad(&dc, &s_dc[c], y);
            y = sf_biquad(&rolloff, &s_rolloff[c], y);
            y = sf_biquad(&tilt, &s_tilt[c], y);
            if (hissAmp > 0.0f)
                y += sf_biquad(&hissLp, &s_hissLp[c], sf_rand(&s_rng) * hissAmp);
            float o = (dryX * (1.0f - mix) + y * mix) * outGain;
            out[c][i] = sf_to16(o);
        }
        s_head++;
    }
    return (int32_t)samples;
}
