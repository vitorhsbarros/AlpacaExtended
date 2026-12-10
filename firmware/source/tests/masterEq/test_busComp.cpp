// Host tests for the Alpaca master Bus Comp (core/libs/Audio/busComp.*). Run with ./run.sh.

#include "busComp.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace masterEq;

static const float kFs = 44117.64706f;
static int failures = 0;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            failures++;                                                                            \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)

static float toDb(float v)
{
    return 20.0f * std::log10(std::fmax(v, 1e-9f));
}

static BusCompSettings on(float thr = -10.0f, int ratio = 1, int attack = 4, int release = 4)
{
    BusCompSettings s;
    s.enabled = true;
    s.thresholdDb = thr;
    s.ratio = (uint8_t)ratio;
    s.attack = (uint8_t)attack;
    s.release = (uint8_t)release;
    return s;
}

// Runs a sine (amp, Hz) through for seconds, in 32-sample calls. Returns the output peak over the
// last 50 ms.
static float runSine(BusCompEngine& c, float amp, float hz, float seconds, float rightAmp = -1.0f)
{
    if (rightAmp < 0.0f)
        rightAmp = amp;
    static double phase = 0.0;
    int total = (int)(seconds * kFs);
    int tail = (int)(0.05f * kFs);
    float peak = 0.0f;
    float l[32], r[32];
    for (int done = 0; done < total; done += 32)
    {
        for (int i = 0; i < 32; i++)
        {
            float s = (float)std::sin(phase);
            phase += 2.0 * M_PI * hz / kFs;
            l[i] = amp * s;
            r[i] = rightAmp * s;
        }
        c.process(l, r, nullptr, nullptr, 32);
        if (done >= total - tail)
            for (int i = 0; i < 32; i++)
                peak = std::fmax(peak, std::fabs(l[i]));
    }
    return peak;
}

static void testStaticCurve()
{
    BusCompSettings s = on(-10.0f, 1);
    CHECK(std::fabs(busCompStaticGr(0.0f, s) - 7.5f) < 1e-4f, "4:1 at 0 dBFS: %.3f",
          busCompStaticGr(0.0f, s));
    CHECK(busCompStaticGr(-20.0f, s) == 0.0f, "below the knee");
    // Continuous across the knee edges.
    for (int r = 0; r < kBusCompRatios; r++)
    {
        s.ratio = (uint8_t)r;
        float k = busCompKneeDb(r);
        for (float edge : { -10.0f - k / 2, -10.0f + k / 2 })
        {
            float a = busCompStaticGr(edge - 1e-3f, s), b = busCompStaticGr(edge + 1e-3f, s);
            CHECK(std::fabs(a - b) < 2.5e-3f, "knee edge %d %.1f: %.4f vs %.4f", r, edge, a, b);
        }
        float prev = -1.0f;
        for (float l = -30.0f; l <= 10.0f; l += 0.25f)
        {
            float g = busCompStaticGr(l, s);
            CHECK(g >= prev - 1e-6f, "monotonic %d at %.2f", r, l);
            prev = g;
        }
    }
    s.ratio = 2;
    CHECK(std::fabs(busCompStaticGr(0.0f, s) - 9.0f) < 1e-4f, "10:1 at 0 dBFS");
}

static void testSteadyState()
{
    for (int rel = 0; rel < kBusCompReleases; rel++)
    {
        BusCompEngine c;
        c.init(kFs);
        c.set(on(-10.0f, 1, 0, rel));
        float out = runSine(c, 1.0f, 1000.0f, 3.0f);
        CHECK(std::fabs(toDb(out) + 7.5f) < 0.8f, "release %d: 0 dBFS sine -> %.2f dB (want -7.5)",
              rel, toDb(out));
    }
    BusCompEngine c;
    c.init(kFs);
    c.set(on(-10.0f, 1));
    float out = runSine(c, 0.1f, 1000.0f, 1.0f); // -20 dBFS, under the knee
    CHECK(std::fabs(toDb(out) + 20.0f) < 0.01f, "under threshold untouched: %.3f", toDb(out));
}

