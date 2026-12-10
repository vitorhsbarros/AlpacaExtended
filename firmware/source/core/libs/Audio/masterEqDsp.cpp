#include "masterEqDsp.h"

#include <atomic>
#include <math.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("config.h")
#include "config.h"
#endif
#endif
#ifndef AUDIO_CORE_RAM
#define AUDIO_CORE_RAM
#endif

namespace masterEq
{

namespace
{
constexpr float kPi = 3.14159265358979f;
constexpr float kGlideSeconds = 0.03f; // time constant for frequency, gain and Q
constexpr float kFadeSeconds = 0.01f;  // crossfade when a band's shape, slope or channel changes
constexpr int kChunk = 32;             // samples per inner chunk (scratch size)
constexpr float kTiny = 1e-20f;

// Butterworth section Qs for cascaded second-order cuts.
constexpr float kButter24[2] = { 0.54119610f, 1.30656296f };
constexpr float kButter48[4] = { 0.50979558f, 0.60134489f, 0.89997622f, 2.56291545f };

inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float dbToLin(float db)
{
    return powf(10.0f, db / 20.0f);
}

bool isCut(Shape s)
{
    return s == Shape::kLowCut || s == Shape::kHighCut;
}

void normalise(Biquad& c, float b0, float b1, float b2, float a0, float a1, float a2)
{
    const float inv = 1.0f / a0;
    c.b0 = b0 * inv;
    c.b1 = b1 * inv;
    c.b2 = b2 * inv;
    c.a1 = a1 * inv;
    c.a2 = a2 * inv;
}

// RBJ Audio EQ Cookbook designs.
void designSection(Shape shape, float fs, float f, float gainDb, float q, Biquad& c)
{
    const float w0 = 2.0f * kPi * f / fs;
    const float cs = cosf(w0);
    const float sn = sinf(w0);
    const float alpha = sn / (2.0f * q);
    const float A = powf(10.0f, gainDb / 40.0f);

    switch (shape)
    {
        case Shape::kBell:
            normalise(c,
                      1.0f + alpha * A,
                      -2.0f * cs,
                      1.0f - alpha * A,
                      1.0f + alpha / A,
                      -2.0f * cs,
                      1.0f - alpha / A);
            break;
        case Shape::kLowShelf:
        {
            const float s = 2.0f * sqrtf(A) * alpha;
            normalise(c,
                      A * ((A + 1.0f) - (A - 1.0f) * cs + s),
                      2.0f * A * ((A - 1.0f) - (A + 1.0f) * cs),
                      A * ((A + 1.0f) - (A - 1.0f) * cs - s),
                      (A + 1.0f) + (A - 1.0f) * cs + s,
                      -2.0f * ((A - 1.0f) + (A + 1.0f) * cs),
                      (A + 1.0f) + (A - 1.0f) * cs - s);
            break;
        }
        case Shape::kHighShelf:
        {
            const float s = 2.0f * sqrtf(A) * alpha;
            normalise(c,
                      A * ((A + 1.0f) + (A - 1.0f) * cs + s),
                      -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cs),
                      A * ((A + 1.0f) + (A - 1.0f) * cs - s),
                      (A + 1.0f) - (A - 1.0f) * cs + s,
                      2.0f * ((A - 1.0f) - (A + 1.0f) * cs),
                      (A + 1.0f) - (A - 1.0f) * cs - s);
            break;
        }
        case Shape::kLowCut: // high-pass
            normalise(c,
                      (1.0f + cs) * 0.5f,
                      -(1.0f + cs),
                      (1.0f + cs) * 0.5f,
                      1.0f + alpha,
                      -2.0f * cs,
                      1.0f - alpha);
            break;
        case Shape::kHighCut: // low-pass
            normalise(c,
                      (1.0f - cs) * 0.5f,
                      1.0f - cs,
                      (1.0f - cs) * 0.5f,
                      1.0f + alpha,
                      -2.0f * cs,
                      1.0f - alpha);
            break;
        case Shape::kNotch:
            normalise(c, 1.0f, -2.0f * cs, 1.0f, 1.0f + alpha, -2.0f * cs, 1.0f - alpha);
            break;
        default:
            c = Biquad();
            break;
    }
}

int designWith(Shape shape, Slope slope, float f, float gainDb, float q, float fs, Biquad* out)
{
    f = clampf(f, kMinFreq, fminf(kMaxFreq, fs * 0.45f));
    q = clampf(q, kMinQ, kMaxQ);
    gainDb = clampf(gainDb, kMinGainDb, kMaxGainDb);

    if (!isCut(shape))
    {
        designSection(shape, fs, f, gainDb, q, out[0]);
        return 1;
    }

    // Cuts: 12 dB/oct uses Q directly as resonance. Steeper slopes are Butterworth cascades
    // whose sharpest section takes a gentler share of Q so the corner can still be shaped.
    if (slope == Slope::k12dB)
    {
        designSection(shape, fs, f, 0.0f, q, out[0]);
        return 1;
    }
    const float resonance = clampf(q / 0.70710678f, 0.5f, 4.0f);
    const float* qs = slope == Slope::k24dB ? kButter24 : kButter48;
    const int n = slope == Slope::k24dB ? 2 : 4;
    for (int i = 0; i < n; i++)
    {
        const float sq = (i == n - 1) ? qs[i] * resonance : qs[i];
        designSection(shape, fs, f, 0.0f, sq, out[i]);
    }
    return n;
}

float sectionMagDb(const Biquad& c, float fs, float f)
{
    const float w = 2.0f * kPi * f / fs;
    const float c1 = cosf(w), s1 = sinf(w), c2 = cosf(2.0f * w), s2 = sinf(2.0f * w);
    const float nr = c.b0 + c.b1 * c1 + c.b2 * c2;
    const float ni = -(c.b1 * s1 + c.b2 * s2);
    const float dr = 1.0f + c.a1 * c1 + c.a2 * c2;
    const float di = -(c.a1 * s1 + c.a2 * s2);
    const float num = nr * nr + ni * ni;
    const float den = dr * dr + di * di;
    return 10.0f * log10f(fmaxf(num, 1e-30f) / fmaxf(den, 1e-30f));
}
} // namespace

