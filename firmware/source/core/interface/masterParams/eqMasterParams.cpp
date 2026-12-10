// Alpaca master EQ screen, part of the Master module. Opened with the EQ button on the Master
// screen; replaces Tracker CE's 5-band graphic EQ screen.
//
// Buttons 1-6 select a band (press again: on/off, Shift + press: reset the band; BAND field: on/off), button 7
// bypasses the EQ, button 8 goes back. Left/Right choose the value, Up/Down and the +/- buttons
// change it (inner pair fine, outer pair coarse), Delete resets the value.

#include "masterEqState.h"
#include "masterEqStore.h"
#include "masterSpectrum.h"
#include "mtAudioEngine.h"
#include <masterParams/masterParams.h>

#include <cr_section_macros.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace masterEq;

namespace
{
// Screen data for the EQ and Drive pages, in SDRAM so DTCM and OCRAM stay for audio. SDRAM is not
// up yet when the startup code clears .bss, so these are noinit and masterPagesClearRam() clears
// them when the Master module first starts.
__NOINIT(EXTERNAL_RAM) strMasterEqView s_eqView;
__NOINIT(EXTERNAL_RAM) strMasterDriveView s_driveView;
__NOINIT(EXTERNAL_RAM) char s_labels[2][8][16];
// Analyzer: the FFT buffer and the smoothed line (dB per point).
__NOINIT(EXTERNAL_RAM) float s_specBuf[kSpectrumFft];
__NOINIT(EXTERNAL_RAM) float s_specDb[kMasterEqSpecPoints];
} // namespace

void busCompClearRam();
void stereoClearRam();

void masterPagesClearRam()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    memset(&s_eqView, 0, sizeof(s_eqView));
    memset(&s_driveView, 0, sizeof(s_driveView));
    memset(s_labels, 0, sizeof(s_labels));
    memset(s_specBuf, 0, sizeof(s_specBuf));
    memset(s_specDb, 0, sizeof(s_specDb));
    busCompClearRam();
    stereoClearRam();
}

strMasterEqView& masterEqViewStorage()
{
    return s_eqView;
}

strMasterDriveView& masterDriveViewStorage()
{
    return s_driveView;
}

char (&masterEqLabelStorage(int which))[8][16]
{
    return s_labels[which ? 1 : 0];
}

