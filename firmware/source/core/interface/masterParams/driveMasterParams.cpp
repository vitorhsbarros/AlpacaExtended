// Alpaca master Drive page, opened with button 7 on the master EQ screen. Drive is EQ-linked:
// only what the bands boost is saturated, cuts stay clean and a flat EQ is not coloured.
//
// Buttons: 1 Mode (press again: Drive on/off; Shift + 1: EQ-linked / whole mix), 2 Drive (Shift + 2: 2x / 1x eco), 3 Depth, 4 Asym, 5 Tone, 6 Mix,
// 7 the mode's own controls (press again to swap A and B), 8 back to the EQ. Up/Down and
// Left/Right walk all eight values, the +/- buttons change the selected one (inner pair fine,
// outer pair coarse), Delete resets it.

#include "masterEqState.h"
#include "mtAudioEngine.h"
#include <masterParams/masterParams.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace masterEq;

namespace
{
enum DriveParam : uint8_t
{
    kDriveMode,
    kDriveGain,
    kDriveDepth,
    kDriveAsym,
    kDriveTone,
    kDriveMix,
    kDriveA,
    kDriveB,
    kDriveParamCount
};

float clampTo(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

float gainOf(const DriveSettings& d)
{
    return powf(10.0f, d.driveDb / 20.0f);
}

// "SAG" -> "Sag" for the button labels.
void titleCase(char* out, size_t len, const char* in)
{
    size_t i = 0;
    for (; in[i] && i + 1 < len; i++)
        out[i] = i == 0 ? in[i] : (char)((in[i] >= 'A' && in[i] <= 'Z') ? in[i] + 32 : in[i]);
    out[i] = 0;
}

float s_tfPeak = 1.0f; // scale of the drawn transfer curve, for the live marker
} // namespace

//==============================================================================================

void cMasterParams::driveShow()
{
    // The Drive page shares the EQ page's display slot (created by eqShowScreen).
    masterDriveControl = masterEqControl;
    if (masterDriveControl < 0)
        return;
    eqDriveView = true;
    driveRefreshTitle();
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
    display.setControlValue(masterDriveControl, kMasterPageDrive);
    display.setControlData(masterDriveControl, &masterDriveView);
    display.setControlShow(masterDriveControl);
    driveRefresh();
}

void cMasterParams::driveRefreshTitle()
{
    static const char* const kTitle[2][2] = {
        {"Master Drive  (EQ-linked, 2x oversampled)", "Master Drive  (EQ-linked, 1x eco)"},
        {"Master Drive  (whole mix, 2x oversampled)", "Master Drive  (whole mix, 1x eco)"}};
    const DriveSettings& d = masterEqSettings.drive;
    titleBar->setTitle(kTitle[d.wholeMix ? 1 : 0][d.eco ? 1 : 0]);
}

void cMasterParams::driveUpdateLive()
{
    strMasterDriveView& v = masterDriveView;
    const DriveSettings& d = masterEqSettings.drive;
    const float g = gainOf(d);
    const float boost = engine.getMasterEq().getDriveLevel() / g;
    if (!d.enabled || boost < 0.001f)
    {
        v.liveX = -1;
        snprintf(v.liveText, sizeof(v.liveText), "%s", d.enabled ? "no boost now" : "");
        return;
    }
    const float frac = fminf(1.0f, boost / 0.5f);
    // Ramp up to the level, so a slewing or hysteresis mode lands on its curve.
    float in[32], outs[32];
    for (int i = 0; i < 32; i++)
        in[i] = frac * 0.5f * (float)(i + 1) / 32.0f;
    driveSimulate(d.mode, d.current(), g, in, outs, 32);
    const float out = outs[31];
    v.liveX = (int16_t)(masterDriveTfX16(frac) / 16);
    v.liveY = (int16_t)(masterDriveTfY16(out / s_tfPeak) / 16);
    v.liveBar0 = (int16_t)(masterDriveTfX16(-frac) / 16);
    v.liveBar1 = (int16_t)v.liveX;
    snprintf(v.liveText, sizeof(v.liveText), "NOW boost %.0f dB", 20.0f * log10f(boost));
}

void cMasterParams::driveRefreshLive()
{
    driveUpdateLive();
    // Only redraw when the live marker moved.
    const strMasterDriveView& v = masterDriveView;
    if (v.liveX == driveDrawnX && v.liveY == driveDrawnY)
        return;
    driveDrawnX = v.liveX;
    driveDrawnY = v.liveY;
    display.refreshControl(masterDriveControl);
    display.synchronizeRefresh();
}

void cMasterParams::driveRefresh()
{
    strMasterDriveView& v = masterDriveView;
    const DriveSettings& d = masterEqSettings.drive;
    const DriveModeParams& p = d.current();
    const float g = gainOf(d);

    // Transfer: one cycle of a +-6 dB boost after one cycle of warm-up, so Tape and a slewing
    // Op-Amp draw their loops.
    {
        constexpr int kN = kMasterDrivePoints;
        float in[2 * kN], out[2 * kN];
        for (int i = 0; i < 2 * kN; i++)
            in[i] = 0.5f * sinf(2.0f * (float)M_PI * (float)i / (float)kN);
        driveSimulate(d.mode, p, g, in, out, 2 * kN);
        float peak = 1e-6f;
        for (int i = kN; i < 2 * kN; i++)
            peak = fmaxf(peak, fabsf(out[i]));
        s_tfPeak = peak;
        for (int i = 0; i < kN; i++)
        {
            v.tfX[i] = (int16_t)masterDriveTfX16(in[kN + i] / 0.5f);
            v.tfY[i] = (int16_t)masterDriveTfY16(out[kN + i] / peak);
        }
    }

    // Harmonics of a -12 dB boost: three cycles, the last one analysed.
    {
        constexpr int kN = 64;
        float in[3 * kN], out[3 * kN];
        for (int i = 0; i < 3 * kN; i++)
            in[i] = 0.25f * sinf(2.0f * (float)M_PI * (float)i / (float)kN);
        driveSimulate(d.mode, p, g, in, out, 3 * kN);
        const float* y = out + 2 * kN;
        float fund = 1e-9f;
        for (int k = 1; k <= kMasterDriveHarmonics; k++)
        {
            float re = 0.0f, im = 0.0f;
            for (int i = 0; i < kN; i++)
            {
                const float ph = 2.0f * (float)M_PI * (float)((k * i) % kN) / (float)kN;
                re += y[i] * cosf(ph);
                im += y[i] * sinf(ph);
            }
            const float mag = sqrtf(re * re + im * im);
            if (k == 1)
            {
                fund = fmaxf(mag, 1e-9f);
                v.harmDb[0] = 0.0f;
            }
            else
                v.harmDb[k - 1] = mag / fund < 1e-5f ? -100.0f : 20.0f * log10f(mag / fund);
        }
    }

    v.mode = (uint8_t)d.mode;
    v.enabled = d.enabled ? 1 : 0;
    v.selected = driveParam;
    snprintf(v.note, sizeof(v.note), "%s: %s", driveModeShort(d.mode), driveModeNote(d.mode));
    for (int i = 0; i < 2; i++)
    {
        snprintf(v.abName[i], sizeof(v.abName[i]), "%s", driveParamName(d.mode, i));
        const float val = i == 0 ? p.a : p.b;
        driveFormatParam(d.mode, i, val, v.abValue[i], sizeof(v.abValue[i]));
        v.abBar[i] = val;
    }

    char buf[16];
    auto field = [&](int i, const char* label, const char* value) {
        snprintf(v.fieldLabel[i], sizeof(v.fieldLabel[i]), "%s", label);
        snprintf(v.fieldValue[i], sizeof(v.fieldValue[i]), "%s", value);
    };
    field(kDriveMode, "MODE", driveModeShort(d.mode));
    snprintf(buf, sizeof(buf), "%+.1f", d.driveDb);
    field(kDriveGain, "DRIVE", buf);
    snprintf(buf, sizeof(buf), "%.0f%%", p.depth * 100.0f);
    field(kDriveDepth, "DEPTH", buf);
    snprintf(buf, sizeof(buf), "%.0f%%", p.asym * 100.0f);
    field(kDriveAsym, "ASYM", buf);
    snprintf(buf, sizeof(buf), "%+.1f", fabsf(d.toneDb) < 0.05f ? 0.0f : d.toneDb);
    field(kDriveTone, "TONE", buf);
    snprintf(buf, sizeof(buf), "%.0f%%", d.mix * 100.0f);
    field(kDriveMix, "MIX", buf);
    field(kDriveA, v.abName[0], v.abValue[0]);
    field(kDriveB, v.abName[1], v.abValue[1]);

    // Which bands feed the Drive right now.
    char list[24] = "";
    int boosting = 0;
    for (int b = 0; b < kBands; b++)
    {
        const BandSettings& s = masterEqSettings.band[b];
        if (s.enabled && canBeDynamic(s.shape) && (s.gainDb > 0.0f || (s.dynamic && s.rangeDb > 0.0f)))
        {
            char n[6];
            snprintf(n, sizeof(n), boosting ? ", %d" : "%d", b + 1);
            strncat(list, n, sizeof(list) - strlen(list) - 1);
            boosting++;
        }
    }
    if (!d.enabled)
        snprintf(v.status, sizeof(v.status), "Drive is off. Press Mode again to switch it on.");
    else if (d.wholeMix && masterEqSettings.bypass)
        snprintf(v.status, sizeof(v.status), "The EQ is bypassed, and Drive with it.");
    else if (d.wholeMix)
        snprintf(v.status, sizeof(v.status), "Driving the whole mix (after the EQ).");
    else if (masterEqSettings.bypass)
        snprintf(v.status, sizeof(v.status), "The EQ is bypassed, so nothing is driven.");
    else if (boosting == 0)
        snprintf(v.status, sizeof(v.status), "No band boosts, so nothing is driven yet.");
    else
        snprintf(v.status, sizeof(v.status), "Driving the boost of band%s %s", boosting > 1 ? "s" : "", list);
    snprintf(v.hint, sizeof(v.hint), "%s  7: %s/%s  Shift+1: %s  Shift+2: %s",
             d.wholeMix ? "Whole mix." : "Cuts stay clean.", v.abName[0], v.abName[1],
             d.wholeMix ? "EQ-linked" : "whole mix", d.eco ? "2x" : "1x eco");

    driveUpdateLive();
    display.refreshControl(masterDriveControl);
    driveRefreshLabels();
    display.synchronizeRefresh();
}

void cMasterParams::driveRefreshLabels()
{
    const DriveSettings& d = masterEqSettings.drive;
    const DriveModeParams& p = d.current();
    snprintf(eqLabelText[0], sizeof(eqLabelText[0]), "Mode");
    snprintf(eqLabelText2[0], sizeof(eqLabelText2[0]), "%s", d.enabled ? driveModeShort(d.mode) : "OFF");
    snprintf(eqLabelText[1], sizeof(eqLabelText[1]), "Drive");
    snprintf(eqLabelText2[1], sizeof(eqLabelText2[1]), "%+.1f dB", d.driveDb);
    snprintf(eqLabelText[2], sizeof(eqLabelText[2]), "Depth");
    snprintf(eqLabelText2[2], sizeof(eqLabelText2[2]), "%.0f %%", p.depth * 100.0f);
    snprintf(eqLabelText[3], sizeof(eqLabelText[3]), "Asym");
    snprintf(eqLabelText2[3], sizeof(eqLabelText2[3]), "%.0f %%", p.asym * 100.0f);
    snprintf(eqLabelText[4], sizeof(eqLabelText[4]), "Tone");
    snprintf(eqLabelText2[4], sizeof(eqLabelText2[4]), "%+.1f dB", fabsf(d.toneDb) < 0.05f ? 0.0f : d.toneDb);
    snprintf(eqLabelText[5], sizeof(eqLabelText[5]), "Mix");
    snprintf(eqLabelText2[5], sizeof(eqLabelText2[5]), "%.0f %%", d.mix * 100.0f);
    const int which = driveParam == kDriveB ? 1 : 0;
    titleCase(eqLabelText[6], sizeof(eqLabelText[6]), driveParamName(d.mode, which));
    driveFormatParam(d.mode, which, which ? p.b : p.a, eqLabelText2[6], sizeof(eqLabelText2[6]));
    snprintf(eqLabelText[7], sizeof(eqLabelText[7]), "EQ");
    snprintf(eqLabelText2[7], sizeof(eqLabelText2[7]), "back");
    for (uint8_t i = 0; i < 8; i++)
    {
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    display.setControlValue(frameControl, driveParam < kDriveA ? driveParam : 6);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
}

void cMasterParams::driveSelectParam(uint8_t n)
{
    if (n == 0 && buttons->isButtonPressed(interfaceButtonShift))
    {
        driveToggleScope();
        return;
    }
    if (n == 1 && buttons->isButtonPressed(interfaceButtonShift))
    {
        driveToggleEco();
        return;
    }
    if (n == 0 && driveParam == kDriveMode)
    {
        driveToggle();
        return;
    }
    if (n == 6)
        driveParam = driveParam == kDriveA ? kDriveB : kDriveA;
    else if (n < 6)
        driveParam = n;
    else
        return;
    driveRefresh();
}

void cMasterParams::driveStepParam(int dir)
{
    const int n = (int)driveParam + (dir > 0 ? 1 : -1);
    if (n < 0 || n >= kDriveParamCount)
        return;
    driveParam = (uint8_t)n;
    driveRefresh();
}

void cMasterParams::driveChangeValue(int16_t value)
{
    if (value == 0)
        return;
    DriveSettings& d = masterEqSettings.drive;
    DriveModeParams& p = d.current();
    const float v = (float)value;
    switch (driveParam)
    {
        case kDriveMode:
            d.mode = (DriveMode)(((int)d.mode + (value > 0 ? 1 : -1) + kDriveModes) % kDriveModes);
            break;
        case kDriveGain: d.driveDb = clampTo(roundf((d.driveDb + 0.5f * v) * 2.0f) / 2.0f, 0.0f, kMaxDriveDb); break;
        case kDriveDepth: p.depth = clampTo(roundf(p.depth * 100.0f + v) / 100.0f, 0.0f, 1.0f); break;
        case kDriveAsym: p.asym = clampTo(roundf(p.asym * 100.0f + v) / 100.0f, 0.0f, 1.0f); break;
        case kDriveTone: d.toneDb = clampTo(roundf((d.toneDb + 0.5f * v) * 2.0f) / 2.0f, -kMaxToneDb, kMaxToneDb); break;
        case kDriveMix: d.mix = clampTo(roundf(d.mix * 100.0f + v) / 100.0f, 0.0f, 1.0f); break;
        case kDriveA:
        case kDriveB:
        {
            const int which = driveParam == kDriveB ? 1 : 0;
            float& x = which ? p.b : p.a;
            const float step = driveParamStep(d.mode, which);
            if (step >= 0.5f)
                x = clampTo(roundf(x / step) * step + (value > 0 ? step : -step), 0.0f, 1.0f);
            else
                x = clampTo(roundf(x * 100.0f + v) / 100.0f, 0.0f, 1.0f);
            break;
        }
        default: return;
    }
    masterEqApplyDrive();
    driveRefresh();
}

void cMasterParams::driveResetValue()
{
    DriveSettings& d = masterEqSettings.drive;
    DriveModeParams& p = d.current();
    const DriveSettings defaults;
    const DriveModeParams def = driveDefaultParams(d.mode);
    switch (driveParam)
    {
        case kDriveMode: d.mode = defaults.mode; break;
        case kDriveGain: d.driveDb = defaults.driveDb; break;
        case kDriveDepth: p.depth = def.depth; break;
        case kDriveAsym: p.asym = def.asym; break;
        case kDriveTone: d.toneDb = defaults.toneDb; break;
        case kDriveMix: d.mix = defaults.mix; break;
        case kDriveA: p.a = def.a; break;
        case kDriveB: p.b = def.b; break;
        default: return;
    }
    masterEqApplyDrive();
    driveRefresh();
}

void cMasterParams::driveToggleScope()
{
    masterEqSettings.drive.wholeMix = !masterEqSettings.drive.wholeMix;
    masterEqApplyDrive();
    driveRefreshTitle();
    driveRefresh();
}

void cMasterParams::driveToggleEco()
{
    // 1x skips the oversampler: about half the cost of Drive, a little more aliasing up top.
    masterEqSettings.drive.eco = !masterEqSettings.drive.eco;
    masterEqApplyDrive();
    driveRefreshTitle();
    driveRefresh();
}

void cMasterParams::driveToggle()
{
    masterEqSettings.drive.enabled = !masterEqSettings.drive.enabled;
    masterEqApplyDrive();
    driveRefresh();
}
