#include "masterDrive.h"

#include <math.h>
#include <stdio.h>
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
constexpr float kTiny = 1e-20f;
constexpr float kGlideSeconds = 0.03f;
constexpr int kBlock = 128;

inline float clamp01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float dbToLin(float db)
{
    return powf(10.0f, db / 20.0f);
}

inline float flushTiny(float v)
{
    return fabsf(v) < kTiny ? 0.0f : v;
}

// Rational tanh, exact at +-3 where it meets +-1.
inline float tanhA(float x)
{
    if (x > 3.0f)
        return 1.0f;
    if (x < -3.0f)
        return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Linear below t - w, flat at t above t + w, a parabola in between (x >= 0).
inline float knee(float x, float t, float w)
{
    if (x <= t - w)
        return x;
    if (x >= t + w)
        return t;
    const float d = x - t + w;
    return x - d * d / (4.0f * w);
}

// Discrete stages: a blend of a soft and a harder sigmoid, both slope 1 at 0.
inline float discCurve(float x, float blend)
{
    const float soft = x / sqrtf(1.0f + x * x);
    const float x2 = x * x;
    const float hard = x / sqrtf(sqrtf(1.0f + x2 * x2));
    return soft + blend * (hard - soft);
}

struct ModeInfo
{
    const char* name;
    const char* shortName;
    const char* family;
    const char* note;
    const char* aName;
    const char* bName;
    DriveModeParams defaults;
};

const ModeInfo kModes[kDriveModes] = {
    { "OP-AMP", "Op-Amp", "IC", "clean until the rails, then hard, odd", "RAIL", "SLEW", { 0.6f, 0.1f, 0.5f, 0.2f } },
    { "DISCRETE CLEAN", "Disc Clean", "TRANS", "class-A transistor, soft", "CLASS", "FIZZ", { 0.2f, 0.2f, 0.0f, 0.2f } },
    { "DISCRETE GRIT", "Disc Grit", "TRANS", "harder, brighter transistor", "CLASS", "FIZZ", { 0.8f, 0.2f, 0.4f, 0.45f } },
    { "TUBE WARM", "Tube Warm", "TUBE", "triode, 2nd harmonic, soft", "SAG", "BLOOM", { 0.3f, 0.35f, 0.35f, 0.4f } },
    { "TUBE PUSH", "Tube Push", "TUBE", "pushed tube, 2nd + 3rd, squeezes", "SAG", "BLOOM", { 0.7f, 0.3f, 0.5f, 0.3f } },
    { "TAPE", "Tape", "TAPE", "soft squeeze, hysteresis, head bump", "SPEED", "HYST", { 0.4f, 0.15f, 0.5f, 0.4f } },
    { "TRANSFORMER", "Transformer", "IRON", "lows saturate first, even", "IRON", "LOAD", { 0.4f, 0.4f, 0.4f, 0.5f } },
    { "DIODE", "Diode", "DIODE", "clipping diodes: Ge soft, LED hard", "TYPE", "FOLD", { 0.5f, 0.3f, 0.5f, 0.2f } },
};

const ModeInfo& info(DriveMode m)
{
    const int i = (int)m;
    return kModes[i >= 0 && i < kDriveModes ? i : 0];
}

bool isTanhMode(DriveMode m)
{
    return m == DriveMode::kTubeWarm || m == DriveMode::kTubePush || m == DriveMode::kTape ||
           m == DriveMode::kTransformer;
}

bool isChoice(DriveMode m, int which)
{
    return which == 0 && (m == DriveMode::kTape || m == DriveMode::kDiode);
}
} // namespace

//==============================================================================================
// Names and value mappings

DriveModeParams driveDefaultParams(DriveMode mode)
{
    return info(mode).defaults;
}

DriveSettings::DriveSettings()
{
    for (int i = 0; i < kDriveModes; i++)
        params[i] = kModes[i].defaults;
}