float clampFreq(float f)
{
    return clampf(f, kMinFreq, kMaxFreq);
}
float clampGain(float g)
{
    return clampf(g, kMinGainDb, kMaxGainDb);
}
float clampQ(float q)
{
    return clampf(q, kMinQ, kMaxQ);
}

int designBand(const BandSettings& band, float sampleRate, Biquad out[kMaxSections])
{
    if (!band.enabled)
        return 0;
    return designWith(band.shape, band.slope, band.freq, band.gainDb, band.q, sampleRate, out);
}

float sectionsResponseDb(const Biquad* sections, int count, float sampleRate, float freq)
{
    float db = 0.0f;
    for (int i = 0; i < count; i++)
        db += sectionMagDb(sections[i], sampleRate, freq);
    return db;
}

float bandResponseDb(const BandSettings& band, float sampleRate, float freq)
{
    Biquad c[kMaxSections];
    const int n = designBand(band, sampleRate, c);
    return sectionsResponseDb(c, n, sampleRate, freq);
}

// ---------------------------------------------------------------------------------------------

void Processor::init(float sampleRate)
{
    fs = sampleRate;
    glide = 1.0f - expf(-(float)kChunk / (fs * kGlideSeconds));
    fadeStep = 1.0f / (fs * kFadeSeconds);
    for (int i = 0; i < kBands; i++)
    {
        target[i] = BandSettings();
        targetVersion[i] = 0;
        seenVersion[i] = 0;
        BandState& b = state[i];
        b.active = target[i];
        b.freq = b.active.freq;
        b.gainDb = b.active.gainDb;
        b.q = b.active.q;
        b.wet = 0.0f;
        b.sections = 0;
        b.needsDesign = true;
        b.waiting = false;
        resetState(b);
    }
    outputDbTarget = 0.0f;
    outputGain = 1.0f;
    bypassTarget = false;
    mix = 1.0f;

    driveTarget = DriveSettings();
    driveVersion = 0;
    driveSeen = 0;
    drive.init(fs);
}

void Processor::setDrive(const DriveSettings& settings)
{
    DriveSettings d = settings;
    d.driveDb = clampf(d.driveDb, 0.0f, kMaxDriveDb);
    for (int m = 0; m < kDriveModes; m++)
    {
        DriveModeParams& p = d.params[m];
        p.depth = clampf(p.depth, 0.0f, 1.0f);
        p.asym = clampf(p.asym, 0.0f, 1.0f);
        p.a = clampf(p.a, 0.0f, 1.0f);
        p.b = clampf(p.b, 0.0f, 1.0f);
    }
    if ((int)d.mode >= kDriveModes)
        d.mode = DriveMode::kTubeWarm;
    d.toneDb = clampf(d.toneDb, -kMaxToneDb, kMaxToneDb);
    d.mix = clampf(d.mix, 0.0f, 1.0f);
    driveVersion = driveVersion + 1;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    driveTarget = d;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    driveVersion = driveVersion + 1;
}

