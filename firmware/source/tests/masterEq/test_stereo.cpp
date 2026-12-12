// Host tests for the master Stereo & Filter stage (masterStereo.*).
#include "masterStereo.h"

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

// Runs a stereo sine pair (left amp aL, right amp aR, right phase offset) for seconds; returns
// the peak of left, right and (L-R)/2 over the last 100 ms.
struct Peaks
{
    float l, r, side;
};
static Peaks run(StereoEngine& e, float hz, float aL, float aR, float rPhase, float seconds)
{
    const int total = (int)(seconds * kFs), tail = (int)(0.1f * kFs);
    Peaks p{ 0, 0, 0 };
    float l[32], r[32];
    for (int done = 0; done < total; done += 32)
    {
        for (int i = 0; i < 32; i++)
        {
            const double t = (done + i) / (double)kFs;
            l[i] = aL * (float)std::sin(2 * M_PI * hz * t);
            r[i] = aR * (float)std::sin(2 * M_PI * hz * t + rPhase);
        }
        e.process(l, r, 32);
        for (int i = 0; i < 32; i++)
        {
            CHECK(std::isfinite(l[i]) && std::isfinite(r[i]), "non-finite output");
            if (done >= total - tail)
            {
                p.l = std::fmax(p.l, std::fabs(l[i]));
                p.r = std::fmax(p.r, std::fabs(r[i]));
                p.side = std::fmax(p.side, std::fabs(0.5f * (l[i] - r[i])));
            }
        }
    }
    return p;
}

int main()
{
    {
        // Neutral: untouched, bit for bit.
        StereoEngine e;
        e.init(kFs);
        CHECK(!e.active(), "neutral engine reports active");
        float l[32], r[32], l0[32], r0[32];
        for (int i = 0; i < 32; i++)
        {
            l[i] = l0[i] = std::sin(i * 0.3f);
            r[i] = r0[i] = std::cos(i * 0.2f);
        }
        e.process(l, r, 32);
        for (int i = 0; i < 32; i++)
            CHECK(l[i] == l0[i] && r[i] == r0[i], "neutral changed sample %d", i);
    }
    {
        // Width 0: mono. Width 2: side doubled.
        StereoEngine e;
        e.init(kFs);
        StereoSettings s;
        s.width = 0.0f;
        e.set(s);
        Peaks p = run(e, 500.0f, 0.5f, 0.2f, 1.0f, 0.5f);
        CHECK(p.side < 1e-4f, "width 0 leaves side %g", p.side);
        s.width = 2.0f;
        e.set(s);
        StereoEngine ref;
        ref.init(kFs);
        Peaks a = run(ref, 500.0f, 0.5f, 0.0f, 0.0f, 0.3f);
        Peaks b = run(e, 500.0f, 0.5f, 0.0f, 0.0f, 0.5f);
        CHECK(std::fabs(b.side / a.side - 2.0f) < 0.02f, "width 2 side ratio %.3f", b.side / a.side);
    }
    {
        // Bass mono 150 Hz: side at 40 Hz mostly gone, side at 2 kHz kept.
        StereoEngine e;
        e.init(kFs);
        StereoSettings s;
        s.bassMono = 3;
        e.set(s);
        Peaks lo = run(e, 40.0f, 0.5f, -0.5f, 0.0f, 1.0f);
        Peaks hi = run(e, 2000.0f, 0.5f, -0.5f, 0.0f, 0.5f);
        CHECK(lo.side < 0.5f * 0.1f, "bass mono: 40 Hz side %.3f", lo.side);
        CHECK(hi.side > 0.5f * 0.97f, "bass mono: 2 kHz side %.3f", hi.side);
    }
    {
        // Filter: LP halfway cuts 8 kHz, keeps 100 Hz; HP halfway cuts 40 Hz, keeps 8 kHz.
        StereoEngine e;
        e.init(kFs);
        StereoSettings s;
        s.filter = -0.5f; // ~1.26 kHz low-pass
        e.set(s);
        Peaks keep = run(e, 100.0f, 0.5f, 0.5f, 0.0f, 0.5f);
        Peaks cut = run(e, 8000.0f, 0.5f, 0.5f, 0.0f, 0.5f);
        CHECK(keep.l > 0.48f && cut.l < 0.05f, "LP: 100 Hz %.3f, 8 kHz %.3f", keep.l, cut.l);
        s.filter = 0.5f; // ~400 Hz high-pass
        e.set(s);
        Peaks cut2 = run(e, 40.0f, 0.5f, 0.5f, 0.0f, 1.0f);
        Peaks keep2 = run(e, 8000.0f, 0.5f, 0.5f, 0.0f, 0.5f);
        CHECK(cut2.l < 0.02f && keep2.l > 0.48f, "HP: 40 Hz %.3f, 8 kHz %.3f", cut2.l, keep2.l);
        // Peak character resonates at the cut-off.
        s.filter = -0.5f;
        s.character = 2;
        e.set(s);
        Peaks res = run(e, stereoFilterHz(-0.5f), 0.25f, 0.25f, 0.0f, 0.5f);
        CHECK(res.l > 0.25f * 2.5f, "Peak character: gain at cut-off %.2f", res.l / 0.25f);
        // Back to neutral: the stage switches itself off.
        e.set(StereoSettings());
        run(e, 1000.0f, 0.1f, 0.1f, 0.0f, 0.5f);
        CHECK(!e.active(), "back to neutral: still active");
    }
    if (failures)
    {
        printf("%d stereo check(s) failed\n", failures);
        return 1;
    }
    printf("stereo & filter: all checks passed\n");
    return 0;
}
