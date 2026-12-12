// PTFX_NAME: Delay+
// PTFX_AUTHOR: Snake Leg
// PTFX_FLAGS: EFFECT, STEREO, MAKES_STEREO
// PTFX_SCRATCH: 529216

// Stereo delay with Mix, Low cut / High cut in the repeats, tempo sync,
// Analog or Tape saturation and tape wow. Same controls as the Master Delay.
#include "snake_fx.h"

const PluginParam PLUGIN_PARAMS[12] = {
    PTFX_PARAM_INT("Time", 10.0f, 3000.0f, 375.0f, 5.0f, "ms"),
    PTFX_PARAM_LIST("Sync", 0, "Off|On"),
    PTFX_PARAM_LIST("Rate", 5, "1/1|1/2D|1/2|1/2T|1/4D|1/4|1/4T|1/8D|1/8|1/8T|1/16D|1/16|1/16T|1/32"),
    PTFX_PARAM_INT("Fdbk", 0.0f, 95.0f, 45.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Mix", 0.0f, 100.0f, 35.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Low cut", 20.0f, 2000.0f, 20.0f, 10.0f, "Hz"),
    PTFX_PARAM_INT("Hi cut", 1000.0f, 20000.0f, 20000.0f, 100.0f, "Hz"),
    PTFX_PARAM_LIST("Satur", 0, "Off|Analog|Tape"),
    PTFX_PARAM_INT("Drive", 0.0f, 100.0f, 40.0f, 1.0f, "%"),
    PTFX_PARAM_INT("Wow", 0.0f, 100.0f, 0.0f, 1.0f, "%"),
    PTFX_PARAM_LIST("PingPng", 0, "Off|On"),
    PTFX_PARAM_LIST("Tail", 0, "Ring Out|Cut Off")
};

// beats (quarter notes) per rate entry
static const float kRateBeats[14] = { 4.0f, 3.0f, 2.0f, 1.333333f, 1.5f, 1.0f, 0.666667f,
                                      0.75f, 0.5f, 0.333333f, 0.375f, 0.25f, 0.166667f,
                                      0.125f };

#define MAX_DELAY 132300u // 3 s
#define MAX_TAIL 441000u  // 10 s

typedef struct
{
    int16_t line[2][MAX_DELAY];
} DelayMem;

typedef struct
{
    float lpIn, lpOut, hpIn, hpOut, tape;
} ChState;

static const PtfxHostApi* s_host;
static DelayMem* s_mem;
static uint32_t s_head;
static float s_p[12];
static ChState s_ch[2];
static float s_wowPhase, s_flutPhase;
static SfAdaa s_adaa[2];

static float delaySamples(void)
{
    float ms = s_p[0];
    if (s_p[1] >= 0.5f)
    {
        int r = (int)(s_p[2] + 0.5f);
        if (r < 0) r = 0;
        if (r > 13) r = 13;
        ms = 60000.0f / sf_tempo(s_host) * kRateBeats[r];
    }
    float d = ms * 44.1f;
    return sf_clamp(d, 2.0f, (float)(MAX_DELAY - 200));
}

static void updateTail(void)
{
    if (!s_host || !s_host->set_extra_samples)
        return;
    float fb = s_p[3] * 0.01f;
    float mix = s_p[4] * 0.01f;
    if (s_p[11] >= 0.5f || mix <= 0.0f)
    {
        s_host->set_extra_samples(0, 0);
        return;
    }
    uint32_t repeats = 1;
    float g = mix;
    while (g * fb >= 0.003f && repeats < 40)
    {
        g *= fb;
        repeats++;
    }
    float tail = (float)repeats * delaySamples() + 4410.0f;
    if (tail > (float)MAX_TAIL)
        tail = (float)MAX_TAIL;
    s_host->set_extra_samples(0, (uint32_t)tail);
}

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host)
{
    s_host = host;
    s_mem = (scratch_mem && scratch_size >= sizeof(DelayMem)) ? (DelayMem*)scratch_mem : 0;
    s_head = 0;
    for (int i = 0; i < 12; i++)
        s_p[i] = PLUGIN_PARAMS[i].default_val;
    for (int c = 0; c < 2; c++)
    {
        s_ch[c].lpIn = s_ch[c].lpOut = s_ch[c].hpIn = s_ch[c].hpOut = s_ch[c].tape = 0.0f;
        s_adaa[c].prev = 0.0f;
    }
    s_wowPhase = 0.0f;
    s_flutPhase = 0.0f;
    if (s_mem && host && host->memset)
        host->memset(s_mem, 0, sizeof(DelayMem));
    updateTail();
}

