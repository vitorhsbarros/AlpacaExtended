// Host tests for the Alpaca master EQ signal processing (core/libs/Audio/masterEqDsp.*).
// Build and run with ./run.sh from this folder.

#include "masterEqDsp.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace masterEq;

static const float kFs = 44117.64706f; // the Tracker's sample rate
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

static bool near(float a, float b, float tol)
{
    return std::fabs(a - b) <= tol;
}

static BandSettings band(Shape shape, float f, float g, float q, Slope slope = Slope::k24dB,
                         Channel ch = Channel::kStereo)
{
    BandSettings b;
    b.enabled = true;
    b.shape = shape;
    b.freq = f;
    b.gainDb = g;
    b.q = q;
    b.slope = slope;
    b.channel = ch;
    return b;
}

// --- coefficient design -----------------------------------------------------------------------

static void testResponses()
{
    // Bell: full gain at its centre, nothing far away.
    for (float g : { -12.0f, -3.0f, 6.0f, 18.0f })
    {
        BandSettings b = band(Shape::kBell, 1000.0f, g, 1.0f);
        CHECK(near(bandResponseDb(b, kFs, 1000.0f), g, 0.05f), "bell centre %.1f", g);
        CHECK(near(bandResponseDb(b, kFs, 30.0f), 0.0f, 0.3f), "bell far low %.1f", g);
        CHECK(near(bandResponseDb(b, kFs, 15000.0f), 0.0f, 0.5f), "bell far high %.1f", g);
    }
    // Shelves reach their gain on their side and stay flat on the other.
    {
        BandSettings lo = band(Shape::kLowShelf, 200.0f, 6.0f, 0.707f);
        CHECK(near(bandResponseDb(lo, kFs, 20.0f), 6.0f, 0.1f), "low shelf low end");
        CHECK(near(bandResponseDb(lo, kFs, 200.0f), 3.0f, 0.2f), "low shelf corner is half gain");
        CHECK(near(bandResponseDb(lo, kFs, 10000.0f), 0.0f, 0.1f), "low shelf high end");
        BandSettings hi = band(Shape::kHighShelf, 5000.0f, -9.0f, 0.707f);
        CHECK(near(bandResponseDb(hi, kFs, 18000.0f), -9.0f, 0.6f), "high shelf high end");
        CHECK(near(bandResponseDb(hi, kFs, 50.0f), 0.0f, 0.1f), "high shelf low end");
    }
    // Cuts: -3 dB at the corner (Butterworth), and the right slope well past it.
    struct
    {
        Slope slope;
        float perOctave;
    } slopes[] = { { Slope::k12dB, 12.0f }, { Slope::k24dB, 24.0f }, { Slope::k48dB, 48.0f } };
    for (auto s : slopes)
    {
        BandSettings lc = band(Shape::kLowCut, 400.0f, 0.0f, 0.7071f, s.slope);
        CHECK(near(bandResponseDb(lc, kFs, 400.0f), -3.01f, 0.1f), "low cut corner %g", s.perOctave);
        const float twoOct = bandResponseDb(lc, kFs, 400.0f / 8.0f) - bandResponseDb(lc, kFs, 400.0f / 4.0f);
        CHECK(near(twoOct, -s.perOctave, 1.0f), "low cut slope %g: %.2f per octave", s.perOctave, twoOct);
        CHECK(near(bandResponseDb(lc, kFs, 8000.0f), 0.0f, 0.05f), "low cut passband %g", s.perOctave);

        BandSettings hc = band(Shape::kHighCut, 2000.0f, 0.0f, 0.7071f, s.slope);
        CHECK(near(bandResponseDb(hc, kFs, 2000.0f), -3.01f, 0.15f), "high cut corner %g", s.perOctave);
        CHECK(near(bandResponseDb(hc, kFs, 50.0f), 0.0f, 0.05f), "high cut passband %g", s.perOctave);
        CHECK(bandResponseDb(hc, kFs, 8000.0f) < -2.0f * s.perOctave + 3.0f, "high cut stopband %g",
              s.perOctave);
    }
    // Resonance on a 12 dB cut: Q 4 peaks about +12 dB at the corner.
    {
        BandSettings lc = band(Shape::kLowCut, 300.0f, 0.0f, 4.0f, Slope::k12dB);
        CHECK(near(bandResponseDb(lc, kFs, 300.0f), 20.0f * std::log10(4.0f), 0.2f), "resonant cut");
    }
    // Notch: deep at the centre.
    {
        BandSettings n = band(Shape::kNotch, 1000.0f, 0.0f, 4.0f);
        CHECK(bandResponseDb(n, kFs, 1000.0f) < -60.0f, "notch depth");
        CHECK(near(bandResponseDb(n, kFs, 100.0f), 0.0f, 0.1f), "notch away");
    }
    // A disabled band does nothing.
    {
        BandSettings b = band(Shape::kBell, 1000.0f, 12.0f, 1.0f);
        b.enabled = false;
        CHECK(bandResponseDb(b, kFs, 1000.0f) == 0.0f, "disabled band");
    }
}

