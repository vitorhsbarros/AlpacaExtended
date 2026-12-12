#include "masterEqStore.h"

#include "fileManager.h"
#include "fileTransfer.h"
#include "masterEqState.h"

#include <string.h>

using namespace masterEq;

namespace
{
constexpr uint32_t kMagic = 0x51454d41; // "AMEQ"
constexpr uint16_t kVersion = 1;
constexpr size_t kMaxSize = 512;

struct Writer
{
    uint8_t* p;
    size_t cap, n = 0;
    bool ok = true;
    template <typename T> void put(T v)
    {
        if (n + sizeof(T) > cap)
        {
            ok = false;
            return;
        }
        memcpy(p + n, &v, sizeof(T));
        n += sizeof(T);
    }
};

struct Reader
{
    const uint8_t* p;
    size_t len, n = 0;
    // Leaves v as it is when the data has run out (a field a newer version added).
    template <typename T> void get(T& v)
    {
        if (n + sizeof(T) > len)
            return;
        memcpy(&v, p + n, sizeof(T));
        n += sizeof(T);
    }
};

float clampf(float v, float lo, float hi)
{
    if (!(v == v))
        return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}

template <typename E> E clampEnum(uint8_t v, E count, E fallback)
{
    return v < (uint8_t)count ? (E)v : fallback;
}
} // namespace

size_t masterEqPack(uint8_t* out, size_t cap)
{
    const strMasterEqSettings& s = masterEqSettings;
    Writer w{ out, cap };
    w.put(kMagic);
    w.put(kVersion);
    w.put((uint16_t)0); // payload length, filled in below
    w.put((uint8_t)kBands);
    for (int i = 0; i < kBands; i++)
    {
        const BandSettings& b = s.band[i];
        w.put((uint8_t)b.enabled);
        w.put((uint8_t)b.shape);
        w.put((uint8_t)b.slope);
        w.put((uint8_t)b.channel);
        w.put(b.freq);
        w.put(b.gainDb);
        w.put(b.q);
        w.put((uint8_t)b.dynamic);
        w.put(b.thresholdDb);
        w.put(b.rangeDb);
        w.put(b.attackMs);
        w.put(b.releaseMs);
    }
    w.put(s.outputDb);
    w.put((uint8_t)s.bypass);

    const DriveSettings& d = s.drive;
    w.put((uint8_t)d.enabled);
    w.put((uint8_t)d.mode);
    w.put(d.driveDb);
    w.put(d.toneDb);
    w.put(d.mix);
    w.put((uint8_t)d.wholeMix);
    w.put((uint8_t)d.eco);
    w.put((uint8_t)kDriveModes);
    for (int m = 0; m < kDriveModes; m++)
    {
        w.put(d.params[m].depth);
        w.put(d.params[m].asym);
        w.put(d.params[m].a);
        w.put(d.params[m].b);
    }

    const BusCompSettings& c = s.busComp;
    w.put((uint8_t)c.enabled);
    w.put(c.thresholdDb);
    w.put(c.ratio);
    w.put(c.attack);
    w.put(c.release);
    w.put(c.makeupDb);
    w.put(c.hpf);
    w.put(c.mix);
    // Added after version 1 shipped: older files simply end here (defaults kept).
    w.put(c.color);
    w.put((uint8_t)c.colorHq);
    const StereoSettings& st = s.stereo;
    w.put(st.width);
    w.put(st.bassMono);
    w.put(st.filter);
    w.put(st.character);
    w.put(s.spectrum);
    // Snake Leg Master Delay page 2 (added later; older files end before this)
    w.put(s.delayExt.lowCutHz);
    w.put(s.delayExt.satMode);
    w.put(s.delayExt.drive);
    w.put(s.delayExt.wow);

    if (!w.ok)
        return 0;
    const uint16_t payload = (uint16_t)(w.n - 8);
    memcpy(out + 6, &payload, sizeof(payload));
    return w.n;
}

