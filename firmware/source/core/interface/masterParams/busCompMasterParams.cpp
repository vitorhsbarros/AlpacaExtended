// Alpaca master Bus Comp page, opened with the Limiter button on the Master screen. A
// stereo-linked VCA-style bus compressor after the master EQ and Drive; Tracker CE's limiter
// stays behind it as the safety ceiling.
//
// Buttons: 1 Threshold, 2 Ratio, 3 Attack, 4 Release, 5 Make-up, 6 S/C HPF (press again: key
// source), 7 Mix (press again: ceiling; Shift + 7: Bus Comp in/out), 8 back to the Master
// screen (Shift + 8: Tracker CE's own limiter page). Up/Down and Left/Right walk all the values,
// the +/- buttons change the selected one, Delete resets it.

#include "ampLogarythmicValues.h"
#include "fileManager.h"
#include "masterEqState.h"
#include "mtAudioEngine.h"
#include <masterParams/masterParams.h>

#include <cr_section_macros.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace masterEq;

namespace
{
__BSS(SRAM_OC) strMasterBusCompView s_busCompView;
__BSS(SRAM_OC) char s_busCompTitle[64];

float clampTo(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Lists: + moves up the list (towards index 0), the outer +/- jump further, as Tracker CE's own
// lists do on the Mini.
int stepList(int idx, int value, int count)
{
    idx -= value;
    return idx < 0 ? 0 : (idx >= count ? count - 1 : idx);
}

float ceilingDb()
{
    const int percent = (mtProject.values.limiterThreshold * 100) / LIMITER_THRESHOLD_MAX;
    return 20.0f * log10f((float)limiterThresholdValues[percent] / (float)LIMITER_THRESHOLD_MAX);
}

void formatRelease(char* out, size_t len, int idx)
{
    const float s = busCompReleaseS(idx);
    if (s < 0.0f)
        snprintf(out, len, "Auto");
    else
        snprintf(out, len, "%.1f s", s);
}

void formatAttack(char* out, size_t len, int idx)
{
    const float ms = busCompAttackMs(idx);
    snprintf(out, len, ms < 1.0f ? "%.1f ms" : "%.0f ms", ms);
}

void formatHpf(char* out, size_t len, int idx)
{
    const float hz = busCompHpfHz(idx);
    if (hz <= 0.0f)
        snprintf(out, len, "Off");
    else
        snprintf(out, len, "%.0f Hz", hz);
}

uint8_t buttonOfSlot(uint8_t slot)
{
    switch (slot)
    {
        case kBusCompSlotKey: return 5;
        case kBusCompSlotMix:
        case kBusCompSlotCeiling: return 6;
        default: return slot;
    }
}
} // namespace

strMasterBusCompView& masterBusCompViewStorage()
{
    return s_busCompView;
}

//==============================================================================================

void cMasterParams::switchToBusCompScreen()
{
    busCompOpen = true;
    switchToEqualizerScreen(); // shows the Bus Comp page because busCompOpen is set
}

void cMasterParams::compShow()
{
    // The Bus Comp page shares the EQ page's display slot (created by eqShowScreen).
    masterBusCompControl = masterEqControl;
    if (masterBusCompControl < 0)
        return;
    eqDriveView = false;
    eqCompView = true;
    busCompOpen = true;
    if (masterDriveControl >= 0)
    {
        display.setControlHide(masterDriveControl);
        display.refreshControl(masterDriveControl);
    }
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
    display.setControlValue(masterBusCompControl, kMasterPageBusComp);
    display.setControlData(masterBusCompControl, &busCompView);
    display.setControlShow(masterBusCompControl);
    compRefresh();
}

void cMasterParams::compHide()
{
    eqCompView = false;
    if (masterBusCompControl < 0)
        return;
    display.setControlHide(masterBusCompControl);
    display.refreshControl(masterBusCompControl);
}

void cMasterParams::compUpdateLive()
{
    strMasterBusCompView& v = busCompView;
    BusCompEngine& comp = engine.getBusComp();
    const float gr = comp.takeGrDb();
    const float in = comp.takeInPeak();
    // Needle ballistics: quick to rise, slower to fall, like a moving coil.
    compNeedle += (gr - compNeedle) * (gr > compNeedle ? 0.6f : 0.3f);
    if (compNeedle < 0.05f)
        compNeedle = 0.0f;
    v.needleDb = compNeedle;
    v.inDb = in > 1e-6f ? 20.0f * log10f(in) : -120.0f;
    snprintf(v.grText, sizeof(v.grText), compNeedle < 0.05f ? "0.0" : "-%.1f", compNeedle);
}

void cMasterParams::compRefreshLive()
{
    compUpdateLive();
    // Skip the redraw when neither meter would visibly change.
    const strMasterBusCompView& v = busCompView;
    const int8_t leds = v.inDb < -48.0f ? -1 : (int8_t)fminf(32.0f, (v.inDb + 48.0f) / 1.5f);
    if (fabsf(compNeedle - compDrawnNeedle) < 0.1f && leds == compDrawnLeds)
        return;
    compDrawnNeedle = compNeedle;
    compDrawnLeds = leds;
    display.refreshControl(masterBusCompControl);
    display.synchronizeRefresh();
}

void cMasterParams::compRefresh()
{
    strMasterBusCompView& v = busCompView;
    const BusCompSettings& c = masterEqSettings.busComp;
    const uint8_t key = mtProject.values.limiterSidechain;

    v.enabled = c.enabled ? 1 : 0;
    v.selected = compParam;
    v.thresh = (c.thresholdDb - kBusCompThresholdMin) / (kBusCompThresholdMax - kBusCompThresholdMin);
    v.makeup = c.makeupDb / kBusCompMakeupMax;
    v.mix = c.mix;
    v.ceiling = (float)mtProject.values.limiterThreshold / (float)LIMITER_THRESHOLD_MAX;
    v.ratio = c.ratio;
    v.attack = c.attack;
    v.release = c.release;
    v.hpf = c.hpf;
    for (int i = 0; i < kBusCompRatios; i++)
        snprintf(v.ratioName[i], sizeof(v.ratioName[i]), "%.0f : 1", busCompRatio(i));
    for (int i = 0; i < kBusCompAttacks; i++)
        formatAttack(v.attackName[i], sizeof(v.attackName[i]), i);
    for (int i = 0; i < kBusCompReleases; i++)
        formatRelease(v.releaseName[i], sizeof(v.releaseName[i]), i);
    for (int i = 0; i < kBusCompHpfs; i++)
        formatHpf(v.hpfName[i], sizeof(v.hpfName[i]), i);
    const int keyCount = (int)(sizeof(limiterSidechainListTxt) / sizeof(limiterSidechainListTxt[0]));
    v.keyCount = (uint8_t)(keyCount < kMasterBusCompKeys ? keyCount : kMasterBusCompKeys);
    v.key = key < v.keyCount ? key : 0;
    for (int i = 0; i < v.keyCount; i++)
        snprintf(v.keyName[i], sizeof(v.keyName[i]), "%s", limiterSidechainListTxt[i]);

    snprintf(v.knobValue[0], sizeof(v.knobValue[0]), "%+.1f dB", c.thresholdDb);
    snprintf(v.knobValue[1], sizeof(v.knobValue[1]), "%.0f : 1", busCompRatio(c.ratio));
    formatAttack(v.knobValue[2], sizeof(v.knobValue[2]), c.attack);
    formatRelease(v.knobValue[3], sizeof(v.knobValue[3]), c.release);
    snprintf(v.knobValue[4], sizeof(v.knobValue[4]), "%+.1f dB", c.makeupDb);
    if (compParam == kBusCompSlotKey)
        snprintf(v.knobValue[5], sizeof(v.knobValue[5]), "%s", limiterSidechainListTxt[key]);
    else
        formatHpf(v.knobValue[5], sizeof(v.knobValue[5]), c.hpf);
    if (compParam == kBusCompSlotCeiling)
        snprintf(v.knobValue[6], sizeof(v.knobValue[6]), "%.1f dB", ceilingDb());
    else
        snprintf(v.knobValue[6], sizeof(v.knobValue[6]), "%.0f %%", c.mix * 100.0f);

    snprintf(s_busCompTitle, sizeof(s_busCompTitle), "Master Bus Comp  %s   Key %s   Ceiling %.1f",
             c.enabled ? "IN" : "OUT", key != 0 ? limiterSidechainListTxt[key] : "off", ceilingDb());
    titleBar->setTitle(s_busCompTitle);

    compUpdateLive();
    display.refreshControl(masterBusCompControl);
    compRefreshLabels();
    display.synchronizeRefresh();
}

void cMasterParams::compRefreshLabels()
{
    static const char* const kNames[8] = { "Thresh", "Ratio", "Attack", "Release",
                                           "Makeup", "SC HPF", "Mix",    "Back" };
    for (uint8_t i = 0; i < 8; i++)
    {
        const char* name = kNames[i];
        if (i == 5 && compParam == kBusCompSlotKey)
            name = "Key";
        if (i == 6 && compParam == kBusCompSlotCeiling)
            name = "Ceiling";
        snprintf(eqLabelText[i], sizeof(eqLabelText[i]), "%s", name);
        if (i < 7)
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s", busCompView.knobValue[i]);
        else
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), " ");
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    display.setControlValue(frameControl, buttonOfSlot(compParam));
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
}

