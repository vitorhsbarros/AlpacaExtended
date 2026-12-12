// Alpaca master Drive, opened with button 6 on the Master screen. Two pages, as Tracker CE's own
// screens: every value has its own soft button, button 7 = More (page 1 <-> 2), button 8 = Back
// to the Master screen. Up/Down and the +/- buttons change the selected value (lists: + moves up,
// the outer pair jumps further), Delete resets it.
//
// Page 1: 1 On/Off, 2 Mode, 3 Drive, 4 Mix, 5 Applies to (EQ-linked / whole mix), 6 Quality
// (2x / 1x eco). Page 2: 1 Depth, 2 Asym, 3 Tone, 4-5 the mode's own controls, 6 Tracker CE's
// mix-bus clip type.

#include "masterEqState.h"
#include "mtAudioEngine.h"
#include "fileManager.h"
#include <masterParams/masterParams.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace masterEq;

namespace
{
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
    // The Drive pages share the EQ page's display slot (created by eqShowScreen).
    masterDriveControl = masterEqControl;
    if (masterDriveControl < 0)
        return;
    eqDriveView = true;
    eqSpectrumTap(false);
    if (driveParam >= kDriveSlotCount)
        driveParam = kDriveSlotMode;
    driveRefreshTitle();
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
    display.setControlValue(masterDriveControl, kMasterPageDrive);
    display.setControlData(masterDriveControl, &masterDriveView);
    display.setControlShow(masterDriveControl);

    masterMoreLabel(true);
    driveRefresh();
}

// Button 7 = More, with page dots, as on Tracker CE's own two-page screens (Drive and Bus Comp);
// off: back to a plain label.
void cMasterParams::masterMoreLabel(bool on)
{
    if (on)
    {
        masterMoreData.dotIndicator.count = 2;
        display.setControlData(label[6], &masterMoreData);
        display.setAddControlStyle(label[6], controlStyleSpecialFx2);
        display.setControlColors(label[6], display.getTheme().moreButtonColors);
    }
    else
    {
        display.setRemoveControlStyle(label[6], controlStyleSpecialFx2);
        display.setControlColors(label[6], display.getTheme().activeLabelsColors);
    }
    display.refreshControl(label[6]);
}

void cMasterParams::driveRefreshTitle()
{
    const DriveSettings& d = masterEqSettings.drive;
    if (driveParam >= kDriveSlotDepth)
        snprintf(driveTitle, sizeof(driveTitle), "Master Drive 2/2  %s", driveModeShort(d.mode));
    else
        snprintf(driveTitle, sizeof(driveTitle), "Master Drive 1/2");
    titleBar->setTitle(driveTitle);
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
    if (driveParam >= kDriveSlotDepth)
        return; // the meter is on page 1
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

    v.page = driveParam >= kDriveSlotDepth ? 1 : 0;
    v.selected = driveParam;
    v.mode = (uint8_t)d.mode;
    v.enabled = d.enabled ? 1 : 0;
    v.wholeMix = d.wholeMix ? 1 : 0;
    v.eco = d.eco ? 1 : 0;
    uint8_t clip = mtProject.values.saturationType;
    v.clip = clip < kMasterDriveClips ? clip : 0;
    for (int m = 0; m < kMasterDriveModes && m < kDriveModes; m++)
        snprintf(v.modeName[m], sizeof(v.modeName[m]), "%s", driveModeShort((DriveMode)m));
    for (int c = 0; c < kMasterDriveClips; c++)
        snprintf(v.clipName[c], sizeof(v.clipName[c]), "%s", masterClipName((uint8_t)c));
    v.gain = d.driveDb / kMaxDriveDb;
    v.mix = d.mix;
    v.depth = p.depth;
    v.asym = p.asym;
    v.tone = d.toneDb / kMaxToneDb;
    v.a = p.a;
    v.b = p.b;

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
        snprintf(v.status, sizeof(v.status), "Bypassed");
    else if (masterEqSettings.bypass && !d.wholeMix)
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
    driveDrawnX = (int16_t)(v.live * 64.0f);
    display.refreshControl(masterDriveControl);
    driveRefreshLabels();
    display.synchronizeRefresh();
}

