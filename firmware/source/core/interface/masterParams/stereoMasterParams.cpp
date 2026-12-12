// Alpaca "Master Stereo & Filter" page, opened with button 8 on the Master screen. The last
// stage before Tracker CE's limiter: Width, Bass mono, a one-control filter (up = high-pass,
// down = low-pass) with three characters, plus Tracker CE's own codec Space (analog out only).
//
// Buttons: 1 Width, 2 Bass mono, 3 Filter, 4 Character, 5 Space, 8 Back to the Master screen.
// Up/Down and the +/- buttons change the selected value (lists: + moves up, the outer pair
// jumps further), Delete resets it.

#include "masterEqState.h"
#include "mtAudioEngine.h"
#include "mtMasterEnhancer.h"
#include "fileManager.h"
#include <masterParams/masterParams.h>

#include <cr_section_macros.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace masterEq;

namespace
{
__NOINIT(EXTERNAL_RAM) strMasterStereoView s_stereoView; // cleared by stereoClearRam()

float clampTo(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

int stepList(int idx, int value, int count)
{
    idx -= value;
    return idx < 0 ? 0 : (idx >= count ? count - 1 : idx);
}

void formatFilter(char* out, size_t len, float f)
{
    const float hz = stereoFilterHz(f);
    if (hz <= 0.0f)
        snprintf(out, len, "Off");
    else if (hz >= 1000.0f)
        snprintf(out, len, "%s %.1fk", f > 0.0f ? "HP" : "LP", hz / 1000.0f);
    else
        snprintf(out, len, "%s %.0f", f > 0.0f ? "HP" : "LP", hz);
}
} // namespace

void stereoClearRam()
{
    memset(&s_stereoView, 0, sizeof(s_stereoView));
}

void cMasterParams::switchToStereoScreen()
{
    busCompOpen = false;
    switchToEqualizerScreen(); // the shared master pages slot
    stereoShow();
}

void cMasterParams::stereoShow()
{
    if (masterEqControl < 0)
        return;
    eqDriveView = false;
    compHide();
    eqStereoView = true;
    eqSpectrumTap(false);
    engine.getMasterEqEffect().setCorrelationOn(true);
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
    display.setControlValue(masterEqControl, kMasterPageStereo);
    display.setControlData(masterEqControl, &s_stereoView);
    display.setControlShow(masterEqControl);
    titleBar->setTitle("Master Stereo & Filter");
    stereoRefresh();
}

void cMasterParams::stereoHide()
{
    if (!eqStereoView)
        return;
    eqStereoView = false;
    engine.getMasterEqEffect().setCorrelationOn(false);
}

void cMasterParams::stereoRefresh()
{
    strMasterStereoView& v = s_stereoView;
    const StereoSettings& s = masterEqSettings.stereo;
    v.selected = stereoParam;
    v.width = s.width - 1.0f;
    v.filter = s.filter;
    v.space = (float)mtProject.values.stereoBoost / (float)STEREO_BOOST_MAX;
    v.corr = engine.getMasterEqEffect().correlation();
    v.bassMono = s.bassMono;
    v.character = s.character;
    for (int i = 0; i < kStereoBassMonos && i < 5; i++)
    {
        const float hz = stereoBassMonoHz(i);
        if (hz <= 0.0f)
            snprintf(v.monoName[i], sizeof(v.monoName[i]), "Off");
        else
            snprintf(v.monoName[i], sizeof(v.monoName[i]), "%.0f Hz", hz);
    }
    for (int i = 0; i < kStereoCharacters && i < 3; i++)
        snprintf(v.charName[i], sizeof(v.charName[i]), "%s", stereoCharacterName(i));
    stereoDrawnCorr = v.corr;

    display.refreshControl(masterEqControl);

    snprintf(eqLabelText[0], sizeof(eqLabelText[0]), "Width");
    snprintf(eqLabelText2[0], sizeof(eqLabelText2[0]), "%.0f %%", s.width * 100.0f);
    snprintf(eqLabelText[1], sizeof(eqLabelText[1]), "Bass mono");
    snprintf(eqLabelText2[1], sizeof(eqLabelText2[1]), "%s", v.monoName[s.bassMono]);
    snprintf(eqLabelText[2], sizeof(eqLabelText[2]), "Filter");
    formatFilter(eqLabelText2[2], sizeof(eqLabelText2[2]), s.filter);
    snprintf(eqLabelText[3], sizeof(eqLabelText[3]), "Character");
    snprintf(eqLabelText2[3], sizeof(eqLabelText2[3]), "%s", stereoCharacterName(s.character));
    snprintf(eqLabelText[4], sizeof(eqLabelText[4]), "Space");
    if (mtProject.values.stereoBoost == 0)
        snprintf(eqLabelText2[4], sizeof(eqLabelText2[4]), "Off");
    else
        snprintf(eqLabelText2[4], sizeof(eqLabelText2[4]), "%d", mtProject.values.stereoBoost);
    for (int i = 5; i < 7; i++)
        eqLabelText[i][0] = eqLabelText2[i][0] = 0;
    snprintf(eqLabelText[7], sizeof(eqLabelText[7]), "Back");
    eqLabelText2[7][0] = 0;
    for (uint8_t i = 0; i < 8; i++)
    {
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    display.setControlValue(frameControl, stereoParam);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
    display.synchronizeRefresh();
}

// Live correlation meter, from the module's update loop.
void cMasterParams::stereoRefreshLive()
{
    const float c = engine.getMasterEqEffect().correlation();
    if (fabsf(c - stereoDrawnCorr) < 0.02f)
        return;
    stereoDrawnCorr = c;
    s_stereoView.corr = c;
    display.refreshControl(masterEqControl);
    display.synchronizeRefresh();
}

void cMasterParams::stereoSelectParam(uint8_t n)
{
    if (n >= kStereoSlotCount)
        return;
    stereoParam = n;
    stereoRefresh();
}

static void setSpace(uint8_t v)
{
    if (v > STEREO_BOOST_MAX)
        v = STEREO_BOOST_MAX;
    mtProject.values.stereoBoost = v;
    masterEnhancer.changeStereoBoost(v);
    newFileManager.setProjectStructChanged();
}

void cMasterParams::stereoChangeValue(int16_t value)
{
    if (value == 0)
        return;
    StereoSettings& s = masterEqSettings.stereo;
    switch (stereoParam)
    {
        case kStereoSlotWidth: s.width = clampTo(roundf(s.width * 100.0f + value) / 100.0f, 0.0f, kStereoWidthMax); break;
        case kStereoSlotBassMono: s.bassMono = (uint8_t)stepList(s.bassMono, value, kStereoBassMonos); break;
        case kStereoSlotFilter: s.filter = clampTo(roundf(s.filter * 100.0f + value) / 100.0f, -1.0f, 1.0f); break;
        case kStereoSlotCharacter: s.character = (uint8_t)stepList(s.character, value, kStereoCharacters); break;
        case kStereoSlotSpace:
        {
            int b = (int)mtProject.values.stereoBoost + (value > 0 ? 1 : -1) * (abs(value) >= 10 ? 4 : 1);
            setSpace((uint8_t)(b < 0 ? 0 : b));
            stereoRefresh();
            return;
        }
        default: return;
    }
    masterEqApplyStereo();
    stereoRefresh();
}

void cMasterParams::stereoResetValue()
{
    StereoSettings& s = masterEqSettings.stereo;
    const StereoSettings d;
    switch (stereoParam)
    {
        case kStereoSlotWidth: s.width = d.width; break;
        case kStereoSlotBassMono: s.bassMono = d.bassMono; break;
        case kStereoSlotFilter: s.filter = d.filter; break;
        case kStereoSlotCharacter: s.character = d.character; break;
        case kStereoSlotSpace:
            setSpace(STEREO_BOOST_DEFAULT);
            stereoRefresh();
            return;
        default: return;
    }
    masterEqApplyStereo();
    stereoRefresh();
}
