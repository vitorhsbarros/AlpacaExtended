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
    const float boost = engine.getMasterEq().getDriveLevel() / gainOf(d);
    if (!d.enabled || boost < 0.001f)
    {
        v.live = -1.0f;
        v.liveText[0] = 0;
        return;
    }
    // Meter: -30..0 dB of boost into the shaper.
    const float db = 20.0f * log10f(boost);
    v.live = clampTo((db + 30.0f) / 30.0f, 0.0f, 1.0f);
    snprintf(v.liveText, sizeof(v.liveText), "%.0fdB", db);
}

void cMasterParams::driveRefreshLive()
{
    driveUpdateLive();
    // Only redraw when the live marker moved.
    const strMasterDriveView& v = masterDriveView;
    const int16_t step = (int16_t)(v.live * 64.0f);
    if (step == driveDrawnX)
        return;
    driveDrawnX = step;
    display.refreshControl(masterDriveControl);
    display.synchronizeRefresh();
}

void cMasterParams::driveRefresh()
{
    strMasterDriveView& v = masterDriveView;
    const DriveSettings& d = masterEqSettings.drive;
    const DriveModeParams& p = d.current();

    v.mode = (uint8_t)d.mode;
    v.enabled = d.enabled ? 1 : 0;
    v.selected = driveParam;
    for (int m = 0; m < kMasterDriveModes && m < kDriveModes; m++)
        snprintf(v.modeName[m], sizeof(v.modeName[m]), "%s", driveModeShort((DriveMode)m));
    v.bar[0] = d.driveDb / kMaxDriveDb;
    v.bar[1] = p.depth;
    v.bar[2] = p.asym;
    v.bar[3] = d.toneDb / kMaxToneDb;
    v.bar[4] = d.mix;
    v.bar[5] = p.a;
    v.bar[6] = p.b;
    for (int i = 0; i < 2; i++)
        titleCase(v.abName[i], sizeof(v.abName[i]), driveParamName(d.mode, i));

    // Which bands feed the Drive right now.
    char list[24] = "";
    int boosting = 0;
    for (int b = 0; b < kBands; b++)
    {
        const BandSettings& s = masterEqSettings.band[b];
        if (s.enabled && canBeDynamic(s.shape) && (s.gainDb > 0.0f || (s.dynamic && s.rangeDb > 0.0f)))
        {
            char n[6];
            snprintf(n, sizeof(n), boosting ? ",%d" : "%d", b + 1);
            strncat(list, n, sizeof(list) - strlen(list) - 1);
            boosting++;
        }
    }
    if (!d.enabled)
        snprintf(v.status, sizeof(v.status), "Off");
    else if (masterEqSettings.bypass)
        snprintf(v.status, sizeof(v.status), "EQ bypassed");
    else if (d.wholeMix)
        snprintf(v.status, sizeof(v.status), "Whole mix");
    else if (boosting == 0)
        snprintf(v.status, sizeof(v.status), "No boost");
    else if (boosting > 3)
        snprintf(v.status, sizeof(v.status), "%d bands", boosting);
    else
        snprintf(v.status, sizeof(v.status), "Band%s %s", boosting > 1 ? "s" : "", list);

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
        {
            // A list: + moves up it, the outer +/- jump further (as Tracker CE's lists).
            int m = (int)d.mode - value;
            m = m < 0 ? 0 : (m >= kDriveModes ? kDriveModes - 1 : m);
            if (m == (int)d.mode)
                return;
            d.mode = (DriveMode)m;
            break;
        }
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
                x = clampTo(roundf(x / step) * step + (float)value * step, 0.0f, 1.0f);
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
