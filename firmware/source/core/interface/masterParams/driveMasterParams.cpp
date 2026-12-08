// Alpaca master Drive page, opened with button 7 on the master EQ screen. Drive is EQ-linked:
// only what the bands boost is saturated, cuts stay clean and a flat EQ is not coloured.
//
// Buttons 1-5 pick Mode, Drive, Character, Tone and Mix, button 7 switches Drive on/off,
// button 8 goes back to the EQ. Up/Down and Left/Right also pick the value, the +/- buttons
// change it (inner pair fine, outer pair coarse), Delete resets it.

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
    kDriveCharacter,
    kDriveTone,
    kDriveMix,
    kDriveParamCount
};

float clampTo(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Harmonics of the saturator on one cycle of a -12 dB sine times the drive gain, in dB
// relative to the fundamental.
void driveHarmonics(const DriveSettings& d, float* outDb, int count)
{
    constexpr int kN = 64;
    const float g = powf(10.0f, d.driveDb / 20.0f);
    float y[kN];
    for (int i = 0; i < kN; i++)
        y[i] = driveShaper(d.mode, d.character, 0.25f * g * sinf(2.0f * (float)M_PI * (float)i / (float)kN));
    float fund = 0.0f;
    for (int k = 1; k <= count; k++)
    {
        float re = 0.0f, im = 0.0f;
        for (int i = 0; i < kN; i++)
        {
            const float ph = 2.0f * (float)M_PI * (float)(k * i) / (float)kN;
            re += y[i] * cosf(ph);
            im += y[i] * sinf(ph);
        }
        const float mag = sqrtf(re * re + im * im);
        if (k == 1)
        {
            fund = mag > 1e-9f ? mag : 1e-9f;
            outDb[0] = 0.0f;
        }
        else
            outDb[k - 1] = mag / fund < 1e-5f ? -100.0f : 20.0f * log10f(mag / fund);
    }
}
} // namespace

//==============================================================================================

void cMasterParams::driveShow()
{
    if (masterDriveControl < 0)
    {
        strControlProperties prop;
        prop.colors = nullptr;
        prop.text = nullptr;
        prop.data = &masterDriveView;
        prop.style = 0;
        prop.value = 0;
        prop.x = 0;
        prop.y = 30;
        prop.w = 800;
        prop.h = 394;
        masterDriveControl = display.createControl<cMasterDriveControl>(&prop);
    }
    eqDriveView = true;
    titleBar->setTitle("Master Drive  (EQ-linked)");
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
    display.setControlData(masterDriveControl, &masterDriveView);
    display.setControlShow(masterDriveControl);
    driveRefresh();
}

void cMasterParams::driveRefresh()
{
    strMasterDriveView& v = masterDriveView;
    const DriveSettings& d = masterEqSettings.drive;

    const float g = powf(10.0f, d.driveDb / 20.0f);
    float y[kMasterDrivePoints];
    float peak = 1e-6f;
    for (int i = 0; i < kMasterDrivePoints; i++)
    {
        // Input from -6 to +6 dB of boost (twice the harmonics test tone).
        const float x = 0.5f * (-1.0f + 2.0f * (float)i / (float)(kMasterDrivePoints - 1));
        y[i] = driveShaper(d.mode, d.character, g * x);
        peak = fmaxf(peak, fabsf(y[i]));
    }
    for (int i = 0; i < kMasterDrivePoints; i++)
        v.transfer[i] = (int16_t)masterDriveTfY16(y[i] / peak);
    driveHarmonics(d, v.harmDb, kMasterDriveHarmonics);
    v.mode = (uint8_t)d.mode;
    v.enabled = d.enabled ? 1 : 0;
    v.modeSelected = driveParam == kDriveMode ? 1 : 0;

    // Which bands feed the Drive right now.
    char list[24] = "";
    int boosting = 0;
    for (int b = 0; b < kBands; b++)
    {
        const BandSettings& s = masterEqSettings.band[b];
        if (s.enabled && canBeDynamic(s.shape) && (s.gainDb > 0.0f || (s.dynamic && s.rangeDb > 0.0f)))
        {
            char n[4];
            snprintf(n, sizeof(n), boosting ? ", %d" : "%d", b + 1);
            strncat(list, n, sizeof(list) - strlen(list) - 1);
            boosting++;
        }
    }
    if (!d.enabled)
        snprintf(v.status, sizeof(v.status), "Drive is off. Button 7 switches it on.");
    else if (masterEqSettings.bypass)
        snprintf(v.status, sizeof(v.status), "The EQ is bypassed, so nothing is driven.");
    else if (boosting == 0)
        snprintf(v.status, sizeof(v.status), "No band boosts, so nothing is driven yet.");
    else
        snprintf(v.status, sizeof(v.status), "Driving the boost of band%s %s", boosting > 1 ? "s" : "", list);
    snprintf(v.hint, sizeof(v.hint), "Only band boosts are driven, cuts stay clean.   +/-: change   delete: reset");

    display.refreshControl(masterDriveControl);
    driveRefreshLabels();
    display.synchronizeRefresh();
}