static void testOffIsBitExact()
{
    BusCompEngine c;
    c.init(kFs);
    BusCompSettings s = on(-20.0f, 2, 0, 0);
    s.enabled = false;
    c.set(s);
    float l[32], r[32], l0[32], r0[32];
    for (int i = 0; i < 32; i++)
    {
        l[i] = l0[i] = 0.9f * std::sin(i * 0.3f);
        r[i] = r0[i] = -0.8f * std::cos(i * 0.2f);
    }
    c.process(l, r, nullptr, nullptr, 32);
    bool same = true;
    for (int i = 0; i < 32; i++)
        same = same && l[i] == l0[i] && r[i] == r0[i];
    CHECK(same, "off leaves the samples untouched");
    CHECK(!c.active(), "off is inactive");
}

static void testLink()
{
    BusCompEngine c;
    c.init(kFs);
    c.set(on(-10.0f, 1, 0, 0));
    // Loud left, quiet right: both sides get the same gain.
    double phase = 0;
    float l[32], r[32];
    float ratio = 0;
    for (int b = 0; b < 2000; b++)
    {
        float inR[32];
        for (int i = 0; i < 32; i++)
        {
            float s = (float)std::sin(phase);
            phase += 2.0 * M_PI * 500.0 / kFs;
            l[i] = s;
            r[i] = inR[i] = 0.05f * s;
        }
        c.process(l, r, nullptr, nullptr, 32);
        if (b == 1999)
        {
            float pk = 0, pin = 0;
            for (int i = 0; i < 32; i++)
            {
                pk = std::fmax(pk, std::fabs(r[i]));
                pin = std::fmax(pin, std::fabs(inR[i]));
            }
            ratio = pk / pin;
        }
    }
    CHECK(std::fabs(toDb(ratio) + 7.5f) < 1.0f, "quiet side follows the loud side: %.2f dB",
          toDb(ratio));
}

// DC through the compressor: the output is the gain itself, so time constants read directly.
struct DcRun
{
    BusCompEngine c;
    std::vector<float> gainDb;
    void run(float level, float seconds)
    {
        int n = (int)(seconds * kFs) / 32;
        float l[32], r[32];
        for (int b = 0; b < n; b++)
        {
            for (int i = 0; i < 32; i++)
                l[i] = r[i] = level;
            c.process(l, r, nullptr, nullptr, 32);
            for (int i = 0; i < 32; i++)
                gainDb.push_back(toDb(l[i] / level));
        }
    }
};

static void testAttackRelease()
{
    {
        DcRun d;
        d.c.init(kFs);
        d.c.set(on(-10.0f, 1, 4, 1)); // 10 ms attack, 0.3 s release
        d.run(0.01f, 0.1f);
        size_t start = d.gainDb.size();
        d.run(1.0f, 0.5f);
        float at10 = -d.gainDb[start + (size_t)(0.010f * kFs)];
        CHECK(at10 > 3.5f && at10 < 6.0f, "attack 10 ms: %.2f dB after 10 ms (63%% of 7.5 = 4.7)",
              at10);
        float settled = -d.gainDb.back();
        CHECK(std::fabs(settled - 7.5f) < 0.05f, "DC settles at 7.5: %.3f", settled);
        start = d.gainDb.size();
        d.run(0.01f, 1.0f);
        float r300 = -d.gainDb[start + (size_t)(0.3f * kFs)];
        CHECK(r300 > 2.0f && r300 < 3.6f, "release 0.3 s: %.2f dB left after 0.3 s (37%% = 2.8)",
              r300);
    }
    {
        // Auto: a short burst lets go faster than a long one.
        float left[2];
        for (int k = 0; k < 2; k++)
        {
            DcRun d;
            d.c.init(kFs);
            d.c.set(on(-10.0f, 1, 0, kBusCompReleaseAuto));
            d.run(0.01f, 0.05f);
            d.run(1.0f, k == 0 ? 0.01f : 2.0f);
            size_t start = d.gainDb.size();
            d.run(0.01f, 0.5f);
            left[k] = -d.gainDb[start + (size_t)(0.2f * kFs)];
        }
        CHECK(left[0] < 0.5f * left[1], "auto release: short burst %.2f dB vs long %.2f dB left",
              left[0], left[1]);
    }
}