void Processor::setBand(int idx, const BandSettings& settings)
{
    if (idx < 0 || idx >= kBands)
        return;
    BandSettings s = settings;
    s.freq = clampFreq(s.freq);
    s.gainDb = clampGain(s.gainDb);
    s.q = clampQ(s.q);
    s.thresholdDb = clampf(s.thresholdDb, kMinThresholdDb, kMaxThresholdDb);
    s.rangeDb = clampf(s.rangeDb, kMinRangeDb, kMaxRangeDb);
    s.attackMs = clampf(s.attackMs, kMinAttackMs, kMaxAttackMs);
    s.releaseMs = clampf(s.releaseMs, kMinReleaseMs, kMaxReleaseMs);
    // Sequence lock: the audio interrupt can preempt this, never the other way round, so it only
    // has to skip a band whose version is odd (being written).
    targetVersion[idx] = targetVersion[idx] + 1;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    target[idx] = s;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    targetVersion[idx] = targetVersion[idx] + 1;
}

void Processor::setOutputGain(float db)
{
    outputDbTarget = clampf(db, kMinOutputDb, kMaxOutputDb);
}

void Processor::setBypass(bool bypass)
{
    bypassTarget = bypass;
}

bool Processor::isTransparent() const
{
    if (bypassTarget && mix <= 0.0f)
        return true;
    // Whole-mix Drive colours the signal even with every band off (and while it fades out).
    if ((driveTarget.enabled && driveTarget.wholeMix) || (drive.active() && drive.wholeMix()))
        return false;
    if (outputDbTarget != 0.0f || outputGain != 1.0f)
        return false;
    for (int i = 0; i < kBands; i++)
    {
        if (target[i].enabled || state[i].wet != 0.0f)
            return false;
    }
    return true;
}

void Processor::resetState(BandState& b)
{
    memset(b.z1, 0, sizeof(b.z1));
    memset(b.z2, 0, sizeof(b.z2));
    memset(b.detZ1, 0, sizeof(b.detZ1));
    memset(b.detZ2, 0, sizeof(b.detZ2));
    b.env = 0.0f;
    b.dynOffset = 0.0f;
    b.detFreq = 0.0f;
}

bool canBeDynamic(Shape s)
{
    return s == Shape::kBell || s == Shape::kLowShelf || s == Shape::kHighShelf;
}