const char* driveModeName(DriveMode mode)
{
    return info(mode).name;
}
const char* driveModeShort(DriveMode mode)
{
    return info(mode).shortName;
}
const char* driveModeFamily(DriveMode mode)
{
    return info(mode).family;
}
const char* driveModeNote(DriveMode mode)
{
    return info(mode).note;
}
const char* driveParamName(DriveMode mode, int which)
{
    return which == 0 ? info(mode).aName : info(mode).bName;
}

float driveRailDb(float a)
{
    return -12.0f + 12.0f * clamp01(a);
}
float driveBloomMs(float b)
{
    return 10.0f * powf(50.0f, clamp01(b));
}
float driveIronHz(float a)
{
    return 40.0f * powf(10.0f, clamp01(a));
}
int driveChoice3(float a)
{
    return a < 0.25f ? 0 : (a < 0.75f ? 1 : 2);
}

float driveParamStep(DriveMode mode, int which)
{
    return isChoice(mode, which) ? 0.5f : 0.01f;
}

void driveFormatParam(DriveMode mode, int which, float v, char* out, int len)
{
    v = clamp01(v);
    const int pct = (int)lroundf(v * 100.0f);
    if (which == 0)
    {
        switch (mode)
        {
            case DriveMode::kOpAmp: snprintf(out, len, "%+.1f dB", driveRailDb(v)); return;
            case DriveMode::kDiscreteClean:
            case DriveMode::kDiscreteGrit:
                if (pct == 0)
                    snprintf(out, len, "A");
                else
                    snprintf(out, len, "AB %d%%", pct);
                return;
            case DriveMode::kTape:
            {
                static const char* const kSpeeds[3] = { "7.5 ips", "15 ips", "30 ips" };
                snprintf(out, len, "%s", kSpeeds[driveChoice3(v)]);
                return;
            }
            case DriveMode::kTransformer: snprintf(out, len, "%.0f Hz", driveIronHz(v)); return;
            case DriveMode::kDiode:
            {
                static const char* const kTypes[3] = { "Ge", "Si", "LED" };
                snprintf(out, len, "%s", kTypes[driveChoice3(v)]);
                return;
            }
            default: break;
        }
    }
    else if (mode == DriveMode::kTubeWarm || mode == DriveMode::kTubePush)
    {
        snprintf(out, len, "%.0f ms", driveBloomMs(v));
        return;
    }
    snprintf(out, len, "%d %%", pct);
}

//==============================================================================================
// Shaper

void DriveShaper::setup(DriveMode m, const DriveModeParams& p, float sampleRate)
{
    (void)sampleRate;
    mode = m;
    const float d = clamp01(p.depth);
    const float s = clamp01(p.asym);
    sag = 0.0f;
    sagScale = 1.0f;
    slewStep = 0.0f;
    hyst = 0.0f;
    fold = 0.0f;
    cross = 0.0f;
    blend = 0.0f;
    k = 1.0f;
    bias = 0.0f;
    switch (m)
    {
        case DriveMode::kOpAmp:
        {
            const float r = dbToLin(driveRailDb(p.a));
            tP = r;
            tN = r * (1.0f - 0.5f * s);
            const float w = fmaxf(0.05f, 1.0f - d);
            wP = tP * w;
            wN = tN * w;
            const float slew = clamp01(p.b);
            slewStep = slew < 0.01f ? 0.0f : r * (0.05f + (1.0f - slew) * (1.0f - slew));
            break;
        }
        case DriveMode::kDiscreteClean:
        case DriveMode::kDiscreteGrit:
            blend = d;
            bias = s * 0.3f;
            cross = 0.25f * clamp01(p.a);
            break;
        case DriveMode::kTubeWarm:
            k = 1.0f + 1.5f * d;
            bias = s * 0.8f;
            sag = clamp01(p.a);
            break;
        case DriveMode::kTubePush:
            k = 1.8f + 2.0f * d;
            bias = s * 0.8f;
            sag = clamp01(p.a);
            break;
        case DriveMode::kTape:
            k = 1.0f + 1.5f * d;
            bias = s * 0.4f;
            hyst = clamp01(p.b);
            break;
        case DriveMode::kTransformer:
            k = 1.0f + 1.5f * d;
            bias = s * 0.5f;
            break;
        case DriveMode::kDiode:
        {
            static const float kThreshold[3] = { 0.35f, 0.6f, 1.0f };
            tP = kThreshold[driveChoice3(p.a)];
            tN = tP * (1.0f - 0.6f * s);
            const float w = fmaxf(0.05f, 0.85f - 0.75f * d);
            wP = tP * w;
            wN = tN * w;
            fold = clamp01(p.b);
            break;
        }
        default: break;
    }
    updateBias(bias);
}