void cMasterParams::driveRefreshLabels()
{
    const DriveSettings& d = masterEqSettings.drive;
    snprintf(eqLabelText[0], sizeof(eqLabelText[0]), "Mode");
    snprintf(eqLabelText2[0], sizeof(eqLabelText2[0]), "%s", masterEqDriveModeShort(d.mode));
    snprintf(eqLabelText[1], sizeof(eqLabelText[1]), "Drive");
    snprintf(eqLabelText2[1], sizeof(eqLabelText2[1]), "%+.1f dB", d.driveDb);
    snprintf(eqLabelText[2], sizeof(eqLabelText[2]), "Character");
    snprintf(eqLabelText2[2], sizeof(eqLabelText2[2]), "%.0f %%", d.character * 100.0f);
    snprintf(eqLabelText[3], sizeof(eqLabelText[3]), "Tone");
    snprintf(eqLabelText2[3], sizeof(eqLabelText2[3]), "%+.1f dB", fabsf(d.toneDb) < 0.05f ? 0.0f : d.toneDb);
    snprintf(eqLabelText[4], sizeof(eqLabelText[4]), "Mix");
    snprintf(eqLabelText2[4], sizeof(eqLabelText2[4]), "%.0f %%", d.mix * 100.0f);
    snprintf(eqLabelText[5], sizeof(eqLabelText[5]), " ");
    snprintf(eqLabelText2[5], sizeof(eqLabelText2[5]), " ");
    snprintf(eqLabelText[6], sizeof(eqLabelText[6]), "On/Off");
    snprintf(eqLabelText2[6], sizeof(eqLabelText2[6]), "%s", d.enabled ? "ON" : "OFF");
    snprintf(eqLabelText[7], sizeof(eqLabelText[7]), "EQ");
    snprintf(eqLabelText2[7], sizeof(eqLabelText2[7]), "back");
    for (uint8_t i = 0; i < 8; i++)
    {
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    display.setControlValue(frameControl, driveParam);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
}

void cMasterParams::driveSelectParam(uint8_t n)
{
    if (n >= kDriveParamCount)
        return;
    driveParam = n;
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
    switch (driveParam)
    {
        case kDriveMode:
        {
            const int m = ((int)d.mode + (value > 0 ? 1 : -1) + 4) % 4;
            d.mode = (DriveMode)m;
            break;
        }
        case kDriveGain: d.driveDb = clampTo(roundf((d.driveDb + 0.5f * (float)value) * 2.0f) / 2.0f, 0.0f, kMaxDriveDb); break;
        case kDriveCharacter: d.character = clampTo(roundf(d.character * 100.0f + (float)value) / 100.0f, 0.0f, 1.0f); break;
        case kDriveTone: d.toneDb = clampTo(roundf((d.toneDb + 0.5f * (float)value) * 2.0f) / 2.0f, -kMaxToneDb, kMaxToneDb); break;
        case kDriveMix: d.mix = clampTo(roundf(d.mix * 100.0f + (float)value) / 100.0f, 0.0f, 1.0f); break;
        default: return;
    }
    masterEqApplyDrive();
    driveRefresh();
}

void cMasterParams::driveResetValue()
{
    DriveSettings& d = masterEqSettings.drive;
    const DriveSettings def;
    switch (driveParam)
    {
        case kDriveMode: d.mode = def.mode; break;
        case kDriveGain: d.driveDb = def.driveDb; break;
        case kDriveCharacter: d.character = def.character; break;
        case kDriveTone: d.toneDb = def.toneDb; break;
        case kDriveMix: d.mix = def.mix; break;
        default: return;
    }
    masterEqApplyDrive();
    driveRefresh();
}

void cMasterParams::driveToggle()
{
    masterEqSettings.drive.enabled = !masterEqSettings.drive.enabled;
    masterEqApplyDrive();
    driveRefresh();
}