// Dynamic band: filter the band's region out of its input, follow its level, and turn the level
// above the threshold into a gain movement (4:1 against the threshold, capped by the range).
AUDIO_CORE_RAM void Processor::runDynamics(BandState& b, const float* left, const float* right, int n)
{
    const BandSettings& a = b.active;
    const bool on = a.enabled && a.dynamic && canBeDynamic(a.shape);
    if (!on)
    {
        if (b.dynOffset != 0.0f)
        {
            b.dynOffset *= 1.0f - glide;
            if (fabsf(b.dynOffset) < 0.01f)
                b.dynOffset = 0.0f;
            b.needsDesign = true;
        }
        b.env = 0.0f;
        return;
    }

    if (b.detFreq != b.freq || b.detQ != b.q || b.detShape != a.shape)
    {
        // Bells listen to a band-pass around them; shelves to everything past their corner.
        const float bw = a.shape == Shape::kBell ? clampf(b.q, 0.3f, 8.0f) : 0.7071f;
        const Shape detShape = a.shape == Shape::kBell        ? Shape::kNotch
                               : a.shape == Shape::kLowShelf ? Shape::kHighCut
                                                              : Shape::kLowCut;
        designSection(detShape, fs, clampf(b.freq, kMinFreq, fs * 0.45f), 0.0f, bw, b.det);
        b.detFreq = b.freq;
        b.detQ = b.q;
        b.detShape = a.shape;
    }

    if (b.attMs != a.attackMs || b.relMs != a.releaseMs)
    {
        b.att = expf(-1000.0f / (a.attackMs * fs));
        b.rel = expf(-1000.0f / (a.releaseMs * fs));
        b.attMs = a.attackMs;
        b.relMs = a.releaseMs;
    }
    const float att = b.att;
    const float rel = b.rel;
    const bool bell = a.shape == Shape::kBell;
    const Biquad c = b.det;
    float env = b.env;
    // Detector input: the same signal the band works on. Stereo follows the louder channel.
    const bool two = a.channel == Channel::kStereo;
    float z1a = b.detZ1[0], z2a = b.detZ2[0], z1b = b.detZ1[1], z2b = b.detZ2[1];
    for (int i = 0; i < n; i++)
    {
        float x;
        switch (a.channel)
        {
            case Channel::kMid: x = (left[i] + right[i]) * 0.5f; break;
            case Channel::kSide: x = (left[i] - right[i]) * 0.5f; break;
            case Channel::kRight: x = right[i]; break;
            default: x = left[i]; break;
        }
        float o = c.b0 * x + z1a;
        z1a = c.b1 * x - c.a1 * o + z2a;
        z2a = c.b2 * x - c.a2 * o;
        float y = fabsf(bell ? x - o : o); // a bell listens to input minus a notch: a band-pass
        if (two)
        {
            const float xr = right[i];
            const float orr = c.b0 * xr + z1b;
            z1b = c.b1 * xr - c.a1 * orr + z2b;
            z2b = c.b2 * xr - c.a2 * orr;
            y = fmaxf(y, fabsf(bell ? xr - orr : orr));
        }
        env = y > env ? att * env + (1.0f - att) * y : rel * env + (1.0f - rel) * y;
    }
    b.detZ1[0] = fabsf(z1a) < kTiny ? 0.0f : z1a;
    b.detZ2[0] = fabsf(z2a) < kTiny ? 0.0f : z2a;
    b.detZ1[1] = fabsf(z1b) < kTiny ? 0.0f : z1b;
    b.detZ2[1] = fabsf(z2b) < kTiny ? 0.0f : z2b;
    b.env = env < kTiny ? 0.0f : env;

    const float levelDb = 20.0f * log10f(fmaxf(b.env, 1e-6f));
    const float over = levelDb - a.thresholdDb;
    float offset = 0.0f;
    if (over > 0.0f)
    {
        const float move = over * 0.75f;
        offset = a.rangeDb < 0.0f ? fmaxf(a.rangeDb, -move) : fminf(a.rangeDb, move);
    }
    // Redesigning the band costs trig; do it at most every 4th chunk (128 samples) and only
    // for a movement you could hear.
    b.dynTick = (uint8_t)((b.dynTick + 1) & 3);
    if (b.dynTick == 0 && fabsf(offset - b.dynOffset) > 0.05f)
    {
        b.dynOffset = offset;
        b.needsDesign = true;
    }
}

AUDIO_CORE_RAM void Processor::updateBand(int idx, int n)
{
    BandState& b = state[idx];
    const uint32_t v = targetVersion[idx];
    if ((v & 1u) == 0 && v != seenVersion[idx])
    {
        // Structural changes wait until the band has faded out.
        const BandSettings& t = target[idx];
        const bool structural = t.enabled != b.active.enabled || t.shape != b.active.shape ||
                                t.slope != b.active.slope || t.channel != b.active.channel;
        b.waiting = structural && b.wet > 0.0f;
        if (!b.waiting)
        {
            if (structural)
            {
                b.active = t;
                b.freq = t.freq;
                b.gainDb = t.gainDb;
                b.q = t.q;
                b.needsDesign = true;
                resetState(b);
            }
            else
            {
                b.active.freq = t.freq;
                b.active.gainDb = t.gainDb;
                b.active.q = t.q;
                b.active.dynamic = t.dynamic;
                b.active.thresholdDb = t.thresholdDb;
                b.active.rangeDb = t.rangeDb;
                b.active.attackMs = t.attackMs;
                b.active.releaseMs = t.releaseMs;
            }
            seenVersion[idx] = v;
        }
    }

    // Glide towards the active values (frequency in the log domain).
    const float tf = b.active.freq, tg = b.active.gainDb, tq = b.active.q;
    if (b.freq != tf || b.gainDb != tg || b.q != tq)
    {
        const float k = glide * (float)n / (float)kChunk;
        float lf = logf(b.freq);
        lf += (logf(tf) - lf) * k;
        b.freq = expf(lf);
        b.gainDb += (tg - b.gainDb) * k;
        float lq = logf(b.q);
        lq += (logf(tq) - lq) * k;
        b.q = expf(lq);
        if (fabsf(b.freq / tf - 1.0f) < 1e-3f)
            b.freq = tf;
        if (fabsf(b.gainDb - tg) < 1e-3f)
            b.gainDb = tg;
        if (fabsf(b.q / tq - 1.0f) < 1e-3f)
            b.q = tq;
        b.needsDesign = true;
    }

}

