// Alpaca master Bus Comp, opened with the Limiter button on the Master screen. A stereo-linked
// VCA-style bus compressor after the master EQ and Drive, with an optional console-style Color
// stage; Tracker CE's limiter stays behind it as the safety ceiling.
//
// Two pages, as Tracker CE's own screens. Page 1: 1 Threshold, 2 Ratio, 3 Attack, 4 Release,
// 5 Make-up, 6 Color. Page 2: 1 Mix, 2 S/C HPF, 3 Key, 4 Ceiling, 5 Limiter (opens Tracker CE's
// limiter page), 6 Color quality. Button 7 = More, 8 = Back to the Master screen. Shift + 7 =
// Bus Comp in/out. Up/Down and the +/- buttons change the selected value, Delete resets it.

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
__NOINIT(EXTERNAL_RAM) strMasterBusCompView s_busCompView; // cleared by busCompClearRam()
__NOINIT(EXTERNAL_RAM) char s_busCompTitle[64];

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

} // namespace

void busCompClearRam()
{
    memset(&s_busCompView, 0, sizeof(s_busCompView));
    memset(s_busCompTitle, 0, sizeof(s_busCompTitle));
}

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
    eqSpectrumTap(false);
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
    masterMoreLabel(true);
    compRefresh();
}

void cMasterParams::compHide()
{
    if (eqCompView)
        masterMoreLabel(false);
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
    const bool page2 = compParam >= kBusCompSlotMix;

    v.enabled = c.enabled ? 1 : 0;
    v.page = page2 ? 1 : 0;
    v.selected = compParam;
    v.thresh = (c.thresholdDb - kBusCompThresholdMin) / (kBusCompThresholdMax - kBusCompThresholdMin);
    v.makeup = c.makeupDb / kBusCompMakeupMax;
    v.mix = c.mix;
    v.color = c.color;
    v.colorHq = c.colorHq ? 1 : 0;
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

    if (!page2)
    {
        snprintf(v.knobValue[0], sizeof(v.knobValue[0]), "%+.1f dB", c.thresholdDb);
        snprintf(v.knobValue[1], sizeof(v.knobValue[1]), "%.0f : 1", busCompRatio(c.ratio));
        formatAttack(v.knobValue[2], sizeof(v.knobValue[2]), c.attack);
        formatRelease(v.knobValue[3], sizeof(v.knobValue[3]), c.release);
        snprintf(v.knobValue[4], sizeof(v.knobValue[4]), "%+.1f dB", c.makeupDb);
        snprintf(v.knobValue[5], sizeof(v.knobValue[5]), "%.0f %%", c.color * 100.0f);
    }
    else
    {
        snprintf(v.knobValue[0], sizeof(v.knobValue[0]), "%.0f %%", c.mix * 100.0f);
        formatHpf(v.knobValue[1], sizeof(v.knobValue[1]), c.hpf);
        snprintf(v.knobValue[2], sizeof(v.knobValue[2]), "%s", limiterSidechainListTxt[key]);
        snprintf(v.knobValue[3], sizeof(v.knobValue[3]), "%.1f dB", ceilingDb());
        snprintf(v.knobValue[4], sizeof(v.knobValue[4]), "open");
        snprintf(v.knobValue[5], sizeof(v.knobValue[5]), "%s", c.colorHq ? "2x" : "1x eco");
    }

    snprintf(s_busCompTitle, sizeof(s_busCompTitle), "Master Bus Comp %d/2  %s", page2 ? 2 : 1,
             c.enabled ? "IN" : "OUT (Shift+Threshold)");
    titleBar->setTitle(s_busCompTitle);

    compUpdateLive();
    display.refreshControl(masterBusCompControl);
    compRefreshLabels();
    display.synchronizeRefresh();
}

void cMasterParams::compRefreshLabels()
{
    static const char* const kNames[2][6] = {
        { "Thresh", "Ratio", "Attack", "Release", "Makeup", "Color" },
        { "Mix", "S/C HPF", "Key", "Ceiling", "Limiter", "Quality" } };
    const int page = compParam >= kBusCompSlotMix ? 1 : 0;
    for (uint8_t i = 0; i < 8; i++)
    {
        const char* name = i < 6 ? kNames[page][i] : (i == 6 ? "More" : "Back");
        snprintf(eqLabelText[i], sizeof(eqLabelText[i]), "%s", name);
        snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s", i < 6 ? busCompView.knobValue[i] : "");
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    masterMoreData.dotIndicator.current = page;
    display.setControlValue(frameControl, compParam % 6);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
}

void cMasterParams::compSelectParam(uint8_t n)
{
    const bool page2 = compParam >= kBusCompSlotMix;
    if (n == 6)
        compParam = page2 ? kBusCompSlotThreshold : kBusCompSlotMix; // More
    else if (n == 4 && page2)
    {
        busCompOpen = false;
        switchToLimiterScreen(); // Tracker CE's own limiter page
        return;
    }
    else if (n < 6)
        compParam = (uint8_t)(n + (page2 ? 6 : 0));
    else
        return;
    compRefresh();
}

void cMasterParams::compStepParam(int dir)
{
    (void)dir; // every value has its own button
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
        case kBusCompSlotColor: c.color = clampTo(roundf(c.color * 100.0f + value) / 100.0f, 0.0f, 1.0f); break;
        case kBusCompSlotHpf: c.hpf = (uint8_t)stepList(c.hpf, value, kBusCompHpfs); break;
        case kBusCompSlotMix: c.mix = clampTo(roundf(c.mix * 100.0f + value) / 100.0f, 0.0f, 1.0f); break;
        case kBusCompSlotQuality: c.colorHq = stepList(c.colorHq ? 1 : 0, value, 2) == 1; break;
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
        case kBusCompSlotColor: c.color = d.color; break;
        case kBusCompSlotHpf: c.hpf = d.hpf; break;
        case kBusCompSlotMix: c.mix = d.mix; break;
        case kBusCompSlotQuality: c.colorHq = d.colorHq; break;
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
