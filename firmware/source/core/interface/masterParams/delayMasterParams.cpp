// Snake Leg: the Master Delay's two pages (Mix, Low cut, Saturate, Drive, Wow added to the
// stock PingPong, Sync, Rate, Time, Feedback, Filter and Line in). Soft buttons select,
// Up/Down (and +/-) change, button 7 = More, button 8 = Back. Page-2 values are saved in
// masterEq.bin (masterEqSettings.delayExt); Mix is Tracker CE's own Delay return level.

#include "masterEqState.h"
#include "fileManager.h"
#include <masterParams/masterParams.h>
#include "mtAudioEngine.h"
#include "mtStructs.h"

#include <stdio.h>

namespace
{
// Low cut steps (Hz); the first is off
const uint16_t kLowCutSteps[] = { 20,  30,  40,  50,  60,  80,  100, 120, 150,  180, 220,
                                  270, 330, 400, 500, 600, 800, 1000, 1200, 1500, 2000 };
constexpr int kLowCutCount = sizeof(kLowCutSteps) / sizeof(kLowCutSteps[0]);

int lowCutIndex(uint16_t hz)
{
    int best = 0;
    for (int i = 0; i < kLowCutCount; i++)
        if (kLowCutSteps[i] <= hz)
            best = i;
    return best;
}

int clampInt(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
} // namespace

uint8_t cMasterParams::delayParamId() const
{
    static const uint8_t page1[6] = { 0, 1, 2, 3, 4, kDelayParamMix };
    static const uint8_t page2[6] = { kDelayParamLowCut, 5, kDelayParamSat,
                                      kDelayParamDrive,  kDelayParamWow, 6 };
    uint8_t col = selectedPlaceDelay < 6 ? selectedPlaceDelay : 0;
    return delayPage ? page2[col] : page1[col];
}

// Soft buttons 1-6 on the delay pages; 7 = More, 8 = Back are set in switchToDelayScreen.
void cMasterParams::delayButton(uint8_t column)
{
    if (delayPage == 0)
    {
        const bool sync = mtProject.values.delayParams & 0b01000000;
        if (column == 2 && !sync)
            return; // Rate only with Sync on
        if (column == 3 && sync)
            return; // Time only with Sync off
        // stock: pressing PingPong / Sync / Rate again steps the list
        if (column == selectedPlaceDelay)
        {
            if (column == 0)
                changeDelayPingPongEnable(1, true);
            else if (column == 1)
                changeDelaySyncEnable(1, true);
            else if (column == 2)
                changeDelayRate(1, true);
        }
    }
    else if (column == 5 && buttons->isButtonPressed(interfaceButtonShift))
    {
        // stock: Shift + Line in mutes the line-in send
        mtProject.values.lineInDelaySendMute = !mtProject.values.lineInDelaySendMute;
        engine.refreshLineInStreamDelaySend();
        showLineInDelaySend();
        return;
    }
    selectedPlaceDelay = column;
    refreshDelayFrame();
}

// ---- show

void cMasterParams::showDelayMix()
{
    if (delayPage != 0)
        return;
    snprintf(delayExtVal[0], sizeof(delayExtVal[0]), "%d %%", mtProject.values.delayVolume);
    display.setControlValue(barControl[5], mtProject.values.delayVolume);
    display.refreshControl(barControl[5]);
    display.setControlText2(label[5], delayExtVal[0]);
    display.refreshControl(label[5]);
}

void cMasterParams::showDelayLowCut()
{
    if (delayPage == 0)
        return;
    uint16_t hz = masterEqSettings.delayExt.lowCutHz;
    if (hz <= 20)
        snprintf(delayExtVal[1], sizeof(delayExtVal[1]), "Off");
    else
        snprintf(delayExtVal[1], sizeof(delayExtVal[1]), "%d Hz", hz);
    display.setControlValue(barControl[0], lowCutIndex(hz) * 100 / (kLowCutCount - 1));
    display.refreshControl(barControl[0]);
    display.setControlText2(label[0], delayExtVal[1]);
    display.refreshControl(label[0]);
}

void cMasterParams::showDelaySaturation()
{
    if (delayPage == 0)
        return;
    static const char* const names[3] = { "Off", "Analog", "Tape" };
    uint8_t m = masterEqSettings.delayExt.satMode;
    if (m > 2)
        m = 0;
    display.setControlValue(saturationList, m);
    display.refreshControl(saturationList);
    display.setControlText2(label[2], names[m]);
    display.refreshControl(label[2]);
    // Drive needs a mode, Wow needs Tape
    showDelayDrive();
    showDelayWow();
}

void cMasterParams::showDelayDrive()
{
    if (delayPage == 0)
        return;
    const DelayExtSettings& d = masterEqSettings.delayExt;
    const bool active = d.satMode != 0;
    snprintf(delayExtVal[2], sizeof(delayExtVal[2]), active ? "%d %%" : "--", d.drive);
    barData[3].value = active ? display.getTheme().white : display.getTheme().grey_22;
    display.setControlColors(label[3], active ? display.getTheme().activeLabelsColors
                                               : display.getTheme().inactiveLabelsColors);
    display.setControlValue(barControl[3], d.drive);
    display.refreshControl(barControl[3]);
    display.setControlText2(label[3], delayExtVal[2]);
    display.refreshControl(label[3]);
}

void cMasterParams::showDelayWow()
{
    if (delayPage == 0)
        return;
    const DelayExtSettings& d = masterEqSettings.delayExt;
    const bool active = d.satMode == 2;
    snprintf(delayExtVal[3], sizeof(delayExtVal[3]), active ? "%d %%" : "--", d.wow);
    barData[4].value = active ? display.getTheme().white : display.getTheme().grey_22;
    display.setControlColors(label[4], active ? display.getTheme().activeLabelsColors
                                               : display.getTheme().inactiveLabelsColors);
    display.setControlValue(barControl[4], d.wow);
    display.refreshControl(barControl[4]);
    display.setControlText2(label[4], delayExtVal[3]);
    display.refreshControl(label[4]);
}

// ---- change

void cMasterParams::changeDelayMix(int16_t val)
{
    mtProject.values.delayVolume =
      (uint8_t)clampInt(mtProject.values.delayVolume + val, DELAY_VOLUME_MIN, DELAY_VOLUME_MAX);
    newFileManager.setProjectStructChanged();
    engine.refreshDelayVolume();
    showDelayMix();
}

void cMasterParams::changeDelayLowCut(int16_t val)
{
    // +/-10 from the big buttons jumps a few steps
    int step = val > 1 ? 3 : (val < -1 ? -3 : val);
    int i = clampInt(lowCutIndex(masterEqSettings.delayExt.lowCutHz) + step, 0, kLowCutCount - 1);
    masterEqSettings.delayExt.lowCutHz = kLowCutSteps[i];
    masterEqApplyDelayExt();
    showDelayLowCut();
}

void cMasterParams::changeDelaySaturation(int16_t val)
{
    int step = val > 0 ? 1 : (val < 0 ? -1 : 0);
    masterEqSettings.delayExt.satMode =
      (uint8_t)clampInt(masterEqSettings.delayExt.satMode + step, 0, 2);
    masterEqApplyDelayExt();
    showDelaySaturation();
}

void cMasterParams::changeDelayDrive(int16_t val)
{
    if (masterEqSettings.delayExt.satMode == 0)
        return;
    masterEqSettings.delayExt.drive = (uint8_t)clampInt(masterEqSettings.delayExt.drive + val, 0, 100);
    masterEqApplyDelayExt();
    showDelayDrive();
}

void cMasterParams::changeDelayWow(int16_t val)
{
    if (masterEqSettings.delayExt.satMode != 2)
        return;
    masterEqSettings.delayExt.wow = (uint8_t)clampInt(masterEqSettings.delayExt.wow + val, 0, 100);
    masterEqApplyDelayExt();
    showDelayWow();
}

// ---- defaults

void cMasterParams::setDefaultDelayMix()
{
    mtProject.values.delayVolume = 100;
    newFileManager.setProjectStructChanged();
    engine.refreshDelayVolume();
    showDelayMix();
}

void cMasterParams::setDefaultDelayLowCut()
{
    masterEqSettings.delayExt.lowCutHz = 20;
    masterEqApplyDelayExt();
    showDelayLowCut();
}

void cMasterParams::setDefaultDelaySaturation()
{
    masterEqSettings.delayExt.satMode = 0;
    masterEqApplyDelayExt();
    showDelaySaturation();
}

void cMasterParams::setDefaultDelayDrive()
{
    masterEqSettings.delayExt.drive = 40;
    masterEqApplyDelayExt();
    showDelayDrive();
}

void cMasterParams::setDefaultDelayWow()
{
    masterEqSettings.delayExt.wow = 25;
    masterEqApplyDelayExt();
    showDelayWow();
}