AUDIO_CORE_RAM void Processor::runSections(BandState& b, int ch, float* x, int n, float wetStart,
                                           float wetEnd)
{
    const int ns = b.sections;
    const float wetInc = (wetEnd - wetStart) / (float)n;
    float wet = wetStart;
    float z1[kMaxSections], z2[kMaxSections];
    for (int s = 0; s < ns; s++)
    {
        z1[s] = b.z1[ch][s];
        z2[s] = b.z2[ch][s];
    }
    const bool fullyWet = wetStart >= 1.0f && wetEnd >= 1.0f;
    for (int i = 0; i < n; i++)
    {
        const float in = x[i];
        float y = in;
        for (int s = 0; s < ns; s++)
        {
            const Biquad& c = b.coef[s];
            const float o = c.b0 * y + z1[s];
            z1[s] = c.b1 * y - c.a1 * o + z2[s];
            z2[s] = c.b2 * y - c.a2 * o;
            y = o;
        }
        if (fullyWet)
            x[i] = y;
        else
        {
            wet += wetInc;
            x[i] = in + wet * (y - in);
        }
    }
    for (int s = 0; s < ns; s++)
    {
        // Flush tiny values so the state never decays into slow denormals on silence.
        b.z1[ch][s] = (fabsf(z1[s]) < kTiny) ? 0.0f : z1[s];
        b.z2[ch][s] = (fabsf(z2[s]) < kTiny) ? 0.0f : z2[s];
    }
}