// --- processor ---------------------------------------------------------------------------------

struct Signal
{
    std::vector<float> l, r;
};

static Signal sine(float f, int n, float ampL = 0.25f, float ampR = 0.25f, float phaseR = 0.0f)
{
    Signal s;
    s.l.resize(n);
    s.r.resize(n);
    for (int i = 0; i < n; i++)
    {
        const float ph = 2.0f * (float)M_PI * f * (float)i / kFs;
        s.l[i] = ampL * std::sin(ph);
        s.r[i] = ampR * std::sin(ph + phaseR);
    }
    return s;
}

static void run(Processor& p, Signal& s, int block = 128)
{
    for (size_t i = 0; i < s.l.size(); i += block)
    {
        const int n = (int)std::min<size_t>(block, s.l.size() - i);
        p.process(&s.l[i], &s.r[i], n);
    }
}

static float rms(const std::vector<float>& v, size_t from)
{
    double acc = 0.0;
    for (size_t i = from; i < v.size(); i++)
        acc += (double)v[i] * v[i];
    return (float)std::sqrt(acc / (double)(v.size() - from));
}

static float db(float ratio)
{
    return 20.0f * std::log10(std::max(ratio, 1e-12f));
}

static float maxStep(const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from + 1; i < to && i < v.size(); i++)
        m = std::max(m, std::fabs(v[i] - v[i - 1]));
    return m;
}

static void testFlat()
{
    Processor p;
    p.init(kFs);
    CHECK(p.isTransparent(), "new processor is transparent");
    Signal s = sine(440.0f, 4096);
    Signal ref = s;
    run(p, s);
    bool same = true;
    for (size_t i = 0; i < s.l.size(); i++)
        same = same && s.l[i] == ref.l[i] && s.r[i] == ref.r[i];
    CHECK(same, "all bands off leaves the signal bit-exact");
}

static void testBellGain()
{
    Processor p;
    p.init(kFs);
    p.setBand(2, band(Shape::kBell, 1000.0f, 6.0f, 1.0f));
    CHECK(!p.isTransparent(), "enabled band is not transparent");
    Signal s = sine(1000.0f, 44100);
    Signal ref = s;
    run(p, s);
    const float g = db(rms(s.l, 22050) / rms(ref.l, 22050));
    CHECK(near(g, 6.0f, 0.1f), "bell +6 dB on a 1 kHz sine measured %.2f", g);
    // Odd block sizes give the same result.
    Processor p2;
    p2.init(kFs);
    p2.setBand(2, band(Shape::kBell, 1000.0f, 6.0f, 1.0f));
    Signal s2 = sine(1000.0f, 44100);
    run(p2, s2, 37);
    const float g2 = db(rms(s2.l, 22050) / rms(ref.l, 22050));
    CHECK(near(g2, 6.0f, 0.1f), "bell with 37-sample blocks %.2f", g2);
}