void cMasterParams::compSelectParam(uint8_t n)
{
    if (n < 5)
        compParam = n;
    else if (n == 5)
        compParam = compParam == kBusCompSlotHpf ? kBusCompSlotKey : kBusCompSlotHpf;
    else if (n == 6)
        compParam = compParam == kBusCompSlotMix ? kBusCompSlotCeiling : kBusCompSlotMix;
    else
        return;
    compRefresh();
}

void cMasterParams::compStepParam(int dir)
{
    const int n = (int)compParam + (dir > 0 ? 1 : -1);
    if (n < 0 || n >= kBusCompSlotCount)
        return;
    compParam = (uint8_t)n;
    compRefresh();
}

void cMasterParams::compChangeValue(int16_t value)
{
    if (value == 0)
        return;
    BusCompSettings& c = masterEqSettings.busComp;
    switch (compParam)
    {
        case kBusCompSlotThreshold:
            c.thresholdDb = clampTo(roundf((c.thresholdDb + 0.5f * value) * 2.0f) / 2.0f,
                                    kBusCompThresholdMin, kBusCompThresholdMax);
            break;
        case kBusCompSlotRatio: c.ratio = (uint8_t)stepList(c.ratio, value, kBusCompRatios); break;
        case kBusCompSlotAttack: c.attack = (uint8_t)stepList(c.attack, value, kBusCompAttacks); break;
        case kBusCompSlotRelease: c.release = (uint8_t)stepList(c.release, value, kBusCompReleases); break;
        case kBusCompSlotMakeup:
            c.makeupDb = clampTo(roundf((c.makeupDb + 0.5f * value) * 2.0f) / 2.0f, 0.0f, kBusCompMakeupMax);
            break;
        case kBusCompSlotHpf: c.hpf = (uint8_t)stepList(c.hpf, value, kBusCompHpfs); break;
        case kBusCompSlotMix: c.mix = clampTo(roundf(c.mix * 100.0f + value) / 100.0f, 0.0f, 1.0f); break;
        case kBusCompSlotKey:
        {
            const int k = stepList(mtProject.values.limiterSidechain, value, LIMITER_SIDECHAIN_MAX + 1);
            mtProject.values.limiterSidechain = (uint8_t)k;
            engine.setLimiterSidechain(mtProject.values.limiterSidechain);
            newFileManager.setProjectStructChanged();
            break;
        }
        case kBusCompSlotCeiling:
        {
            // One step = 1 % of the limiter's threshold range, as on its own page.
            int t = (int)mtProject.values.limiterThreshold + value * (LIMITER_THRESHOLD_MAX / 100);
            t = t < LIMITER_THRESHOLD_MIN ? LIMITER_THRESHOLD_MIN : (t > LIMITER_THRESHOLD_MAX ? LIMITER_THRESHOLD_MAX : t);
            mtProject.values.limiterThreshold = (uint16_t)t;
            engine.setLimiterThreshold(mtProject.values.limiterThreshold);
            newFileManager.setProjectStructChanged();
            break;
        }
        default: return;
    }
    masterEqApplyBusComp();
    compRefresh();
}

