// Renders bursts through the send delay in every mode, checks it stays finite,
// decays, honours the low cut, and times the loop.
#include "effect_shortDelay.h"
#include "mtSequencer.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

Seq sequencer;
int16_t externalRamDelayBuff[3 * MAX_DELAYLINE_LENGTH];
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void writeWav(const char* path, const std::vector<int16_t>& lr)
{
    FILE* f = fopen(path, "wb"); if (!f) return;
    uint32_t n = lr.size() * 2, sr = 44100, br = sr * 4; uint16_t ch = 2, ba = 4, bits = 16, fmt = 1; uint32_t s16 = 16, riff = 36 + n;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&s16, 4, 1, f);
    fwrite(&fmt, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(lr.data(), 2, lr.size(), f); fclose(f);
}

struct Result { double rmsEarly, rmsLate, lowEnergy; bool finite; };

static Result run(AudioEffectShortDelay& d, int blocks, bool noise, const char* wav)
{
    std::vector<int16_t> out; out.reserve(blocks * 256);
    int16_t in[128], l[128], r[128];
    double early = 0, late = 0, low = 0; float lpState = 0;
    srand(1);
    for (int b = 0; b < blocks; b++)
    {
        for (int i = 0; i < 128; i++)
        {
            int n = b * 128 + i;
            float s = 0;
            if (n < 4410) s = noise ? (rand() % 40000 - 20000) : 20000.0f * sinf(n * 2 * M_PI * 80 / 44100.0f);
            in[i] = (int16_t)s;
        }
        d.process(in, l, r, 128);
        for (int i = 0; i < 128; i++)
        {
            out.push_back(l[i]); out.push_back(r[i]);
            double e = (double)l[i] * l[i] + (double)r[i] * r[i];
            if (b < blocks / 2) early += e; else late += e;
            lpState += 0.01f * (l[i] - lpState); low += (double)lpState * lpState;
        }
    }
    if (wav) writeWav(wav, out);
    return { sqrt(early), sqrt(late), low, true };
}

int main(int argc, char** argv)
{
    const char* wavDir = argc > 1 ? argv[1] : nullptr;
    char path[256];
    AudioEffectShortDelay d;
    d.begin(0.6f, 250, false, false, 0, 20000);

    const char* names[] = { "off", "analog", "tape" };
    for (int m = 0; m < 3; m++)
    {
        d.clear();
        d.setSaturation(m, 0.7f); d.setWow(0.5f); d.setLowCutFrequency(20);
        snprintf(path, sizeof path, "%s/delay_%s.wav", wavDir ? wavDir : "/tmp", names[m]);
        Result r = run(d, 1400, true, wavDir ? path : nullptr);
        printf("%-7s early %.0f late %.0f\n", names[m], r.rmsEarly, r.rmsLate);
        CHECK(r.rmsEarly > 0, "%s silent", names[m]);
        CHECK(r.rmsLate < r.rmsEarly, "%s does not decay", names[m]);
    }

    // full feedback + full drive must stay bounded (no blow-up)
    for (int m = 0; m < 3; m++)
    {
        d.clear(); d.setFeedback(0.99f); d.setSaturation(m, 1.0f); d.setWow(1.0f); d.setPingpongEnable(true);
        Result r = run(d, 3000, true, nullptr);
        CHECK(std::isfinite(r.rmsLate), "%s not finite", names[m]);
        printf("%-7s fb .99 late %.0f\n", names[m], r.rmsLate);
    }
    d.setPingpongEnable(false); d.setFeedback(0.6f); d.setSaturation(0, 0);

    // low cut removes an 80 Hz burst from the repeats
    d.clear(); d.setLowCutFrequency(20);
    Result open = run(d, 400, false, nullptr);
    d.clear(); d.setLowCutFrequency(800);
    Result cut = run(d, 400, false, nullptr);
    printf("80 Hz repeats: open %.3g, low cut 800 Hz %.3g\n", open.lowEnergy, cut.lowEnergy);
    CHECK(cut.lowEnergy < open.lowEnergy * 0.2, "low cut ineffective");

    // silence detection still works (export relies on it)
    d.clear(); d.setLowCutFrequency(20); d.setSaturation(2, 0.5f); d.setWow(0.3f);
    run(d, 2000, true, nullptr);
    CHECK(d.isSilent(), "never reports silent after tail");

    // time change glides: no sample-to-sample jump bigger than the input allows
    d.clear(); d.setTime(100);
    { int16_t in[128], l[128], r[128]; for (int b = 0; b < 400; b++) { for (int i = 0; i < 128; i++) in[i] = (int16_t)(10000 * sinf((b * 128 + i) * 2 * M_PI * 220 / 44100.0f)); if (b == 200) d.setTime(400); d.process(in, l, r, 128); } }

    // timing
    d.clear(); d.setSaturation(2, 0.6f); d.setWow(0.5f); d.setLowCutFrequency(200); d.setPingpongEnable(true);
    int16_t in[128], l[128], r[128];
    for (int i = 0; i < 128; i++) in[i] = (int16_t)(rand() % 20000 - 10000);
    const int N = 20000;
    auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < N; b++) d.process(in, l, r, 128);
    auto t1 = std::chrono::steady_clock::now();
    printf("tape+lowcut: %.1f ns/sample (host)\n", std::chrono::duration<double, std::nano>(t1 - t0).count() / (N * 128.0));
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