static void testChannels()
{
    // Mid band on a pure side signal (L = -R) changes nothing.
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, band(Shape::kBell, 500.0f, 12.0f, 1.0f, Slope::k24dB, Channel::kMid));
        Signal s = sine(500.0f, 22050, 0.25f, 0.25f, (float)M_PI);
        Signal ref = s;
        run(p, s);
        CHECK(near(rms(s.l, 11025), rms(ref.l, 11025), 1e-4f), "mid band ignores side");
    }
    // Side band on a mono signal (L = R) changes nothing; on a side signal it does.
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, band(Shape::kBell, 500.0f, 12.0f, 1.0f, Slope::k24dB, Channel::kSide));
        Signal mono = sine(500.0f, 22050);
        Signal ref = mono;
        run(p, mono);
        CHECK(near(rms(mono.l, 11025), rms(ref.l, 11025), 1e-4f), "side band ignores mono");
        Signal side = sine(500.0f, 22050, 0.1f, 0.1f, (float)M_PI);
        Signal sref = side;
        run(p, side);
        CHECK(near(db(rms(side.l, 11025) / rms(sref.l, 11025)), 12.0f, 0.15f), "side band boosts side");
    }
    // Left band leaves the right channel alone.
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, band(Shape::kBell, 500.0f, -9.0f, 1.0f, Slope::k24dB, Channel::kLeft));
        Signal s = sine(500.0f, 22050);
        Signal ref = s;
        run(p, s);
        CHECK(near(db(rms(s.l, 11025) / rms(ref.l, 11025)), -9.0f, 0.1f), "left band cuts left");
        CHECK(near(rms(s.r, 11025), rms(ref.r, 11025), 1e-5f), "left band leaves right");
    }
}

static void testSmoothChanges()
{
    // A sine's largest natural step between samples.
    const float f = 200.0f, amp = 0.25f;
    const float natural = amp * 2.0f * (float)M_PI * f / kFs;
    Processor p;
    p.init(kFs);
    p.setBand(0, band(Shape::kBell, 200.0f, 0.0f, 1.0f));
    Signal s = sine(f, 44100, amp, amp);
    for (size_t i = 0; i < s.l.size(); i += 128)
    {
        if (i == 128 * 100)
            p.setBand(0, band(Shape::kBell, 200.0f, 12.0f, 1.0f)); // gain jump
        if (i == 128 * 200)
            p.setBand(0, band(Shape::kLowShelf, 200.0f, 12.0f, 1.0f)); // shape change
        if (i == 128 * 200)
            p.setBand(0, band(Shape::kLowShelf, 200.0f, 12.0f, 1.0f, Slope::k24dB, Channel::kMid));
        if (i == 128 * 300)
            p.setBypass(true);
        const int n = (int)std::min<size_t>(128, s.l.size() - i);
        p.process(&s.l[i], &s.r[i], n);
    }
    // +12 dB is a factor of 4, so steps up to about 4x the natural one are expected; a click
    // would be far larger.
    const float step = maxStep(s.l, 1000, s.l.size());
    CHECK(step < natural * 4.5f, "no clicks: max step %.5f vs natural %.5f", step, natural);
    // After bypass the output equals the input.
    Signal ref = sine(f, 44100, amp, amp);
    float diff = 0.0f;
    for (size_t i = 128 * 320; i < s.l.size(); i++)
        diff = std::max(diff, std::fabs(s.l[i] - ref.l[i]));
    CHECK(diff < 1e-6f, "bypass gives back the input (diff %.7f)", diff);
}