void cMasterParams::driveRefreshLabels()
{
    const DriveSettings& d = masterEqSettings.drive;
    const DriveModeParams& p = d.current();
    const bool page2 = driveParam >= kDriveSlotDepth;
    if (!page2)
    {
        snprintf(eqLabelText[0], sizeof(eqLabelText[0]), "Drive");
        snprintf(eqLabelText2[0], sizeof(eqLabelText2[0]), "%s", d.enabled ? "On" : "Off");
        snprintf(eqLabelText[1], sizeof(eqLabelText[1]), "Mode");
        snprintf(eqLabelText2[1], sizeof(eqLabelText2[1]), "%s", driveModeShort(d.mode));
        snprintf(eqLabelText[2], sizeof(eqLabelText[2]), "Drive");
        snprintf(eqLabelText2[2], sizeof(eqLabelText2[2]), "%+.1f dB", d.driveDb);
        snprintf(eqLabelText[3], sizeof(eqLabelText[3]), "Mix");
        snprintf(eqLabelText2[3], sizeof(eqLabelText2[3]), "%.0f %%", d.mix * 100.0f);
        snprintf(eqLabelText[4], sizeof(eqLabelText[4]), "Applies to");
        snprintf(eqLabelText2[4], sizeof(eqLabelText2[4]), "%s", d.wholeMix ? "Whole mix" : "EQ-linked");
        snprintf(eqLabelText[5], sizeof(eqLabelText[5]), "Quality");
        snprintf(eqLabelText2[5], sizeof(eqLabelText2[5]), "%s", d.eco ? "1x eco" : "2x");
    }
    else
    {
        snprintf(eqLabelText[0], sizeof(eqLabelText[0]), "Depth");
        snprintf(eqLabelText2[0], sizeof(eqLabelText2[0]), "%.0f %%", p.depth * 100.0f);
        snprintf(eqLabelText[1], sizeof(eqLabelText[1]), "Asym");
        snprintf(eqLabelText2[1], sizeof(eqLabelText2[1]), "%.0f %%", p.asym * 100.0f);
        snprintf(eqLabelText[2], sizeof(eqLabelText[2]), "Tone");
        snprintf(eqLabelText2[2], sizeof(eqLabelText2[2]), "%+.1f dB", fabsf(d.toneDb) < 0.05f ? 0.0f : d.toneDb);
        for (int which = 0; which < 2; which++)
        {
            titleCase(eqLabelText[3 + which], sizeof(eqLabelText[3 + which]), driveParamName(d.mode, which));
            driveFormatParam(d.mode, which, which ? p.b : p.a, eqLabelText2[3 + which], sizeof(eqLabelText2[3 + which]));
        }
        snprintf(eqLabelText[5], sizeof(eqLabelText[5]), "Clip");
        snprintf(eqLabelText2[5], sizeof(eqLabelText2[5]), "%s", masterClipName(mtProject.values.saturationType));
    }
    snprintf(eqLabelText[6], sizeof(eqLabelText[6]), "More");
    eqLabelText2[6][0] = 0;
    snprintf(eqLabelText[7], sizeof(eqLabelText[7]), "Back");
    eqLabelText2[7][0] = 0;
    masterMoreData.dotIndicator.current = page2 ? 1 : 0;
    for (uint8_t i = 0; i < 8; i++)
    {
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    display.setControlValue(frameControl, driveParam % 6);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
}

void cMasterParams::driveSelectParam(uint8_t n)
{
    const bool page2 = driveParam >= kDriveSlotDepth;
    if (n == 6)
    {
        // More: the other page, its first value selected.
        driveParam = page2 ? kDriveSlotOn : kDriveSlotDepth;
        driveRefreshTitle();
    }
    else if (n < 6)
        driveParam = (uint8_t)(n + (page2 ? 6 : 0));
    else
        return;
    driveRefresh();
}

void cMasterParams::driveStepParam(int dir)
{
    (void)dir; // every value has its own button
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
        case kDriveSlotOn:
        {
            const bool on = value < 0; // two-entry lists: + moves up (first), - moves down (second)
            if (on == d.enabled)
                return;
            d.enabled = on;
            break;
        }
        case kDriveSlotMode:
        {
            // A list: + moves up it, the outer +/- jump further (as Tracker CE's lists).
            int m = (int)d.mode - value;
            m = m < 0 ? 0 : (m >= kDriveModes ? kDriveModes - 1 : m);
            if (m == (int)d.mode)
                return;
            d.mode = (DriveMode)m;
            break;
        }
        case kDriveSlotGain: d.driveDb = clampTo(roundf((d.driveDb + 0.5f * v) * 2.0f) / 2.0f, 0.0f, kMaxDriveDb); break;
        case kDriveSlotMix: d.mix = clampTo(roundf(d.mix * 100.0f + v) / 100.0f, 0.0f, 1.0f); break;
        case kDriveSlotScope:
        {
            const bool whole = value < 0;
            if (whole == d.wholeMix)
                return;
            d.wholeMix = whole;
            break;
        }
        case kDriveSlotQuality:
        {
            const bool eco = value < 0;
            if (eco == d.eco)
                return;
            d.eco = eco;
            break;
        }
        case kDriveSlotDepth: p.depth = clampTo(roundf(p.depth * 100.0f + v) / 100.0f, 0.0f, 1.0f); break;
        case kDriveSlotAsym: p.asym = clampTo(roundf(p.asym * 100.0f + v) / 100.0f, 0.0f, 1.0f); break;
        case kDriveSlotTone: d.toneDb = clampTo(roundf((d.toneDb + 0.5f * v) * 2.0f) / 2.0f, -kMaxToneDb, kMaxToneDb); break;
        case kDriveSlotA:
        case kDriveSlotB:
        {
            const int which = driveParam == kDriveSlotB ? 1 : 0;
            float& x = which ? p.b : p.a;
            const float step = driveParamStep(d.mode, which);
            if (step >= 0.5f)
                x = clampTo(roundf(x / step) * step + (float)value * step, 0.0f, 1.0f);
            else
                x = clampTo(roundf(x * 100.0f + v) / 100.0f, 0.0f, 1.0f);
            break;
        }
        case kDriveSlotClip:
        {
            int c = (int)mtProject.values.saturationType - value;
            c = c < 0 ? 0 : (c >= kMasterDriveClips ? kMasterDriveClips - 1 : c);
            setMasterClip((uint8_t)c);
            driveRefresh();
            return;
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
        case kDriveSlotOn: d.enabled = defaults.enabled; break;
        case kDriveSlotMode: d.mode = defaults.mode; break;
        case kDriveSlotGain: d.driveDb = defaults.driveDb; break;
        case kDriveSlotMix: d.mix = defaults.mix; break;
        case kDriveSlotScope: d.wholeMix = defaults.wholeMix; break;
        case kDriveSlotQuality: d.eco = defaults.eco; break;
        case kDriveSlotDepth: p.depth = def.depth; break;
        case kDriveSlotAsym: p.asym = def.asym; break;
        case kDriveSlotTone: d.toneDb = defaults.toneDb; break;
        case kDriveSlotA: p.a = def.a; break;
        case kDriveSlotB: p.b = def.b; break;
        case kDriveSlotClip:
            setMasterClip((uint8_t)SaturationType::kSaturationMin);
            driveRefresh();
            return;
        default: return;
    }
    masterEqApplyDrive();
    driveRefresh();
}

void cMasterParams::setMasterClip(uint8_t type)
{
    if (type >= (uint8_t)SaturationType::kSaturationTypeEnd)
        type = (uint8_t)SaturationType::kSaturationMin;
    if (type == mtProject.values.saturationType)
        return;
    mtProject.values.saturationType = type;
    engine.setSaturationType((SaturationType)type);
    newFileManager.setProjectStructChanged();
}
