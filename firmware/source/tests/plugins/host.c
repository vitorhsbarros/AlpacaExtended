// Host-side runner for Snake Leg .ptfx sources: feeds a WAV (or a built-in
// test signal) through a plugin the way mtEffectModular does (8192-sample
// blocks, prepend/append areas with no input) and writes the result.
// usage: host out.wav [p0 p1 ... p11]   (unset params keep their defaults)
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "tracker_plugin.h"

extern const PluginParam PLUGIN_PARAMS[];
void plugin_init(void*, uint32_t, const PtfxHostApi*);
void plugin_set_param(uint8_t, float);
int32_t plugin_process_block(const int16_t**, int16_t**, uint32_t, uint8_t);
#ifndef NPARAMS
#error define NPARAMS
#endif
#ifndef SCRATCH
#define SCRATCH (640 * 1024)
#endif

static uint32_t g_pre, g_app;
static void setExtra(uint32_t p, uint32_t a) { g_pre = p; g_app = a; }
static int16_t* g_src[2];
static uint32_t g_len;
static float getTempo(void) { return 120.0f; }
static const int16_t* getSource(uint8_t ch, uint32_t* len) { *len = g_len; return g_src[ch > 1 ? 0 : ch]; }

static void writeWav(const char* path, int16_t* l, int16_t* r, uint32_t n)
{
    FILE* f = fopen(path, "wb");
    uint32_t bytes = n * 4, sr = 44100, br = sr * 4, s16 = 16, riff = 36 + bytes;
    uint16_t ch = 2, ba = 4, bits = 16, fmt = 1;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&s16, 4, 1, f);
    fwrite(&fmt, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
    for (uint32_t i = 0; i < n; i++) { fwrite(&l[i], 2, 1, f); fwrite(&r[i], 2, 1, f); }
    fclose(f);
}

int main(int argc, char** argv)
{
    // test signal: 4 s, kick + snare-ish noise + a chord stab every beat at 120 BPM
    g_len = 44100 * 4;
    for (int c = 0; c < 2; c++) g_src[c] = calloc(g_len, 2);
    srand(3);
    for (uint32_t i = 0; i < g_len; i++)
    {
        float t = (float)(i % 22050) / 44100.0f;
        int beat = i / 22050;
        float kick = (beat % 2 == 0) ? sinf(2 * 3.14159f * (50 + 120 * expf(-t * 30)) * t) * expf(-t * 8) : 0;
        float sn = (beat % 2 == 1) ? ((rand() % 2000 - 1000) / 1000.0f) * expf(-t * 18) : 0;
        float chord = 0;
        float fr[3] = { 220.0f, 277.18f, 329.63f };
        for (int k = 0; k < 3; k++) chord += sinf(2 * 3.14159f * fr[k] * t) * expf(-t * 4) * 0.25f;
        float l = 0.6f * kick + 0.35f * sn + chord, r = 0.6f * kick + 0.3f * sn + chord * 0.8f;
        g_src[0][i] = (int16_t)(l * 20000); g_src[1][i] = (int16_t)(r * 20000);
    }
    PtfxHostApi h = { 44100, sinf, cosf, tanf, tanhf, powf, expf, sqrtf, logf, log10f, fminf, fmaxf, fabsf,
                      memcpy, memset, rand, setExtra, PTFX_EXT_MAGIC, getTempo, getSource };
    void* scratch = calloc(1, SCRATCH);
    float vals[12];
    for (int i = 0; i < NPARAMS; i++) vals[i] = PLUGIN_PARAMS[i].default_val;
    for (int i = 2; i < argc && i - 2 < NPARAMS; i++) if (strcmp(argv[i], "-")) vals[i - 2] = atof(argv[i]);
    // same order as mtEffectModular::startProcess
    g_pre = g_app = 0;
    plugin_init(scratch, SCRATCH, &h);
    for (int i = 0; i < 12; i++) plugin_set_param(i, i < NPARAMS ? vals[i] : 0.0f);
    uint32_t total = g_pre + g_len + g_app;
    int16_t* o[2] = { calloc(total, 2), calloc(total, 2) };
    uint32_t done = 0;
    clock_t c0 = clock();
    while (done < total)
    {
        uint32_t bs = total - done > 8192 ? 8192 : total - done;
        const int16_t* ip[2] = { 0, 0 };
        if (done < g_pre) { if (bs > g_pre - done) bs = g_pre - done; }
        else if (done < g_pre + g_len)
        {
            if (bs > g_pre + g_len - done) bs = g_pre + g_len - done;
            ip[0] = g_src[0] + (done - g_pre); ip[1] = g_src[1] + (done - g_pre);
        }
        int16_t* op[2] = { o[0] + done, o[1] + done };
        int32_t n = plugin_process_block(ip, op, bs, 2);
        if (n <= 0) { printf("process returned %d\n", n); return 1; }
        done += n;
    }
    double secs = (double)(clock() - c0) / CLOCKS_PER_SEC;
    double peak = 0, sum = 0;
    for (uint32_t i = 0; i < total; i++) { double a = fabs((double)o[0][i]); if (a > peak) peak = a; sum += (double)o[0][i] * o[0][i]; }
    printf("%s: %u+%u+%u samples, peak %.0f, rms %.0f, host %.0f ms\n", argv[1], g_pre, g_len, g_app, peak, sqrt(sum / total), secs * 1000);
    writeWav(argv[1], o[0], o[1], total);
    return 0;
}