static void testOutputGainAndSilence()
{
    Processor p;
    p.init(kFs);
    p.setOutputGain(-6.0f);
    Signal s = sine(1000.0f, 44100);
    Signal ref = s;
    run(p, s);
    CHECK(near(db(rms(s.l, 22050) / rms(ref.l, 22050)), -6.0f, 0.05f), "output gain -6 dB");

    // Extreme settings stay finite, and silence decays to exact zero.
    Processor q;
    q.init(kFs);
    q.setBand(0, band(Shape::kBell, 20.0f, 24.0f, 18.0f));
    q.setBand(1, band(Shape::kHighShelf, 20000.0f, 24.0f, 18.0f));
    q.setBand(2, band(Shape::kLowCut, 20.0f, 0.0f, 18.0f, Slope::k48dB));
    q.setBand(3, band(Shape::kHighCut, 20000.0f, 0.0f, 0.1f, Slope::k48dB));
    q.setBand(4, band(Shape::kNotch, 19000.0f, 0.0f, 18.0f));
    q.setBand(5, band(Shape::kBell, 10000.0f, -24.0f, 0.1f, Slope::k24dB, Channel::kSide));
    Signal n = sine(30.0f, 44100 * 6, 0.5f, 0.3f, 1.0f);
    for (size_t i = 22050; i < n.l.size(); i++)
        n.l[i] = n.r[i] = 0.0f;
    run(q, n);
    bool finite = true;
    for (size_t i = 0; i < n.l.size(); i++)
        finite = finite && std::isfinite(n.l[i]) && std::isfinite(n.r[i]);
    CHECK(finite, "extreme settings stay finite");
    // A +24 dB, Q 18 bell at 20 Hz rings for seconds (time constant about 1 s), but it must keep dying away.
    std::vector<float> early(n.l.begin() + 44100, n.l.begin() + 66150);
    std::vector<float> late(n.l.end() - 22050, n.l.end());
    const float decay = db(rms(late, 0) / rms(early, 0));
    CHECK(decay < -30.0f, "silence decays away (%.1f dB)", decay);
}


static BandSettings dynBell(float thr, float range)
{
    BandSettings b = band(Shape::kBell, 1000.0f, 0.0f, 1.0f);
    b.dynamic = true;
    b.thresholdDb = thr;
    b.rangeDb = range;
    b.attackMs = 5.0f;
    b.releaseMs = 100.0f;
    return b;
}

static float gainOn(Processor& p, float freq, float amp)
{
    Signal s = sine(freq, 44100, amp, amp);
    Signal ref = s;
    run(p, s);
    return db(rms(s.l, 33075) / rms(ref.l, 33075));
}