namespace
{
// In the order Left/Right walks them (and they show, row 1 then row 2).
enum EqParam : uint8_t
{
    kParamBand, // on/off
    kParamShape,
    kParamFreq,
    kParamGain,
    kParamQ,
    kParamSlope,
    kParamChannel,
    kParamOut,
    kParamSpectrum, // analyzer Off / Pre / Post: now on Shift + Bypass, not a field
    kParamDyn,
    kParamThreshold,
    kParamRange,
    kParamAttack,
    kParamRelease,
    kParamCount
};
const char* const kSpectrumName[3] = { "Off", "Pre", "Post" };

// "Master EQ", with the bypass and the analyzer state.
const char* eqTitleText()
{
    static char title[48];
    const uint8_t m = masterEqSettings.spectrum < 3 ? masterEqSettings.spectrum : 0;
    snprintf(title, sizeof(title), "Master EQ%s%s%s", masterEqSettings.bypass ? "  (BYPASSED)" : "",
             m ? "  Spectrum " : "", m ? kSpectrumName[m] : "");
    return title;
}

const char* const kShapeName[(int)Shape::kCount] = { "BELL", "LO SHELF", "HI SHELF",
                                                     "LO CUT", "HI CUT", "NOTCH" };
const char* const kShapeShort[(int)Shape::kCount] = { "Bell", "Lo Shelf", "Hi Shelf",
                                                      "Lo Cut", "Hi Cut", "Notch" };
const char* const kSlopeName[(int)Slope::kCount] = { "12dB", "24dB", "48dB" };
const char* const kChannelName[(int)Channel::kCount] = { "L+R", "LEFT", "RIGHT", "MID", "SIDE" };
const char* const kChannelBadge[(int)Channel::kCount] = { "", " L", " R", " M", " S" };

// Frame around the selected button label only, so it doesn't cross the graph.
const uint16_t kEqFramePlaces[8][4] = {
    { 0 + 1, 424, 800 / 8 - 3, 55 },           { (800 / 8) * 1 + 1, 424, 800 / 8 - 3, 55 },
    { (800 / 8) * 2 + 1, 424, 800 / 8 - 3, 55 }, { (800 / 8) * 3 + 1, 424, 800 / 8 - 3, 55 },
    { (800 / 8) * 4 + 1, 424, 800 / 8 - 3, 55 }, { (800 / 8) * 5 + 1, 424, 800 / 8 - 3, 55 },
    { (800 / 8) * 6 + 1, 424, 800 / 8 - 3, 55 }, { (800 / 8) * 7 + 1, 424, 800 / 8 - 3, 55 },
};

bool isCutShape(Shape s)
{
    return s == Shape::kLowCut || s == Shape::kHighCut;
}

bool hasGain(Shape s)
{
    return s == Shape::kBell || s == Shape::kLowShelf || s == Shape::kHighShelf;
}

bool paramApplies(uint8_t param, const BandSettings& b)
{
    switch (param)
    {
        case kParamGain: return hasGain(b.shape);
        case kParamSlope: return isCutShape(b.shape);
        case kParamSpectrum: return false; // Shift + Bypass
        case kParamDyn: return canBeDynamic(b.shape);
        case kParamThreshold:
        case kParamRange:
        case kParamAttack:
        case kParamRelease: return canBeDynamic(b.shape) && b.dynamic;
        default: return param < kParamCount;
    }
}

void formatFreq(char* out, size_t len, float f)
{
    if (f < 1000.0f)
        snprintf(out, len, "%.0f Hz", f);
    else if (f < 10000.0f)
        snprintf(out, len, "%.2f k", f / 1000.0f);
    else
        snprintf(out, len, "%.1f k", f / 1000.0f);
}

void formatFreqShort(char* out, size_t len, float f)
{
    if (f < 1000.0f)
        snprintf(out, len, "%.0f", f);
    else if (f < 10000.0f)
        snprintf(out, len, "%.1fk", f / 1000.0f);
    else
        snprintf(out, len, "%.0fk", f / 1000.0f);
}

void formatDb(char* out, size_t len, float db)
{
    if (fabsf(db) < 0.05f)
        db = 0.0f;
    snprintf(out, len, "%+.1f dB", db);
}

float clampRange(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void formatMs(char* out, size_t len, float ms)
{
    if (ms < 10.0f)
        snprintf(out, len, "%.1f ms", ms);
    else
        snprintf(out, len, "%.0f ms", ms);
}

template<typename E> E cycle(E v, int dir, int count)
{
    int i = ((int)v + (dir > 0 ? 1 : -1) + count) % count;
    return (E)i;
}
} // namespace

//==============================================================================================

void cMasterParams::eqShowScreen()
{
    if (masterEqControl < 0) // normally created in initDisplayControls
    {
        strControlProperties prop;
        prop.colors = nullptr;
        prop.text = nullptr;
        prop.data = &masterEqView;
        prop.style = 0;
        prop.value = 0;
        prop.x = 0;
        prop.y = 30;
        prop.w = 800;
        prop.h = 394;
        // One display slot for the EQ, Drive and Bus Comp pages (the control table is nearly full).
        masterEqControl = display.createControl<cMasterPagesControl>(&prop);
        masterDriveControl = masterEqControl;
        masterBusCompControl = masterEqControl;
    }

    display.setControlHide(delayPingpongEnableList);
    display.setControlHide(delaySyncEnableList);
    display.setControlHide(delaySyncRateList);
    display.setControlHide(limiterSidechainList);
    display.setControlHide(saturationList);
    display.refreshControl(delayPingpongEnableList);
    display.refreshControl(delaySyncEnableList);
    display.refreshControl(delaySyncRateList);
    display.refreshControl(limiterSidechainList);
    display.refreshControl(saturationList);

    titleBar->show();
    titleBar->setTitle(eqTitleText());

    resizeToDefaultMaster();
    for (uint8_t i = 0; i < 8; i++)
    {
        display.setControlHide(barControl[i]);
        display.refreshControl(barControl[i]);
        display.setControlHide(trackNameLabel[i]);
        display.refreshControl(trackNameLabel[i]);
        display.setControlHide(trackVolumeBar[i]);
        display.refreshControl(trackVolumeBar[i]);

        display.setControlValue(label[i], 1);
        display.setControlStyle2(label[i],
                                 controlStyleCenterX | controlStyleCenterY | controlStyleFont2);
        display.setControlShow(label[i]);
    }
#ifdef FEATURE_SYNTH
    // The Global Mixer's synth level meters (bars 9-12) sit over the right half of the screen.
    for (uint8_t i = 8; i < 8 + kSynthParts; i++)
    {
        display.setControlHide(barControl[i]);
        display.refreshControl(barControl[i]);
    }
#endif
    for (uint8_t i = 0; i < 3; i++)
    {
        display.setControlHide(blankSpaceCover[i]);
        display.refreshControl(blankSpaceCover[i]);
    }
    display.setControlValue(bgLabel, 255);
    display.refreshControl(bgLabel);

    frameData.placesCount = 8;
    frameData.startPlace = eqBand;
    for (uint8_t i = 0; i < 8; i++)
        frameData.places[i] = &kEqFramePlaces[i][0];

    if (eqDriveView)
        masterMoreLabel(false);
    eqDriveView = false;
    stereoHide();
    rvHide();
    if (masterDriveControl >= 0)
        display.setControlHide(masterDriveControl);
    compHide();
    display.setControlValue(masterEqControl, kMasterPageEq);
    display.setControlData(masterEqControl, &masterEqView);
    display.setControlShow(masterEqControl);

    eqSpectrumTap(true);
    eqRefresh();
    lightUpPadBoard();
}

void cMasterParams::eqHideScreen()
{
    eqSpectrumTap(false);
    stereoHide();
    rvHide();
    compHide();
    if (eqDriveView)
        masterMoreLabel(false);
    eqDriveView = false;
    if (masterDriveControl >= 0)
    {
        display.setControlHide(masterDriveControl);
        display.refreshControl(masterDriveControl);
    }
    if (masterEqControl < 0)
        return;
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
}

void cMasterParams::eqRefreshLabels()
{
    for (uint8_t i = 0; i < kBands; i++)
    {
        const BandSettings& b = masterEqSettings.band[i];
        char freq[12];
        formatFreqShort(freq, sizeof(freq), b.freq);
        if (!b.enabled)
            snprintf(eqLabelText[i], sizeof(eqLabelText[i]), "%d off", i + 1);
        else
            snprintf(eqLabelText[i],
                     sizeof(eqLabelText[i]),
                     "%d %s%s",
                     i + 1,
                     kShapeShort[(int)b.shape],
                     kChannelBadge[(int)b.channel]);
        if (hasGain(b.shape) && b.dynamic)
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s %+.1f D", freq, b.gainDb);
        else if (hasGain(b.shape))
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s %+.1f", freq, b.gainDb);
        else if (isCutShape(b.shape))
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s %s", freq, kSlopeName[(int)b.slope]);
        else
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s", freq);
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }

    snprintf(eqLabelText[6], sizeof(eqLabelText[6]), "Bypass");
    snprintf(eqLabelText2[6], sizeof(eqLabelText2[6]), "%s", masterEqSettings.bypass ? "On" : "Off");
    display.setControlText(label[6], eqLabelText[6]);
    display.setControlText2(label[6], eqLabelText2[6]);
    display.refreshControl(label[6]);

    display.setControlText(label[7], "Back");
    display.setControlText2(label[7], " ");
    display.refreshControl(label[7]);

    display.setControlValue(frameControl, eqBand);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
}

namespace
{
void fillSpecY(strMasterEqView& v)
{
    for (int i = 0; i < kMasterEqSpecPoints; i++)
    {
        // -60..0 dB over the lower 180 pixels of the graph.
        int y = kMasterEqGraphY1 - (int)((s_specDb[i] + 60.0f) * 3.0f);
        v.specY[i] = (int16_t)(y < kMasterEqGraphY0 ? kMasterEqGraphY0 : (y > kMasterEqGraphY1 ? kMasterEqGraphY1 : y));
    }
}
} // namespace

// Analyzer frames: the EQ curves, dots and fields are unchanged, so only the line is redone.
void cMasterParams::eqRefreshSpectrum()
{
    fillSpecY(masterEqView);
    display.refreshControl(masterEqControl);
    display.synchronizeRefresh();
}

// True when a dynamic band's gain moved enough since the last full redraw to show on the curve.
bool cMasterParams::eqDynamicMoved()
{
    Processor& proc = engine.getMasterEq();
    for (int b = 0; b < kBands; b++)
    {
        const BandSettings& s = masterEqSettings.band[b];
        if (!(s.enabled && s.dynamic && canBeDynamic(s.shape)))
            continue;
        if (fabsf(proc.getDynamicOffsetDb(b) - eqDrawnDyn[b]) > 0.25f)
            return true;
    }
    return false;
}

void cMasterParams::eqRefresh()
{
    strMasterEqView& v = masterEqView;
    const float fs = AUDIO_SAMPLE_RATE_EXACT;

    // Coefficients for every enabled band, then the curves point by point.
    Biquad coef[kBands][kMaxSections];
    int sections[kBands];
    Processor& proc = engine.getMasterEq();
    for (int b = 0; b < kBands; b++)
    {
        BandSettings live = masterEqSettings.band[b];
        if (live.dynamic && canBeDynamic(live.shape))
            live.gainDb += proc.getDynamicOffsetDb(b);
        sections[b] = designBand(live, fs, coef[b]);
        eqDrawnDyn[b] = proc.getDynamicOffsetDb(b);
    }

    const int sel = eqBand;
    v.selected = sel;
    v.bypass = masterEqSettings.bypass;
    v.specOn = masterEqSettings.spectrum != 0 ? 1 : 0;
    fillSpecY(v);
    v.bandVisible = masterEqSettings.band[sel].enabled ? 1 : 0;
    for (int i = 0; i < kMasterEqCurvePoints; i++)
    {
        const int x = kMasterEqGraphX0 + ((kMasterEqGraphX1 - kMasterEqGraphX0) * i) / (kMasterEqCurvePoints - 1);
        const float f = masterEqXToFreq(x);
        float total = masterEqSettings.outputDb;
        float own = 0.0f;
        for (int b = 0; b < kBands; b++)
        {
            if (sections[b] == 0)
                continue;
            const float db = sectionsResponseDb(coef[b], sections[b], fs, f);
            total += db;
            if (b == sel)
                own = db;
        }
        v.total[i] = (int16_t)masterEqDbToY16(total);
        v.band[i] = (int16_t)masterEqDbToY16(own);
    }

    for (int b = 0; b < kBands; b++)
    {
        const BandSettings& s = masterEqSettings.band[b];
        float dotDb = 0.0f;
        if (s.shape == Shape::kBell)
            dotDb = s.gainDb;
        else if (s.shape == Shape::kLowShelf || s.shape == Shape::kHighShelf)
            dotDb = s.gainDb * 0.5f;
        v.dot[b].x = (int16_t)masterEqFreqToX(s.freq);
        v.dot[b].y = (int16_t)(masterEqDbToY16(dotDb) / 16);
        v.dot[b].enabled = s.enabled ? 1 : 0;
        v.liveY[b] = -1;
        if (s.enabled && s.dynamic && canBeDynamic(s.shape))
        {
            const float off = proc.getDynamicOffsetDb(b);
            const float scale = s.shape == Shape::kBell ? 1.0f : 0.5f;
            v.liveY[b] = (int16_t)(masterEqDbToY16(dotDb + off * scale) / 16);
        }
    }

    // Readout fields for the selected band.
    const BandSettings& s = masterEqSettings.band[sel];
    if (!paramApplies(eqParam, s))
        eqParam = kParamFreq;
    v.fieldCount = 0;
    v.fieldSelected = 0xff;
    auto add = [&](uint8_t param, const char* label, const char* value) {
        if (v.fieldCount >= kMasterEqFields)
            return;
        if (param == eqParam)
            v.fieldSelected = v.fieldCount;
        snprintf(v.fieldLabel[v.fieldCount], kMasterEqFieldLabelLen, "%s", label);
        snprintf(v.fieldValue[v.fieldCount], kMasterEqFieldValueLen, "%s", value);
        v.fieldCount++;
    };
    char buf[16];
    add(kParamBand, "BAND", s.enabled ? "On" : "Off");
    add(kParamShape, "SHAPE", kShapeName[(int)s.shape]);
    formatFreq(buf, sizeof(buf), s.freq);
    add(kParamFreq, "FREQ", buf);
    if (hasGain(s.shape))
    {
        formatDb(buf, sizeof(buf), s.gainDb);
        add(kParamGain, "GAIN", buf);
    }
    snprintf(buf, sizeof(buf), "%.2f", s.q);
    add(kParamQ, "Q", buf);
    if (isCutShape(s.shape))
        add(kParamSlope, "SLOPE", kSlopeName[(int)s.slope]);
    add(kParamChannel, "CH", kChannelName[(int)s.channel]);
    formatDb(buf, sizeof(buf), masterEqSettings.outputDb);
    add(kParamOut, "OUT", buf);
    v.fieldRow2 = v.fieldCount;
    v.showMeter = 0;
    if (canBeDynamic(s.shape))
    {
        add(kParamDyn, "DYN", s.dynamic ? "ON" : "OFF");
        if (s.dynamic)
        {
            snprintf(buf, sizeof(buf), "%.0f dB", s.thresholdDb);
            add(kParamThreshold, "THRESH", buf);
            formatDb(buf, sizeof(buf), s.rangeDb);
            add(kParamRange, "RANGE", buf);
            formatMs(buf, sizeof(buf), s.attackMs);
            add(kParamAttack, "ATTACK", buf);
            formatMs(buf, sizeof(buf), s.releaseMs);
            add(kParamRelease, "RELEASE", buf);
            v.showMeter = s.enabled ? 1 : 0;
            v.meterDb = proc.getDynamicOffsetDb(sel);
            v.meterRangeDb = s.rangeDb;
        }
    }

    display.refreshControl(masterEqControl);
    if (!eqLiveRefresh)
        eqRefreshLabels();
    display.synchronizeRefresh();
}

//==============================================================================================

void cMasterParams::eqChangeValue(int16_t value)
{
    if (eqReverbView)
    {
        rvChangeValue(value);
        return;
    }
    if (eqStereoView)
    {
        stereoChangeValue(value);
        return;
    }
    if (eqCompView)
    {
        compChangeValue(value);
        return;
    }
    if (eqDriveView)
    {
        driveChangeValue(value);
        return;
    }
    if (value == 0)
        return;
    BandSettings& b = masterEqSettings.band[eqBand];
    const int dir = value > 0 ? 1 : -1;

    switch (eqParam)
    {
        case kParamBand:
            if ((value > 0) == b.enabled)
                return;
            b.enabled = value > 0;
            masterEqApplyBand(eqBand);
            eqRefresh();
            return;
        case kParamSpectrum:
        {
            int m = (int)masterEqSettings.spectrum + dir;
            m = m < 0 ? 0 : (m > 2 ? 2 : m);
            if (m == masterEqSettings.spectrum)
                return;
            masterEqSettings.spectrum = (uint8_t)m;
            masterEqApplySpectrum();
            eqSpectrumTap(true);
            eqRefresh();
            return;
        }
        case kParamShape: b.shape = cycle(b.shape, dir, (int)Shape::kCount); break;
        case kParamFreq: b.freq = clampFreq(b.freq * powf(2.0f, (float)value / 24.0f)); break;
        case kParamGain: b.gainDb = clampGain(roundf((b.gainDb + 0.5f * (float)value) * 2.0f) / 2.0f); break;
        case kParamQ: b.q = clampQ(b.q * powf(2.0f, (float)value / 12.0f)); break;
        case kParamSlope: b.slope = cycle(b.slope, dir, (int)Slope::kCount); break;
        case kParamChannel: b.channel = cycle(b.channel, dir, (int)Channel::kCount); break;
        case kParamDyn: b.dynamic = !b.dynamic; break;
        case kParamThreshold:
            b.thresholdDb = clampRange(roundf(b.thresholdDb + (float)value), kMinThresholdDb, kMaxThresholdDb);
            break;
        case kParamRange:
            b.rangeDb = clampRange(roundf((b.rangeDb + 0.5f * (float)value) * 2.0f) / 2.0f, kMinRangeDb, kMaxRangeDb);
            break;
        case kParamAttack:
            b.attackMs = clampRange(b.attackMs * powf(2.0f, (float)value / 6.0f), kMinAttackMs, kMaxAttackMs);
            break;
        case kParamRelease:
            b.releaseMs = clampRange(b.releaseMs * powf(2.0f, (float)value / 6.0f), kMinReleaseMs, kMaxReleaseMs);
            break;
        case kParamOut:
        {
            float o = masterEqSettings.outputDb + 0.5f * (float)value;
            o = o > kMaxOutputDb ? kMaxOutputDb : (o < kMinOutputDb ? kMinOutputDb : o);
            masterEqSettings.outputDb = o;
            engine.getMasterEq().setOutputGain(o);
            masterEqMarkChanged();
            eqRefresh();
            return;
        }
        default: return;
    }
    // Editing a band switches it on.
    b.enabled = true;
    masterEqApplyBand(eqBand);
    eqRefresh();
}

void cMasterParams::eqArrowValue(int dir)
{
    eqChangeValue((int16_t)dir);
}

// Left/Right: the values of the selected band. On the Drive and Bus Comp pages every value has
// its own button, so the arrows do not walk between them.
void cMasterParams::eqStepParam(int dir)
{
    if (eqCompView || eqDriveView || eqStereoView || eqReverbView)
        return;
    const BandSettings& b = masterEqSettings.band[eqBand];
    int p = eqParam;
    for (int tries = 0; tries < kParamCount; tries++)
    {
        p += dir > 0 ? 1 : -1;
        if (p < 0 || p >= kParamCount)
            return; // stop at the ends
        if (paramApplies((uint8_t)p, b))
        {
            eqParam = (uint8_t)p;
            break;
        }
    }
    eqRefresh();
}

void cMasterParams::eqStepBand(int dir)
{
    if (eqStereoView || eqReverbView)
        return;
    if (eqCompView)
    {
        compStepParam(dir);
        return;
    }
    if (eqDriveView)
    {
        driveStepParam(dir);
        return;
    }
    int n = (int)eqBand + (dir > 0 ? 1 : -1);
    if (n < 0 || n >= kBands)
        return;
    eqBand = (uint8_t)n;
    eqRefresh();
}

void cMasterParams::eqBandButton(uint8_t n)
{
    if (eqReverbView)
    {
        rvSelectParam(n);
        return;
    }
    if (eqStereoView)
    {
        stereoSelectParam(n);
        return;
    }
    if (eqCompView)
    {
        // VT: Shift + Threshold (page 1) puts the Bus Comp in or out.
        if (n == 0 && compParam < kBusCompSlotMix && buttons->isButtonPressed(interfaceButtonShift))
            compToggle();
        else
            compSelectParam(n);
        return;
    }
    if (eqDriveView)
    {
        driveSelectParam(n);
        return;
    }
    if (n >= kBands)
        return;
    if (buttons->isButtonPressed(interfaceButtonShift))
    {
        masterEqSettings.band[n] = masterEqDefaultBand(n);
        masterEqApplyBand(n);
        eqBand = n;
    }
    else if (eqBand != n)
    {
        eqBand = n;
    }
    else
    {
        masterEqSettings.band[n].enabled = !masterEqSettings.band[n].enabled;
        masterEqApplyBand(n);
    }
    eqRefresh();
}

void cMasterParams::eqResetValue()
{
    if (eqReverbView)
    {
        rvResetValue();
        return;
    }
    if (eqStereoView)
    {
        stereoResetValue();
        return;
    }
    if (eqCompView)
    {
        compResetValue();
        return;
    }
    if (eqDriveView)
    {
        driveResetValue();
        return;
    }
    BandSettings& b = masterEqSettings.band[eqBand];
    const BandSettings d = masterEqDefaultBand(eqBand);
    switch (eqParam)
    {
        case kParamBand: b.enabled = false; break;
        case kParamSpectrum:
            masterEqSettings.spectrum = 0;
            masterEqApplySpectrum();
            eqSpectrumTap(true);
            eqRefresh();
            return;
        case kParamShape: b.shape = d.shape; break;
        case kParamFreq: b.freq = d.freq; break;
        case kParamGain: b.gainDb = 0.0f; break;
        case kParamQ: b.q = d.q; break;
        case kParamSlope: b.slope = d.slope; break;
        case kParamChannel: b.channel = d.channel; break;
        case kParamDyn: b.dynamic = false; break;
        case kParamThreshold: b.thresholdDb = d.thresholdDb; break;
        case kParamRange: b.rangeDb = d.rangeDb; break;
        case kParamAttack: b.attackMs = d.attackMs; break;
        case kParamRelease: b.releaseMs = d.releaseMs; break;
        case kParamOut:
            masterEqSettings.outputDb = 0.0f;
            engine.getMasterEq().setOutputGain(0.0f);
            masterEqMarkChanged();
            eqRefresh();
            return;
        default: return;
    }
    masterEqApplyBand(eqBand);
    eqRefresh();
}

void cMasterParams::eqToggleBypass()
{
    masterEqSettings.bypass = !masterEqSettings.bypass;
    engine.getMasterEq().setBypass(masterEqSettings.bypass);
    masterEqMarkChanged();
    titleBar->setTitle(eqTitleText());
    eqRefresh();
}

void cMasterParams::eqButton7()
{
    if (eqReverbView)
    {
        rvMore();
        return;
    }
    if (eqStereoView)
        return;
    if (eqCompView)
    {
        compSelectParam(6); // More (In/Out is Shift + Threshold)
    }
    else if (eqDriveView)
        driveSelectParam(6);
    else if (buttons->isButtonPressed(interfaceButtonShift))
        eqCycleSpectrum(); // VT: the analyzer switch lives on Shift + Bypass
    else
        eqToggleBypass(); // the Drive page is reached from the Master screen's button 6
}

// Analyzer: Off -> Post -> Pre -> Off.
void cMasterParams::eqCycleSpectrum()
{
    static const uint8_t next[3] = { 2, 0, 1 };
    masterEqSettings.spectrum = next[masterEqSettings.spectrum < 3 ? masterEqSettings.spectrum : 0];
    masterEqApplySpectrum();
    eqSpectrumTap(true);
    titleBar->setTitle(eqTitleText());
    eqRefresh();
}

bool cMasterParams::eqBackButton()
{
    if (eqReverbView)
        return false; // back to the Master screen
    if (eqStereoView)
        return false; // back to the Master screen
    if (eqCompView)
    {
        busCompOpen = false;
        return false; // back to the Master screen
    }
    return false; // EQ and Drive: back to the Master screen
}

// The analyzer only listens while the EQ page itself is up.
void cMasterParams::eqSpectrumTap(bool eqPage)
{
    const uint8_t tap = eqPage ? masterEqSettings.spectrum : 0;
    engine.getMasterEqEffect().setSpectrumTap(tap);
    if (tap == 0)
        for (int i = 0; i < kMasterEqSpecPoints; i++)
            s_specDb[i] = -120.0f;
}

// Called from the module's update loop: while a dynamic band is on, redraw about 15 times a
// second so the curve, the live markers and the NOW meter follow the music.
void cMasterParams::eqTick()
{
    if (!isEqualizerScreen || masterEqControl < 0)
        return;
    if (eqReverbView)
    {
        static elapsedMillis sinceReverbRefresh;
        if (sinceReverbRefresh < 100)
            return;
        sinceReverbRefresh = 0;
        rvRefreshLive();
        return;
    }
    if (eqStereoView)
    {
        static elapsedMillis sinceStereoRefresh;
        if (sinceStereoRefresh < 100)
            return;
        sinceStereoRefresh = 0;
        stereoRefreshLive();
        return;
    }
    if (eqCompView)
    {
        // Needle and LEDs while the Bus Comp is in, and until the needle has fallen back.
        if (!masterEqSettings.busComp.enabled && compNeedle <= 0.0f)
            return;
        static elapsedMillis sinceCompRefresh;
        if (sinceCompRefresh < 50)
            return;
        sinceCompRefresh = 0;
        compRefreshLive();
        return;
    }
    if (eqDriveView)
    {
        // Live level on the Drive page while Drive is on.
        if (!masterEqSettings.drive.enabled)
            return;
        static elapsedMillis sinceDriveRefresh;
        if (sinceDriveRefresh < 66)
            return;
        sinceDriveRefresh = 0;
        driveRefreshLive();
        return;
    }
    if (masterEqSettings.spectrum != 0)
    {
        // Analyzer: a new line about 25 times a second. The EQ curves are only recomputed when a
        // dynamic band has moved (at most 10 times a second), so most frames just redraw the line.
        static elapsedMillis sinceSpectrum;
        static elapsedMillis sinceCurve;
        if (sinceSpectrum < 40)
            return;
        sinceSpectrum = 0;
        engine.getMasterEqEffect().copySpectrum(s_specBuf);
        masterSpectrumCompute(s_specBuf, AUDIO_SAMPLE_RATE_EXACT, s_specDb, kMasterEqSpecPoints);
        if (sinceCurve >= 100 && eqDynamicMoved())
        {
            sinceCurve = 0;
            eqLiveRefresh = true;
            eqRefresh();
            eqLiveRefresh = false;
        }
        else
            eqRefreshSpectrum();
        return;
    }
    bool anyDynamic = false;
    for (int b = 0; b < kBands; b++)
    {
        const BandSettings& s = masterEqSettings.band[b];
        anyDynamic = anyDynamic || (s.enabled && s.dynamic && canBeDynamic(s.shape));
    }
    if (!anyDynamic)
        return;
    // Redraw at most 10 times a second, and only when a dynamic band moved enough to see.
    static elapsedMillis sinceRefresh;
    if (sinceRefresh < 100)
        return;
    sinceRefresh = 0;
    if (!eqDynamicMoved())
        return;
    eqLiveRefresh = true;
    eqRefresh();
    eqLiveRefresh = false;
}