AUDIO_CORE_RAM void DriveShaper::updateBias(float b)
{
    biasNow = b;
    if (isTanhMode(mode))
    {
        const float t = tanhA(k * b);
        cb = t;
        inv = 1.0f / fmaxf(0.05f, 1.0f - t * t);
        kIn = k * sagScale;
        kBias = k * b;
        outScale = inv / kIn;
    }
    else if (mode == DriveMode::kDiscreteClean || mode == DriveMode::kDiscreteGrit)
    {
        cb = discCurve(b, blend);
        const float e = 1e-3f;
        const float slope = (discCurve(b + e, blend) - discCurve(b - e, blend)) / (2.0f * e);
        inv = 1.0f / fmaxf(0.05f, slope);
    }
    else
    {
        cb = 0.0f;
        inv = 1.0f;
    }
}

void DriveShaper::reset()
{
    prevX = prevY = 0.0f;
    if (sag > 0.0f)
        setSag(0.0f);
}

AUDIO_CORE_RAM void DriveShaper::setSag(float env)
{
    if (sag <= 0.0f)
        return;
    // A loaded supply: less headroom (the curve squeezes earlier, small signals untouched) and
    // the operating point drifts, so loud passages get more even harmonics.
    const float e = fminf(env, 2.0f);
    sagScale = 1.0f + 0.5f * sag * e; // 1 / headroom
    updateBias(bias + 0.15f * sag * e);
}

AUDIO_CORE_RAM float DriveShaper::run(float x)
{
    float y;
    switch (mode)
    {
        case DriveMode::kOpAmp:
            y = x >= 0.0f ? knee(x, tP, wP) : -knee(-x, tN, wN);
            if (slewStep > 0.0f)
            {
                const float dy = clampf(y - prevY, -slewStep, slewStep);
                y = prevY + dy;
                prevY = y;
            }
            return y;
        case DriveMode::kDiscreteClean:
        case DriveMode::kDiscreteGrit:
        {
            const float xc = x - cross * x / (1.0f + 156.0f * x * x);
            return (discCurve(xc + biasNow, blend) - cb) * inv;
        }
        case DriveMode::kTubeWarm:
        case DriveMode::kTubePush:
            return (tanhA(kIn * x + kBias) - cb) * outScale;
        case DriveMode::kTape:
        {
            float lag = 0.0f;
            if (hyst > 0.0f)
            {
                const float dx = x - prevX;
                prevX = x;
                const float t0 = tanhA(k * x);
                // tanhA(200 dx) * x^2 / (x^2 + 0.02) with one divide instead of two.
                const float u = 200.0f * dx;
                const float x2 = x * x;
                float h;
                if (u > 3.0f || u < -3.0f)
                    h = (u > 0.0f ? x2 : -x2) / (x2 + 0.02f);
                else
                {
                    const float u2 = u * u;
                    h = u * (27.0f + u2) * x2 / ((27.0f + 9.0f * u2) * (x2 + 0.02f));
                }
                lag = hyst * 0.12f * h * (1.0f - t0 * t0);
            }
            return (tanhA(k * (x - lag) + kBias) - cb) * outScale;
        }
        case DriveMode::kTransformer: return (tanhA(k * x + kBias) - cb) * outScale;
        case DriveMode::kDiode:
        {
            const float c = x >= 0.0f ? knee(x, tP, wP) : -knee(-x, tN, wN);
            return c - fold * 0.7f * (x - c);
        }
        default: return x;
    }
}