static void testHpfAndKey()
{
    BusCompEngine a, b;
    a.init(kFs);
    b.init(kFs);
    BusCompSettings s = on(-10.0f, 1, 0, 0);
    a.set(s);
    s.hpf = 3; // 150 Hz
    b.set(s);
    float outA = runSine(a, 1.0f, 40.0f, 1.0f);
    float outB = runSine(b, 1.0f, 40.0f, 1.0f);
    CHECK(toDb(outB) > toDb(outA) + 4.0f, "S/C HPF lets the low end through: %.2f vs %.2f",
          toDb(outB), toDb(outA));

    // External key: a loud key compresses a quiet programme.
    BusCompEngine c;
    c.init(kFs);
    c.set(on(-10.0f, 1, 0, 0));
    float l[32], r[32], kl[32], kr[32];
    for (int blk = 0; blk < 2000; blk++)
    {
        for (int i = 0; i < 32; i++)
        {
            l[i] = r[i] = 0.1f;
            kl[i] = kr[i] = 1.0f;
        }
        c.process(l, r, kl, kr, 32);
    }
    CHECK(std::fabs(toDb(l[31] / 0.1f) + 7.5f) < 0.1f, "keyed: %.2f dB", toDb(l[31] / 0.1f));
}

static void testMixMakeupAndSmoothness()
{
    {
        DcRun d;
        d.c.init(kFs);
        BusCompSettings s = on(-10.0f, 1, 0, 0);
        s.mix = 0.0f;
        s.makeupDb = 6.0f;
        d.c.set(s);
        d.run(1.0f, 0.5f);
        CHECK(std::fabs(d.gainDb.back()) < 1e-4f, "mix 0 is dry: %.5f", d.gainDb.back());
        s.mix = 1.0f;
        d.c.set(s);
        d.run(1.0f, 0.5f);
        CHECK(std::fabs(d.gainDb.back() + 1.5f) < 0.05f, "make-up 6 dB on 7.5 GR: %.3f",
              d.gainDb.back());
    }
    {
        // Switching on and off, changing threshold and make-up: the gain never jumps.
        BusCompEngine c;
        c.init(kFs);
        BusCompSettings s = on(-10.0f, 2, 0, 0);
        float prev = 1.0f, worst = 0.0f;
        float l[32], r[32];
        for (int blk = 0; blk < 6000; blk++)
        {
            if (blk == 500)
                c.set(s);
            if (blk == 2000)
            {
                s.makeupDb = 15.0f;
                c.set(s);
            }
            if (blk == 3000)
            {
                s.mix = 0.3f;
                c.set(s);
            }
            if (blk == 4000)
            {
                s.enabled = false;
                c.set(s);
            }
            for (int i = 0; i < 32; i++)
                l[i] = r[i] = 1.0f;
            c.process(l, r, nullptr, nullptr, 32);
            for (int i = 0; i < 32; i++)
            {
                // Attack 0.1 ms is meant to be fast: allow the compressor's own attack step.
                worst = std::fmax(worst, std::fabs(l[i] - prev));
                prev = l[i];
            }
        }
        CHECK(worst < 0.01f, "largest per-sample gain step %.4f", worst);
        CHECK(prev == 1.0f, "fully off at the end: %.6f", prev);
    }
}

static void testExtremes()
{
    BusCompEngine c;
    c.init(kFs);
    BusCompSettings s = on(-20.0f, 2, 0, 0);
    s.makeupDb = 15.0f;
    s.hpf = 1;
    c.set(s);
    float l[32], r[32];
    bool ok = true;
    for (int blk = 0; blk < 500; blk++)
    {
        for (int i = 0; i < 32; i++)
        {
            l[i] = (blk & 1) ? 100.0f : 0.0f;
            r[i] = (i & 1) ? -1e-30f : 50.0f;
        }
        c.process(l, r, nullptr, nullptr, 32);
        for (int i = 0; i < 32; i++)
            ok = ok && std::isfinite(l[i]) && std::isfinite(r[i]);
    }
    CHECK(ok, "extreme input stays finite");
}

static void testCost()
{
    BusCompEngine c;
    c.init(kFs);
    BusCompSettings s = on(-15.0f, 1, 2, kBusCompReleaseAuto);
    s.hpf = 2;
    s.mix = 0.8f;
    c.set(s);
    const int blocks = 40000;
    std::vector<float> src(32 * 64);
    for (size_t i = 0; i < src.size(); i++)
        src[i] = std::sin(i * 0.05f);
    std::vector<float> l(32), r(32);
    auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < blocks; b++)
    {
        const float* p = &src[(b & 63) * 32];
        for (int i = 0; i < 32; i++)
        {
            l[i] = p[i];
            r[i] = 0.7f * p[i];
        }
        c.process(l.data(), r.data(), nullptr, nullptr, 32);
    }
    auto t1 = std::chrono::steady_clock::now();
    double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / (blocks * 32.0);
    printf("bus comp: %.1f ns/sample on this host\n", ns);
}