void cMasterParams::compResetValue()
{
    BusCompSettings& c = masterEqSettings.busComp;
    const BusCompSettings d;
    switch (compParam)
    {
        case kBusCompSlotThreshold: c.thresholdDb = d.thresholdDb; break;
        case kBusCompSlotRatio: c.ratio = d.ratio; break;
        case kBusCompSlotAttack: c.attack = d.attack; break;
        case kBusCompSlotRelease: c.release = d.release; break;
        case kBusCompSlotMakeup: c.makeupDb = d.makeupDb; break;
        case kBusCompSlotHpf: c.hpf = d.hpf; break;
        case kBusCompSlotMix: c.mix = d.mix; break;
        case kBusCompSlotKey:
            mtProject.values.limiterSidechain = LIMITER_SIDECHAIN_DEFAULT;
            engine.setLimiterSidechain(mtProject.values.limiterSidechain);
            newFileManager.setProjectStructChanged();
            break;
        case kBusCompSlotCeiling:
            mtProject.values.limiterThreshold = LIMITER_THRESHOLD_DEFAULT;
            engine.setLimiterThreshold(mtProject.values.limiterThreshold);
            newFileManager.setProjectStructChanged();
            break;
        default: return;
    }
    masterEqApplyBusComp();
    compRefresh();
}

void cMasterParams::compToggle()
{
    masterEqSettings.busComp.enabled = !masterEqSettings.busComp.enabled;
    masterEqApplyBusComp();
    compRefresh();
}