static void testDynamics()
{
    // Loud tone in the band, well over the threshold: the gain moves by the full range.
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, dynBell(-30.0f, -6.0f));
        const float g = gainOn(p, 1000.0f, 0.5f);
        CHECK(near(g, -6.0f, 0.3f), "dynamic cut reaches its range: %.2f", g);
        CHECK(near(p.getDynamicOffsetDb(0), -6.0f, 0.1f), "offset reported: %.2f", p.getDynamicOffsetDb(0));
    }
    // Quiet tone under the threshold: nothing moves.
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, dynBell(-20.0f, -6.0f));
        const float g = gainOn(p, 1000.0f, 0.01f);
        CHECK(near(g, 0.0f, 0.05f), "quiet tone untouched: %.2f", g);
    }
    // Loud tone far from the band: the detector doesn't hear it.
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, dynBell(-30.0f, -6.0f));
        const float g = gainOn(p, 80.0f, 0.5f);
        CHECK(near(g, 0.0f, 0.1f), "out-of-band tone untouched: %.2f", g);
    }
    // A little over the threshold: a partial move (4:1 against the threshold).
    {
        Processor p;
        p.init(kFs);
        p.setBand(0, dynBell(-10.0f, -12.0f));
        const float g = gainOn(p, 1000.0f, 0.5f); // about -6 dB peak, 4 dB over
        CHECK(g < -1.5f && g > -6.0f, "partial move: %.2f", g);
    }
    // Upward range boosts when loud; static gain adds to it.
    {
        Processor p;
        p.init(kFs);
        BandSettings b = dynBell(-30.0f, 4.0f);
        b.gainDb = -3.0f;
        p.setBand(0, b);
        const float g = gainOn(p, 1000.0f, 0.5f);
        CHECK(near(g, 1.0f, 0.3f), "static -3 plus dynamic +4: %.2f", g);
    }
    // Turning dynamic off returns to the static gain.
    {
        Processor p;
        p.init(kFs);
        BandSettings b = dynBell(-30.0f, -6.0f);
        p.setBand(0, b);
        gainOn(p, 1000.0f, 0.5f);
        b.dynamic = false;
        p.setBand(0, b);
        const float g = gainOn(p, 1000.0f, 0.5f);
        CHECK(near(g, 0.0f, 0.1f), "dynamic off returns to static: %.2f", g);
    }
    // A low shelf listens below its corner only.
    {
        Processor p;
        p.init(kFs);
        BandSettings b = band(Shape::kLowShelf, 200.0f, 0.0f, 0.7071f);
        b.dynamic = true;
        b.thresholdDb = -30.0f;
        b.rangeDb = -6.0f;
        p.setBand(0, b);
        const float hi = gainOn(p, 4000.0f, 0.5f);
        CHECK(near(hi, 0.0f, 0.1f), "shelf ignores highs: %.2f", hi);
        const float lo = gainOn(p, 50.0f, 0.5f);
        CHECK(near(lo, -6.0f, 0.4f), "shelf ducks lows: %.2f", lo);
    }
    // Fast movement doesn't click: a tone burst into a dynamic band with a fast attack.
    {
        Processor p;
        p.init(kFs);
        BandSettings b = dynBell(-30.0f, -12.0f);
        b.attackMs = 1.0f;
        p.setBand(0, b);
        Signal s = sine(1000.0f, 44100, 0.0f, 0.0f);
        for (size_t i = 11025; i < 33075; i++)
            s.l[i] = s.r[i] = 0.5f * std::sin(2.0f * (float)M_PI * 1000.0f * (float)(i - 11025) / kFs);
        run(p, s);
        const float natural = 0.5f * 2.0f * (float)M_PI * 1000.0f / kFs;
        const float step = maxStep(s.l, 11026, 33070); // the burst itself starts at zero but stops abruptly
        CHECK(step < natural * 1.5f, "burst stays smooth: %.4f vs %.4f", step, natural);
    }
}


// --- Drive ------------------------------------------------------------------------------------

static float toneAmp(const std::vector<float>& v, size_t from, float f)
{
    double re = 0.0, im = 0.0;
    const size_t n = v.size() - from;
    for (size_t i = from; i < v.size(); i++)
    {
        const double ph = 2.0 * M_PI * f * (double)(i - from) / kFs;
        const double w = 0.5 - 0.5 * std::cos(2.0 * M_PI * (double)(i - from) / (double)n); // Hann
        re += w * v[i] * std::cos(ph);
        im += w * v[i] * std::sin(ph);
    }
    return (float)(4.0 * std::sqrt(re * re + im * im) / (double)n);
}

static DriveSettings driveOn(DriveMode mode, float driveDb = 18.0f, float mix = 1.0f)
{
    DriveSettings d;
    d.enabled = true;
    d.mode = mode;
    d.driveDb = driveDb;
    d.mix = mix;
    return d;
}

static float harmonicsDb(const Signal& s, float f0)
{
    const float fund = toneAmp(s.l, 11025, f0);
    float h = 0.0f;
    for (int k = 2; k <= 5; k++)
        h = std::max(h, toneAmp(s.l, 11025, k * f0));
    return db(h / fund);
}