// Color: off is unchanged, small signals keep their level, loud ones gain harmonics and get
// softened, the 2x path is sane, and nothing blows up.
static void testColor()
{
    // Color 0 = the same output as before Color existed (no colour stage runs).
    {
        BusCompEngine a, b;
        a.init(kFs);
        b.init(kFs);
        BusCompSettings s = on(-20.0f);
        a.set(s);
        s.colorHq = true; // quality alone changes nothing while Color is 0
        b.set(s);
        float la[32], ra[32], lb[32], rb[32];
        float maxDiff = 0.0f;
        for (int k = 0; k < 2000; k++)
        {
            for (int i = 0; i < 32; i++)
            {
                la[i] = lb[i] = 0.7f * std::sin((k * 32 + i) * 0.03f);
                ra[i] = rb[i] = 0.5f * std::sin((k * 32 + i) * 0.021f);
            }
            a.process(la, ra, nullptr, nullptr, 32);
            b.process(lb, rb, nullptr, nullptr, 32);
            for (int i = 0; i < 32; i++)
                maxDiff = std::fmax(maxDiff, std::fabs(la[i] - lb[i]) + std::fabs(ra[i] - rb[i]));
        }
        CHECK(maxDiff == 0.0f, "Color 0: outputs differ by %g", maxDiff);
    }
    for (int hq = 0; hq < 2; hq++)
    {
        // Quiet signal well below threshold: level within 0.2 dB with Color full.
        BusCompEngine c;
        c.init(kFs);
        BusCompSettings s = on(0.0f);
        s.color = 1.0f;
        s.colorHq = hq != 0;
        c.set(s);
        const float quiet = runSine(c, 0.05f, 1000.0f, 0.5f);
        CHECK(std::fabs(toDb(quiet / 0.05f)) < 0.2f, "Color %s: quiet level moved %.2f dB", hq ? "2x" : "1x",
              toDb(quiet / 0.05f));

        // Loud, compressed signal: harmonics appear (2nd), peaks stay bounded.
        BusCompEngine d;
        d.init(kFs);
        BusCompSettings t = on(-20.0f);
        t.makeupDb = 6.0f;
        t.color = 1.0f;
        t.colorHq = hq != 0;
        d.set(t);
        const int n = 8192;
        std::vector<float> out;
        float l[32], r[32];
        const double w = 2.0 * M_PI * 441.0 / kFs;
        for (int k = 0; k < 4096 * 4; k += 32)
        {
            for (int i = 0; i < 32; i++)
                l[i] = r[i] = 0.9f * (float)std::sin(w * (k + i));
            d.process(l, r, nullptr, nullptr, 32);
            for (int i = 0; i < 32; i++)
            {
                CHECK(std::isfinite(l[i]) && std::fabs(l[i]) < 2.0f, "Color: bad sample %g", l[i]);
                out.push_back(l[i]);
            }
        }
        // Goertzel at 441 and 882 Hz over the last n samples.
        auto mag = [&](double hz) {
            double ww = 2.0 * M_PI * hz / kFs, cr = 2.0 * std::cos(ww), s1 = 0, s2 = 0;
            for (size_t i = out.size() - n; i < out.size(); i++)
            {
                double s0 = out[i] + cr * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            return std::sqrt(s1 * s1 + s2 * s2 - cr * s1 * s2);
        };
        const double h2 = mag(882.0) / mag(441.0);
        CHECK(h2 > 0.003 && h2 < 0.2, "Color %s: 2nd harmonic ratio %.4f", hq ? "2x" : "1x", h2);
        printf("bus comp color %s: 2nd harmonic %.1f dB under the fundamental\n", hq ? "2x" : "1x",
               -20.0 * std::log10(h2));
    }
}

int main()
{
    testStaticCurve();
    testSteadyState();
    testOffIsBitExact();
    testLink();
    testAttackRelease();
    testHpfAndKey();
    testMixMakeupAndSmoothness();
    testExtremes();
    testColor();
    testCost();
    if (failures)
    {
        printf("%d bus comp check(s) failed\n", failures);
        return 1;
    }
    printf("bus comp: all checks passed\n");
    return 0;
}