bool masterEqUnpack(const uint8_t* in, size_t len)
{
    Reader r{ in, len };
    uint32_t magic = 0;
    uint16_t version = 0, payload = 0;
    r.get(magic);
    r.get(version);
    r.get(payload);
    if (magic != kMagic || version == 0)
        return false;
    if ((size_t)payload + 8 < r.len)
        r.len = (size_t)payload + 8;

    strMasterEqSettings s;
    for (int i = 0; i < kBands; i++)
        s.band[i] = masterEqDefaultBand(i);

    uint8_t bands = 0;
    r.get(bands);
    for (int i = 0; i < bands; i++)
    {
        BandSettings b = i < kBands ? masterEqDefaultBand(i) : BandSettings();
        uint8_t en = 0, shape = 0, slope = 0, channel = 0, dyn = 0;
        r.get(en);
        r.get(shape);
        r.get(slope);
        r.get(channel);
        r.get(b.freq);
        r.get(b.gainDb);
        r.get(b.q);
        r.get(dyn);
        r.get(b.thresholdDb);
        r.get(b.rangeDb);
        r.get(b.attackMs);
        r.get(b.releaseMs);
        if (i >= kBands)
            continue;
        b.enabled = en != 0;
        b.shape = clampEnum(shape, Shape::kCount, Shape::kBell);
        b.slope = clampEnum(slope, Slope::kCount, Slope::k24dB);
        b.channel = clampEnum(channel, Channel::kCount, Channel::kStereo);
        b.dynamic = dyn != 0;
        b.freq = clampf(b.freq, kMinFreq, kMaxFreq);
        b.gainDb = clampf(b.gainDb, -kMaxGainDb, kMaxGainDb);
        b.q = clampf(b.q, kMinQ, kMaxQ);
        b.thresholdDb = clampf(b.thresholdDb, kMinThresholdDb, kMaxThresholdDb);
        b.rangeDb = clampf(b.rangeDb, kMinRangeDb, kMaxRangeDb);
        b.attackMs = clampf(b.attackMs, kMinAttackMs, kMaxAttackMs);
        b.releaseMs = clampf(b.releaseMs, kMinReleaseMs, kMaxReleaseMs);
        s.band[i] = b;
    }
    uint8_t bypass = 0;
    r.get(s.outputDb);
    r.get(bypass);
    s.outputDb = clampf(s.outputDb, -kMaxOutputDb, kMaxOutputDb);
    s.bypass = bypass != 0;

    DriveSettings& d = s.drive;
    uint8_t den = 0, mode = (uint8_t)d.mode, whole = 0, eco = 0, modes = 0;
    r.get(den);
    r.get(mode);
    r.get(d.driveDb);
    r.get(d.toneDb);
    r.get(d.mix);
    r.get(whole);
    r.get(eco);
    r.get(modes);
    for (int m = 0; m < modes; m++)
    {
        DriveModeParams p = m < kDriveModes ? d.params[m] : DriveModeParams{};
        r.get(p.depth);
        r.get(p.asym);
        r.get(p.a);
        r.get(p.b);
        if (m >= kDriveModes)
            continue;
        p.depth = clampf(p.depth, 0.0f, 1.0f);
        p.asym = clampf(p.asym, 0.0f, 1.0f);
        p.a = clampf(p.a, 0.0f, 1.0f);
        p.b = clampf(p.b, 0.0f, 1.0f);
        d.params[m] = p;
    }
    d.enabled = den != 0;
    d.mode = clampEnum(mode, DriveMode::kCount, DriveMode::kTubeWarm);
    d.driveDb = clampf(d.driveDb, 0.0f, kMaxDriveDb);
    d.toneDb = clampf(d.toneDb, -kMaxToneDb, kMaxToneDb);
    d.mix = clampf(d.mix, 0.0f, 1.0f);
    d.wholeMix = whole != 0;
    d.eco = eco != 0;

    BusCompSettings& c = s.busComp;
    uint8_t cen = 0;
    r.get(cen);
    r.get(c.thresholdDb);
    r.get(c.ratio);
    r.get(c.attack);
    r.get(c.release);
    r.get(c.makeupDb);
    r.get(c.hpf);
    r.get(c.mix);
    uint8_t chq = (uint8_t)c.colorHq;
    r.get(c.color);
    r.get(chq);
    c.colorHq = chq != 0;
    c.enabled = cen != 0;
    c = busCompClamp(c);

    StereoSettings& st = s.stereo;
    r.get(st.width);
    r.get(st.bassMono);
    r.get(st.filter);
    r.get(st.character);
    st = stereoClamp(st);
    r.get(s.spectrum);
    if (s.spectrum > 2)
        s.spectrum = 0;
    r.get(s.delayExt.lowCutHz);
    r.get(s.delayExt.satMode);
    r.get(s.delayExt.drive);
    r.get(s.delayExt.wow);
    if (s.delayExt.lowCutHz < 20 || s.delayExt.lowCutHz > 2000)
        s.delayExt.lowCutHz = 20;
    if (s.delayExt.satMode > 2)
        s.delayExt.satMode = 0;
    if (s.delayExt.drive > 100)
        s.delayExt.drive = 40;
    if (s.delayExt.wow > 100)
        s.delayExt.wow = 25;

    masterEqSettings = s;
    return true;
}

bool masterEqSaveFile(const char* path)
{
    uint8_t buf[kMaxSize];
    const size_t n = masterEqPack(buf, sizeof(buf));
    if (n == 0)
        return false;
    uint8_t status;
    do
        status = fileTransfer.saveMemoryToFile(buf, path, (uint32_t)n);
    while (status == fileTransferInProgress);
    return status == fileTransferEnd;
}

void masterEqLoadFile(const char* path)
{
    uint8_t buf[kMaxSize];
    uint8_t status;
    do
        status = fileTransfer.loadFileToMemory(path, buf, sizeof(buf), fileWholeOnce);
    while (status == fileTransferInProgress);
    if (status != fileTransferEnd || !masterEqUnpack(buf, sizeof(buf)))
    {
        masterEqResetAll(); // also applies
        return;
    }
    masterEqApplyAll();
}

bool masterEqCopyFile(const char* src, const char* dest)
{
    uint8_t status;
    do
        status = fileTransfer.copyFile(src, dest);
    while (status == fileTransferInProgress);
    return status == fileTransferEnd || status == fileTransferFileNoExist;
}

void masterEqMarkChanged()
{
    newFileManager.setProjectStructChanged();
}