// The polyphase oversampler against a plain zero-stuff / filter / decimate implementation.
static void testOversampler()
{
    using O = Oversampler2x;
    float taps[O::kTaps];
    O::design(taps);
    float sum = 0.0f;
    for (float t : taps)
        sum += t;
    CHECK(near(sum, 1.0f, 1e-5f), "taps sum to 1");
    O os;
    os.reset();
    std::vector<float> up(O::kTaps, 0.0f), down(O::kTaps, 0.0f);
    auto shape = [](float u) { return u + 0.3f * u * u * u - 0.2f * u * u; };
    float maxErr = 0.0f;
    for (int j = 0; j < 2000; j++)
    {
        const float x = 0.6f * std::sin(0.05f * j) + 0.2f * std::sin(1.3f * j);
        // reference
        for (int ph = 0; ph < 2; ph++)
        {
            up.insert(up.begin(), ph == 0 ? 2.0f * x : 0.0f);
            up.pop_back();
            float u = 0.0f;
            for (int k = 0; k < O::kTaps; k++)
                u += taps[k] * up[k];
            down.insert(down.begin(), shape(u));
            down.pop_back();
        }
        float ref = 0.0f;
        for (int k = 0; k < O::kTaps; k++)
            ref += taps[k] * down[k];
        const float y = os.run(taps, x, shape);
        maxErr = std::max(maxErr, std::fabs(y - ref));
    }
    CHECK(maxErr < 1e-5f, "polyphase matches the direct form (%.2e)", maxErr);
}

// Whole-mix Drive: drives the signal itself, with no band on; switching scope is smooth.
static void testDriveWholeMix()
{
    for (int m = 0; m < kDriveModes; m++)
    {
        const DriveMode mode = (DriveMode)m;
        Processor q;
        q.init(kFs);
        DriveSettings d = driveOn(mode);
        d.wholeMix = true;
        q.setDrive(d);
        CHECK(!q.isTransparent(), "%s: whole-mix Drive is not transparent", driveModeName(mode));
        Signal s = sine(220.0f, 44100, 0.3f, 0.3f);
        run(q, s);
        const float h = harmonicsDb(s, 220.0f);
        CHECK(h > -50.0f, "%s: whole mix has harmonics with no band on (%.1f dB)", driveModeName(mode), h);
        bool finite = true;
        for (float v : s.l)
            finite = finite && std::isfinite(v) && std::fabs(v) < 4.0f;
        CHECK(finite, "%s: whole mix finite", driveModeName(mode));
    }
    // Scope changes while playing: EQ-linked -> whole mix -> EQ-linked -> off, no jumps.
    {
        Processor q;
        q.init(kFs);
        q.setBand(0, band(Shape::kBell, 220.0f, 6.0f, 1.0f));
        DriveSettings d = driveOn(DriveMode::kTubeWarm, 12.0f, 0.7f);
        q.setDrive(d);
        Signal s = sine(220.0f, 4 * 22050, 0.3f, 0.3f);
        const float natural = 0.3f * 2.0f * (float)M_PI * 220.0f / kFs * 2.0f; // boosted, driven
        for (size_t i = 0; i < s.l.size(); i += 128)
        {
            if (i == 22016)
            {
                d.wholeMix = true;
                q.setDrive(d);
            }
            if (i == 44032)
            {
                d.wholeMix = false;
                q.setDrive(d);
            }
            if (i == 66048)
            {
                d.enabled = false;
                q.setDrive(d);
            }
            q.process(&s.l[i], &s.r[i], 128);
        }
        const float step = maxStep(s.l, 4410, s.l.size());
        CHECK(step < natural * 2.5f, "scope changes stay smooth: %.4f vs %.4f", step, natural);
    }
    // Off again: transparent once faded.
    {
        Processor q;
        q.init(kFs);
        DriveSettings d = driveOn(DriveMode::kTape);
        d.wholeMix = true;
        q.setDrive(d);
        Signal s = sine(220.0f, 4096, 0.3f, 0.3f);
        run(q, s);
        d.enabled = false;
        q.setDrive(d);
        Signal t = sine(220.0f, 44100, 0.3f, 0.3f);
        run(q, t);
        CHECK(q.isTransparent(), "whole-mix Drive off: transparent again after the fade");
    }
}