void plugin_set_param(uint8_t index, float value)
{
    if (index < 12)
        s_p[index] = value;
    updateTail();
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels)
{
    if (!out || !out[0] || samples == 0)
        return 0;
    if (!s_mem)
    {
        for (uint8_t c = 0; c < channels; c++)
            if (out[c])
                for (uint32_t i = 0; i < samples; i++)
                    out[c][i] = (int16_t)sf_in(in, c, i);
        return (int32_t)samples;
    }

    const PtfxHostApi* h = s_host;
    const float fb = s_p[3] * 0.01f;
    const float mix = s_p[4] * 0.01f;
    const float dry = 1.0f - mix;
    const int mode = (int)(s_p[7] + 0.5f);
    const float drive = s_p[8] * 0.01f;
    const float wow = (mode == 2) ? s_p[9] * 0.01f : 0.0f;
    const int pingpong = s_p[10] >= 0.5f;

    // filters
    float lowCut = s_p[5];
    float hp = (lowCut > 20.5f) ? h->expf(-SF_TWO_PI * lowCut / SF_SR) : 1.0f;
    int doHp = lowCut > 20.5f;
    float Qc = SF_TWO_PI * sf_clamp(s_p[6], 100.0f, 20000.0f) / SF_SR;
    float yy = h->cosf(Qc) / (1.0f + h->sinf(Qc));
    float lpA0 = (1.0f - yy) * 0.5f, lpB1 = -yy;
    float tapeK = sf_lp_coeff(14000.0f - 8000.0f * drive, h);
    // Drive in dB (0..+24) so each step changes the colour by the same amount, and the first
    // quarter fades the saturated signal in, so 0 % is clean and there is no jump at Off -> on.
    float gain = h->powf(10.0f, drive * 24.0f / 20.0f);
    float inv = 1.0f / gain;
    float blend = drive < 0.25f ? drive * 4.0f : 1.0f;
    float bias = (mode == 2) ? 0.25f * drive : 0.0f;
    float biasOut = sf_softclip(bias);

    float d = delaySamples();
    float wowDepth = wow * 60.0f;
    float wowInc = SF_TWO_PI * 0.7f / SF_SR, flutInc = SF_TWO_PI * 6.5f / SF_SR;

    for (uint32_t i = 0; i < samples; i++)
    {
        float m = 0.0f;
        if (wowDepth > 0.0f)
        {
            // phases advance per sample; sin evaluated every 32 samples is plenty
            s_wowPhase += wowInc;
            s_flutPhase += flutInc;
            if (s_wowPhase > SF_TWO_PI) s_wowPhase -= SF_TWO_PI;
            if (s_flutPhase > SF_TWO_PI) s_flutPhase -= SF_TWO_PI;
            m = wowDepth * (1.0f + 0.85f * h->sinf(s_wowPhase) + 0.04f * h->sinf(s_flutPhase));
        }
        float rd = d + m;
        uint32_t whole = (uint32_t)rd;
        float frac = rd - (float)whole;
        uint32_t i0 = (s_head + MAX_DELAY - whole) % MAX_DELAY;
        uint32_t i1 = (i0 + MAX_DELAY - 1) % MAX_DELAY;

        float wet[2];
        for (int c = 0; c < 2; c++)
        {
            float s0 = s_mem->line[c][i0], s1 = s_mem->line[c][i1];
            float x = s0 + (s1 - s0) * frac;
            ChState* st = &s_ch[c];
            float y = lpA0 * (x + st->lpIn) - lpB1 * st->lpOut;
            st->lpIn = x;
            st->lpOut = y;
            if (doHp)
            {
                float o = hp * (st->hpOut + y - st->hpIn);
                st->hpIn = y;
                st->hpOut = o;
                y = o;
            }
            if (mode == 2)
            {
                st->tape += tapeK * (y - st->tape);
                y = st->tape;
            }
            wet[c] = y;
        }

        float inL = sf_in(in, 0, i);
        float inR = (channels > 1) ? sf_in(in, 1, i) : inL;
        float wL, wR;
        if (pingpong)
        {
            float mono = 0.5f * (inL + inR);
            wL = mono + wet[1] * fb;
            wR = wet[0] * fb;
        }
        else
        {
            wL = inL + wet[0] * fb;
            wR = inR + wet[1] * fb;
        }
        if (mode != 0)
        {
            float sL = (sf_adaa_clip(&s_adaa[0], wL * (1.0f / 32768.0f) * gain + bias, h) - biasOut) * inv * 32768.0f;
            float sR = (sf_adaa_clip(&s_adaa[1], wR * (1.0f / 32768.0f) * gain + bias, h) - biasOut) * inv * 32768.0f;
            wL += (sL - wL) * blend;
            wR += (sR - wR) * blend;
        }
        s_mem->line[0][s_head] = sf_to16(wL);
        s_mem->line[1][s_head] = sf_to16(wR);
        s_head++;
        if (s_head >= MAX_DELAY)
            s_head = 0;

        out[0][i] = sf_to16(inL * dry + wet[0] * mix);
        if (channels > 1 && out[1])
            out[1][i] = sf_to16(inR * dry + wet[1] * mix);
    }
    return (int32_t)samples;
}