void driveSimulate(DriveMode mode, const DriveModeParams& p, float driveGain, const float* in, float* out, int n)
{
    DriveShaper s;
    s.setup(mode, p, 88235.0f);
    s.reset();
    for (int i = 0; i < n; i++)
        out[i] = s.run(driveGain * in[i]);
}

//==============================================================================================
// Filters (RBJ cookbook)

namespace
{
void setCoef(DriveFilter& f, float b0, float b1, float b2, float a0, float a1, float a2)
{
    const float ia = 1.0f / a0;
    f.b0 = b0 * ia;
    f.b1 = b1 * ia;
    f.b2 = b2 * ia;
    f.a1 = a1 * ia;
    f.a2 = a2 * ia;
    f.flat = false;
}

void shelf(DriveFilter& f, float fs, float freq, float gainDb, bool high)
{
    if (fabsf(gainDb) < 0.01f)
    {
        f.setFlat();
        return;
    }
    const float A = powf(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * kPi * freq / fs;
    const float cs = cosf(w0), sn = sinf(w0);
    const float alpha = sn / 2.0f * sqrtf(2.0f); // shelf slope 1
    const float s = 2.0f * sqrtf(A) * alpha;
    if (high)
        setCoef(f, A * ((A + 1) + (A - 1) * cs + s), -2 * A * ((A - 1) + (A + 1) * cs), A * ((A + 1) + (A - 1) * cs - s),
                (A + 1) - (A - 1) * cs + s, 2 * ((A - 1) - (A + 1) * cs), (A + 1) - (A - 1) * cs - s);
    else
        setCoef(f, A * ((A + 1) - (A - 1) * cs + s), 2 * A * ((A - 1) - (A + 1) * cs), A * ((A + 1) - (A - 1) * cs - s),
                (A + 1) + (A - 1) * cs + s, -2 * ((A - 1) + (A + 1) * cs), (A + 1) + (A - 1) * cs - s);
}
} // namespace

void DriveFilter::lowShelf(float fs, float f, float gainDb)
{
    shelf(*this, fs, f, gainDb, false);
}

void DriveFilter::highShelf(float fs, float f, float gainDb)
{
    shelf(*this, fs, f, gainDb, true);
}

void DriveFilter::bell(float fs, float f, float gainDb, float q)
{
    const float A = powf(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * kPi * f / fs;
    const float cs = cosf(w0), alpha = sinf(w0) / (2.0f * q);
    setCoef(*this, 1 + alpha * A, -2 * cs, 1 - alpha * A, 1 + alpha / A, -2 * cs, 1 - alpha / A);
}

void DriveFilter::lowPass(float fs, float f)
{
    f = fminf(f, fs * 0.45f);
    const float w0 = 2.0f * kPi * f / fs;
    const float cs = cosf(w0), alpha = sinf(w0) / (2.0f * 0.7071f);
    setCoef(*this, (1 - cs) / 2, 1 - cs, (1 - cs) / 2, 1 + alpha, -2 * cs, 1 - alpha);
}

//==============================================================================================
// Oversampler

void Oversampler2x::design(float taps[kTaps])
{
    // Blackman-windowed sinc, cut-off at the original Nyquist. The taps at even distance from
    // the centre are zero in a half-band filter; set them exactly so the polyphase form holds.
    const int m = kTaps / 2;
    float sum = 0.0f;
    for (int i = 0; i < kTaps; i++)
    {
        const int t = i - m;
        float h;
        if (t == 0)
            h = 0.5f;
        else if ((t & 1) == 0)
            h = 0.0f;
        else
            h = sinf(kPi * 0.5f * (float)t) / (kPi * (float)t);
        const float w = 0.42f - 0.5f * cosf(2.0f * kPi * (float)i / (float)(kTaps - 1)) +
                        0.08f * cosf(4.0f * kPi * (float)i / (float)(kTaps - 1));
        taps[i] = h * w;
        sum += taps[i];
    }
    for (int i = 0; i < kTaps; i++)
        taps[i] /= sum;
}

void Oversampler2x::reset()
{
    memset(xh, 0, sizeof(xh));
    memset(rah, 0, sizeof(rah));
    memset(rbh, 0, sizeof(rbh));
    xp = rp = 0;
}

//==============================================================================================
// Engine

void DriveEngine::init(float sampleRate)
{
    fs = sampleRate;
    glide = 1.0f - expf(-(float)kBlock / (kGlideSeconds * fs));
    Oversampler2x::design(taps);
    dcCoef = expf(-2.0f * kPi * 10.0f / fs);
    settings = DriveSettings();
    pending = settings;
    pendingMode = false;
    amount = 0.0f;
    gain = dbToLin(settings.driveDb);
    toneDesigned = 1000.0f;
    tone.setFlat();
    toneGain = 1.0f;
    levelNow = 0.0f;
    applyMode();
    designed = true;
}

void DriveEngine::set(const DriveSettings& in)
{
    DriveSettings s = in;
    if ((int)s.mode >= kDriveModes)
        s.mode = DriveMode::kTubeWarm;
    s.driveDb = clampf(s.driveDb, 0.0f, kMaxDriveDb);
    s.toneDb = clampf(s.toneDb, -kMaxToneDb, kMaxToneDb);
    s.mix = clamp01(s.mix);

    if ((s.mode != modeNow || s.wholeMix != settings.wholeMix || s.eco != settings.eco) && amount > 0.0f)
    {
        // Fade the old mode (or scope) out first; process() switches when it reaches zero.
        pending = s;
        pendingMode = true;
        settings.enabled = s.enabled;
        return;
    }
    pendingMode = false;
    const bool modeChanged = s.mode != modeNow || s.eco != settings.eco;
    const DriveModeParams& p = s.current();
    const bool paramsChanged = memcmp(&p, &paramsNow, sizeof(p)) != 0;
    settings = s;
    if (modeChanged || paramsChanged)
        applyMode();
}

void DriveEngine::applyMode()
{
    const bool modeChanged = settings.mode != modeNow || !designed;
    modeNow = settings.mode;
    paramsNow = settings.current();
    const DriveModeParams& p = paramsNow;

    for (int c = 0; c < 2; c++)
        shaper[c].setup(modeNow, p, settings.eco ? fs : 2.0f * fs);

    pre.setFlat();
    post1.setFlat();
    post2.setFlat();
    voice.setFlat();
    voiceOn = false;
    sagAmount = 0.0f;
    switch (modeNow)
    {
        case DriveMode::kDiscreteClean:
        case DriveMode::kDiscreteGrit:
        {
            const float fizz = clamp01(p.b);
            pre.highShelf(fs, 3000.0f, 12.0f * fizz);
            post1.highShelf(fs, 3000.0f, -12.0f * fizz);
            break;
        }
        case DriveMode::kTubeWarm:
        case DriveMode::kTubePush:
            sagAmount = clamp01(p.a);
            sagAttack = 1.0f - expf(-1.0f / (0.005f * fs));
            sagRelease = 1.0f - expf(-1.0f / (0.001f * driveBloomMs(p.b) * fs));
            break;
        case DriveMode::kTape:
        {
            static const float kEmphasis[3] = { 6.0f, 3.0f, 1.5f };
            static const float kLoss[3] = { 7000.0f, 12000.0f, 18000.0f };
            static const float kBump[3] = { 40.0f, 60.0f, 100.0f };
            const int sp = driveChoice3(p.a);
            pre.highShelf(fs, 2500.0f, kEmphasis[sp]);
            post1.highShelf(fs, 2500.0f, -kEmphasis[sp]);
            post2.lowPass(fs, kLoss[sp]);
            voice.bell(fs, kBump[sp], 2.5f, 1.0f);
            voiceOn = true;
            break;
        }
        case DriveMode::kTransformer:
        {
            const float iron = driveIronHz(p.a);
            pre.lowShelf(fs, iron, 9.0f);
            post1.lowShelf(fs, iron, -9.0f);
            const float load = clamp01(p.b);
            if (load > 0.005f)
                post2.lowPass(fs, 18000.0f * (1.0f - 0.8f * load));
            break;
        }
        default: break;
    }

    if (modeChanged)
    {
        for (int c = 0; c < 2; c++)
        {
            os[c].reset();
            shaper[c].reset();
            sagEnv[c] = 0.0f;
            dcX[c] = dcY[c] = 0.0f;
        }
        pre.reset();
        post1.reset();
        post2.reset();
        voice.reset();
        tone.reset();
    }
}

AUDIO_CORE_RAM void DriveEngine::process(const float* boostL, const float* boostR, float* outL, float* outR, int n)
{
    const float step = fminf(1.0f, glide * (float)n / (float)kBlock);
    const float target = amountTarget();
    const float aStart = amount;
    float aEnd;
    if (pendingMode)
        aEnd = fmaxf(0.0f, aStart - (float)n / (0.015f * fs)); // quick linear fade before a mode change
    else
    {
        aEnd = aStart + (target - aStart) * step;
        if (fabsf(aEnd - target) < 1e-4f)
            aEnd = target;
    }
    amount = aEnd;

    // Drive gain glides sample by sample, so a change doesn't step the harmonics.
    const float gTarget = dbToLin(settings.driveDb);
    const float gStart = gain;
    gain += (gTarget - gain) * step;
    if (fabsf(gain - gTarget) < 1e-4f)
        gain = gTarget;
    const float gInc = (gain - gStart) / (float)n;
    const float igStart = 1.0f / gStart;
    const float igInc = (1.0f / gain - igStart) / (float)n;

    if (settings.toneDb != toneDesigned)
    {
        if (fabsf(settings.toneDb) < 0.01f)
            tone.setFlat();
        else
            tone.highShelf(fs, 1000.0f, settings.toneDb);
        toneGain = powf(10.0f, -settings.toneDb / 40.0f);
        toneDesigned = settings.toneDb;
    }

    const bool sagOn = sagAmount > 0.005f;
    const bool eco = settings.eco;
    const float aInc = (aEnd - aStart) / (float)n;
    float peak = 0.0f;
    for (int c = 0; c < 2; c++)
    {
        const float* boost = c == 0 ? boostL : boostR;
        float* out = c == 0 ? outL : outR;
        DriveShaper& sh = shaper[c];
        Oversampler2x& o = os[c];
        float x1 = dcX[c], y1 = dcY[c], env = sagEnv[c];
        float a = aStart;
        float g = gStart, ig = igStart;
        for (int i = 0; i < n; i++)
        {
            a += aInc;
            g += gInc;
            ig += igInc;
            const float b = boost[i];
            const float lvl = fabsf(b) * g;
            peak = fmaxf(peak, lvl);
            if (sagOn)
            {
                env += (lvl > env ? sagAttack : sagRelease) * (lvl - env);
                if ((i & 7) == 0) // the supply moves slowly: re-bias every 8 samples
                    sh.setSag(env);
            }
            const float xin = pre.flat ? b : pre.run(c, b);
            const float r = eco ? sh.run(g * xin) * ig - xin
                                : o.run(taps, xin, [&](float u) { return sh.run(g * u) * ig - u; });
            float hp = r - x1 + dcCoef * y1;
            x1 = r;
            y1 = hp;
            if (!post1.flat)
                hp = post1.run(c, hp);
            if (!post2.flat)
                hp = post2.run(c, hp);
            if (!tone.flat)
                hp = tone.run(c, hp) * toneGain;
            float add = hp;
            if (voiceOn)
                add += voice.run(c, b) - b;
            out[i] += a * add;
        }
        dcX[c] = flushTiny(x1);
        dcY[c] = flushTiny(y1);
        sagEnv[c] = flushTiny(env);
    }
    DriveFilter* filters[] = { &pre, &post1, &post2, &voice, &tone };
    for (DriveFilter* f : filters)
        for (int c = 0; c < 2; c++)
        {
            f->z1[c] = flushTiny(f->z1[c]);
            f->z2[c] = flushTiny(f->z2[c]);
        }

    levelNow = fmaxf(peak, levelNow * 0.9f);

    if (pendingMode && amount <= 0.0f)
    {
        settings = pending;
        pendingMode = false;
        applyMode();
    }
}

} // namespace masterEq