static void testDrive()
{
    testOversampler();
    testDriveWholeMix();
    const int n = 44100;
    const float f0 = 220.0f;
    for (int m = 0; m < kDriveModes; m++)
    {
        const DriveMode mode = (DriveMode)m;
        const DriveModeParams p = driveDefaultParams(mode);
        // Shaper: slope 1 around zero (no hysteresis lag at rest), finite for huge input.
        {
            const float in[3] = { -1e-3f, 0.0f, 1e-3f };
            float out[3];
            driveSimulate(mode, p, 1.0f, in, out, 3);
            const float slope = (out[2] - out[0]) / 2e-3f;
            CHECK(near(slope, 1.0f, 0.3f), "%s: slope near 1 at zero (%.3f)", driveModeName(mode), slope);
            float big[4] = { 50.0f, -50.0f, 1e4f, -1e4f }, o[4];
            driveSimulate(mode, p, 1.0f, big, o, 4);
            for (float v : o)
                CHECK(std::isfinite(v) && std::fabs(v) < 1e4f, "%s: bounded", driveModeName(mode));
        }
        // Flat EQ + Drive: bit-exact.
        {
            Processor q;
            q.init(kFs);
            q.setDrive(driveOn(mode));
            Signal s = sine(f0, 8192, 0.5f, 0.5f), ref = s;
            run(q, s);
            float diff = 0.0f;
            for (size_t i = 0; i < s.l.size(); i++)
                diff = std::max(diff, std::fabs(s.l[i] - ref.l[i]));
            CHECK(diff == 0.0f, "%s: flat EQ untouched (%.2e)", driveModeName(mode), diff);
        }
        // A boost gets harmonics, all finite.
        {
            Processor q;
            q.init(kFs);
            q.setBand(0, band(Shape::kBell, f0, 9.0f, 1.0f));
            q.setDrive(driveOn(mode));
            Signal s = sine(f0, n, 0.3f, 0.3f);
            run(q, s);
            const float h = harmonicsDb(s, f0);
            CHECK(h > -50.0f, "%s: boost has harmonics (%.1f dB)", driveModeName(mode), h);
            bool finite = true;
            for (float v : s.l)
                finite = finite && std::isfinite(v) && std::fabs(v) < 4.0f;
            CHECK(finite, "%s: output finite", driveModeName(mode));
        }
        // A cut is never driven.
        {
            Processor q;
            q.init(kFs);
            q.setBand(0, band(Shape::kBell, f0, -9.0f, 1.0f));
            q.setDrive(driveOn(mode, 24.0f));
            Signal s = sine(f0, n, 0.5f, 0.5f);
            run(q, s);
            const float h = harmonicsDb(s, f0);
            CHECK(h < -80.0f, "%s: cut stays clean (%.1f dB)", driveModeName(mode), h);
        }
        // Extremes of every control stay finite.
        for (int corner = 0; corner < 16; corner++)
        {
            DriveSettings d = driveOn(mode, 24.0f);
            DriveModeParams& c = d.current();
            c.depth = corner & 1 ? 1.0f : 0.0f;
            c.asym = corner & 2 ? 1.0f : 0.0f;
            c.a = corner & 4 ? 1.0f : 0.0f;
            c.b = corner & 8 ? 1.0f : 0.0f;
            Processor q;
            q.init(kFs);
            q.setBand(0, band(Shape::kBell, 3000.0f, 18.0f, 0.7f));
            q.setDrive(d);
            Signal s = sine(3000.0f, 8192, 0.9f, 0.9f);
            run(q, s);
            bool finite = true;
            for (float v : s.l)
                finite = finite && std::isfinite(v) && std::fabs(v) < 30.0f;
            CHECK(finite, "%s: extremes finite (corner %d)", driveModeName(mode), corner);
        }
    }

    // Tube modes are asymmetric (even harmonics); Asym 0 on a static mode gives none.
    {
        Processor q;
        q.init(kFs);
        q.setBand(0, band(Shape::kBell, f0, 9.0f, 1.0f));
        q.setDrive(driveOn(DriveMode::kTubeWarm));
        Signal s = sine(f0, n, 0.3f, 0.3f);
        run(q, s);
        const float h2 = db(toneAmp(s.l, 11025, 2 * f0) / toneAmp(s.l, 11025, f0));
        CHECK(h2 > -50.0f, "tube warm has a 2nd harmonic (%.1f dB)", h2);
        DriveSettings d = driveOn(DriveMode::kTransformer);
        d.current().asym = 0.0f;
        Processor r;
        r.init(kFs);
        r.setBand(0, band(Shape::kBell, f0, 9.0f, 1.0f));
        r.setDrive(d);
        Signal t = sine(f0, n, 0.3f, 0.3f);
        run(r, t);
        const float e2 = db(toneAmp(t.l, 11025, 2 * f0) / toneAmp(t.l, 11025, f0));
        CHECK(e2 < -70.0f, "symmetric transformer has no 2nd (%.1f dB)", e2);
    }

    // On, mode change, off: no clicks, and back to clean. The limit is the steepest step each
    // mode makes when it is simply left on (hard modes square the wave up on their own).
    {
        const DriveMode seq[3] = { DriveMode::kTubePush, DriveMode::kDiode, DriveMode::kTape };
        auto steadyStep = [&](const DriveSettings* d) {
            Processor q;
            q.init(kFs);
            q.setBand(0, band(Shape::kBell, f0, 9.0f, 1.0f));
            if (d)
                q.setDrive(*d);
            Signal s = sine(f0, n / 2, 0.3f, 0.3f);
            run(q, s);
            return maxStep(s.l, 11025, n / 2);
        };
        float limit = steadyStep(nullptr);
        for (DriveMode m : seq)
        {
            const DriveSettings d = driveOn(m, 18.0f);
            limit = std::max(limit, steadyStep(&d));
        }
        Processor p;
        p.init(kFs);
        p.setBand(0, band(Shape::kBell, f0, 9.0f, 1.0f));
        Signal s = sine(f0, n, 0.3f, 0.3f);
        Signal ref = s;
        Processor q;
        q.init(kFs);
        q.setBand(0, band(Shape::kBell, f0, 9.0f, 1.0f));
        run(q, ref);
        for (size_t i = 0; i < s.l.size(); i += 128)
        {
            if (i == 128 * 60)
                p.setDrive(driveOn(seq[0], 18.0f));
            if (i == 128 * 120)
                p.setDrive(driveOn(seq[1], 18.0f));
            if (i == 128 * 160)
                p.setDrive(driveOn(seq[2], 18.0f));
            if (i == 128 * 200)
                p.setDrive(DriveSettings());
            p.process(&s.l[i], &s.r[i], (int)std::min<size_t>(128, s.l.size() - i));
        }
        const float step = maxStep(s.l, 4410, n);
        CHECK(step < limit * 1.25f, "drive on/mode/off is smooth: %.4f vs %.4f", step, limit);
        float diff = 0.0f;
        for (int i = 128 * 320; i < n; i++)
            diff = std::max(diff, std::fabs(s.l[i] - ref.l[i]));
        CHECK(diff < 1e-3f, "drive off returns to clean (%.2e)", diff);
    }
}

int main()
{
    testDrive();
    testDynamics();
    testResponses();
    testFlat();
    testBellGain();
    testChannels();
    testSmoothChanges();
    testOutputGainAndSilence();
    if (failures)
    {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all master EQ checks passed\n");
    return 0;
}