AUDIO_CORE_RAM void Processor::runBand(BandState& b, float* left, float* right, int n,
                                       float wetStart, float wetEnd)
{
    switch (b.active.channel)
    {
        case Channel::kStereo:
            runSections(b, 0, left, n, wetStart, wetEnd);
            runSections(b, 1, right, n, wetStart, wetEnd);
            break;
        case Channel::kLeft:
            runSections(b, 0, left, n, wetStart, wetEnd);
            break;
        case Channel::kRight:
            runSections(b, 1, right, n, wetStart, wetEnd);
            break;
        case Channel::kMid:
        case Channel::kSide:
        {
            const bool mid = b.active.channel == Channel::kMid;
            float* buf = scratchA;
            float* orig = scratchB;
            for (int start = 0; start < n; start += kChunk)
            {
                const int len = (n - start) < kChunk ? (n - start) : kChunk;
                float* l = left + start;
                float* r = right + start;
                for (int i = 0; i < len; i++)
                    buf[i] = mid ? (l[i] + r[i]) * 0.5f : (l[i] - r[i]) * 0.5f;
                const float ws = wetStart + (wetEnd - wetStart) * (float)start / (float)n;
                const float we = wetStart + (wetEnd - wetStart) * (float)(start + len) / (float)n;
                // Filter a copy and add the change back, so the other component is untouched.
                memcpy(orig, buf, sizeof(float) * len);
                runSections(b, 0, buf, len, ws, we);
                for (int i = 0; i < len; i++)
                {
                    const float d = buf[i] - orig[i];
                    if (mid)
                    {
                        l[i] += d;
                        r[i] += d;
                    }
                    else
                    {
                        l[i] += d;
                        r[i] -= d;
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

AUDIO_CORE_RAM void Processor::process(float* left, float* right, int n)
{
    for (int start = 0; start < n; start += kChunk)
    {
        const int len = (n - start) < kChunk ? (n - start) : kChunk;
        processChunk(left + start, right + start, len);
    }
}

AUDIO_CORE_RAM void Processor::processChunk(float* left, float* right, int n)
{
    // Bypass ramps between the input and the EQ's output, so keep the input while it is needed.
    const float mixTarget = bypassTarget ? 0.0f : 1.0f;
    const float mStart = mix;
    float mEnd = mStart;
    if (mEnd < mixTarget)
        mEnd = fminf(mixTarget, mEnd + fadeStep * (float)n);
    else if (mEnd > mixTarget)
        mEnd = fmaxf(mixTarget, mEnd - fadeStep * (float)n);
    mix = mEnd;
    const bool blend = !(mStart >= 1.0f && mEnd >= 1.0f);
    float* dryL = dryBufL;
    float* dryR = dryBufR;
    if (blend)
    {
        memcpy(dryL, left, sizeof(float) * n);
        memcpy(dryR, right, sizeof(float) * n);
    }

    // Drive settings and its on/off ramp.
    {
        const uint32_t v = driveVersion;
        if ((v & 1u) == 0 && v != driveSeen)
        {
            drive.set(driveTarget); // copies; if the UI wrote meanwhile, pick it up again next chunk
            std::atomic_signal_fence(std::memory_order_seq_cst);
            if (driveVersion == v)
                driveSeen = v;
        }
    }
    const bool driving = drive.active();
    const bool driveAll = driving && drive.wholeMix(); // whole mix: no boost tracking needed
    if (driving && !driveAll)
    {
        memset(boostL, 0, sizeof(float) * n);
        memset(boostR, 0, sizeof(float) * n);
    }

    for (int i = 0; i < kBands; i++)
    {
        updateBand(i, n);
        BandState& b = state[i];
        runDynamics(b, left, right, n);
        if (b.needsDesign)
        {
            b.sections = designWith(
              b.active.shape, b.active.slope, b.freq, b.gainDb + b.dynOffset, b.q, fs, b.coef);
            b.needsDesign = false;
        }

        // Crossfade: out while a structural change waits, in when enabled and settled.
        const float wetTarget = (b.active.enabled && !b.waiting) ? 1.0f : 0.0f;
        const float wetStart = b.wet;
        float wetEnd = wetStart;
        if (wetEnd < wetTarget)
            wetEnd = fminf(wetTarget, wetEnd + fadeStep * (float)n);
        else if (wetEnd > wetTarget)
            wetEnd = fmaxf(wetTarget, wetEnd - fadeStep * (float)n);
        b.wet = wetEnd;

        if (b.sections == 0 || (wetStart <= 0.0f && wetEnd <= 0.0f))
            continue;
        // A bell or shelf sitting at 0 dB does nothing: skip its filters (and start them from
        // silence when it moves again, so no old state is heard).
        const Shape sh = b.active.shape;
        if ((sh == Shape::kBell || sh == Shape::kLowShelf || sh == Shape::kHighShelf) &&
            fabsf(b.gainDb + b.dynOffset) < 0.005f)
        {
            memset(b.z1, 0, sizeof(b.z1));
            memset(b.z2, 0, sizeof(b.z2));
            continue;
        }
        const bool boosting = driving && !driveAll && (sh == Shape::kBell || sh == Shape::kLowShelf || sh == Shape::kHighShelf) && (b.gainDb + b.dynOffset) > 0.0f;
        if (boosting)
        {
            memcpy(preL, left, sizeof(float) * n);
            memcpy(preR, right, sizeof(float) * n);
        }
        runBand(b, left, right, n, wetStart, wetEnd);
        if (boosting)
        {
            for (int k = 0; k < n; k++)
            {
                boostL[k] += left[k] - preL[k];
                boostR[k] += right[k] - preR[k];
            }
        }
    }

    if (driveAll)
        drive.process(left, right, left, right, n); // reads each sample before adding to it
    else if (driving)
        drive.process(boostL, boostR, left, right, n);

    // Output gain, ramped across the chunk.
    const float gTarget = dbToLin(outputDbTarget);
    const float gStart = outputGain;
    float gEnd = gStart + (gTarget - gStart) * fminf(1.0f, glide * (float)n / (float)kChunk);
    if (fabsf(gEnd - gTarget) < 1e-5f)
        gEnd = gTarget;
    outputGain = gEnd;
    if (!(gStart == 1.0f && gEnd == 1.0f))
    {
        const float gInc = (gEnd - gStart) / (float)n;
        float g = gStart;
        for (int i = 0; i < n; i++)
        {
            g += gInc;
            left[i] *= g;
            right[i] *= g;
        }
    }

    if (blend)
    {
        const float mInc = (mEnd - mStart) / (float)n;
        float m = mStart;
        for (int i = 0; i < n; i++)
        {
            m += mInc;
            left[i] = dryL[i] + m * (left[i] - dryL[i]);
            right[i] = dryR[i] + m * (right[i] - dryR[i]);
        }
    }
}

} // namespace masterEq
