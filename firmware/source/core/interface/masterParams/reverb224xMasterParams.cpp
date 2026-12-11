// Snake Leg "Master Reverb 224X" pages: Master screen button 2 once the 224X runs (until then,
// and without the ROM chips, the stock Reverb page). Shares the master pages slot with the EQ.
//
// Page 1: 1 Program, 2 Variation, 3 Input, 4 Output, 5 Line in, 6 Engine (224X / Stock).
// Pages 2 and up: the program's slider pages (the 224X's own, without the pre-echo level pages:
// the outputs stay on A and C), one button per pot. 7 More (next page, with page dots), 8 Back.
// Up/Down and the +/- buttons change the selected value (lists: + moves up, the outer pair
// jumps further); a pot steps through the values the 224X shows.

#include "fileManager.h"
#include "mtAudioEngine.h"
#include "reverb224x.h"
#include "reverb224xCatalog.h"
#include "reverb224xStore.h"
#include <masterParams/masterParams.h>

#include <cr_section_macros.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace reverb224xCatalog;

namespace
{
__NOINIT(EXTERNAL_RAM) strMaster224xView s_rvView; // set up in rvShow()
float s_meter[2];

int programIndex()
{
    const uint8_t id = reverb224x::settings().program;
    for (int i = 0; i < kProgramCount; i++)
        if (kPrograms[i].identity == id)
            return i;
    return 0;
}

const Program& currentProgram()
{
    return kPrograms[programIndex()];
}

int stepList(int idx, int value, int count)
{
    idx -= value;
    return idx < 0 ? 0 : (idx >= count ? count - 1 : idx);
}

int bigStep(int value, int big)
{
    return (value > 0 ? 1 : -1) * (abs(value) >= 10 ? big : 1);
}

// The step of a table showing `raw`.
int stepOf(const Table& t, uint8_t raw)
{
    int k = 0;
    for (int i = 0; i < t.count; i++)
        if (t.steps[i].raw <= raw)
            k = i;
    return k;
}

float barOf(const Table& t, uint8_t raw)
{
    const int top = t.steps[t.count - 1].raw;
    if (top <= 0)
        return 0.0f;
    const float f = (float)raw / (float)top;
    return f > 1.0f ? 1.0f : f;
}
} // namespace

void cMasterParams::switchToReverb224xScreen()
{
    busCompOpen = false;
    switchToEqualizerScreen(); // the shared master pages slot
    rvShow();
}

void cMasterParams::rvShow()
{
    if (masterEqControl < 0)
        return;
    eqDriveView = false;
    compHide();
    stereoHide();
    eqReverbView = true;
    eqSpectrumTap(false);
    strMaster224xView& v = s_rvView;
    memset(&v, 0, sizeof(v));
    for (int i = 0; i < kProgramCount && i < 17; i++)
        v.programs[i] = kPrograms[i].name;
    v.programCount = (uint8_t)(kProgramCount < 17 ? kProgramCount : 17);
    if (rvPage > currentProgram().pageCount)
        rvPage = 0;
    display.setControlHide(masterEqControl);
    display.refreshControl(masterEqControl);
    display.setControlValue(masterEqControl, kMasterPage224x);
    display.setControlData(masterEqControl, &s_rvView);
    display.setControlShow(masterEqControl);
    masterMoreLabel(true);
    rvRefresh();
}

void cMasterParams::rvHide()
{
    if (!eqReverbView)
        return;
    eqReverbView = false;
    masterMoreLabel(false);
}

void cMasterParams::rvRefresh()
{
    strMaster224xView& v = s_rvView;
    const reverb224x::Settings& s = reverb224x::settings();
    const Program& p = currentProgram();
    const int pages = 1 + p.pageCount;
    if (rvPage >= pages)
        rvPage = 0;
    v.page = rvPage;
    v.selected = rvParam;
    rvWasBusy = reverb224x::busy();

    static char title[64];
    if (rvPage == 0)
    {
        v.program = (uint8_t)programIndex();
        v.variations = p.variations;
        v.variation = (uint8_t)(s.variation - 1);
        v.input = (float)(s.inputDb - reverb224x::kInputDbMin) / (float)(reverb224x::kInputDbMax - reverb224x::kInputDbMin);
        v.output = (float)(s.outputDb - reverb224x::kOutputDbMin) / (float)(reverb224x::kOutputDbMax - reverb224x::kOutputDbMin);
        v.lineIn = (float)mtProject.values.lineInReverbSend / (float)LINE_IN_SEND_MAX;
        v.engineOn = s.engineOn;

        snprintf(eqLabelText[0], sizeof(eqLabelText[0]), "Program");
        snprintf(eqLabelText2[0], sizeof(eqLabelText2[0]), "%s", p.name);
        snprintf(eqLabelText[1], sizeof(eqLabelText[1]), "Variation");
        snprintf(eqLabelText2[1], sizeof(eqLabelText2[1]), "%d", s.variation);
        snprintf(eqLabelText[2], sizeof(eqLabelText[2]), "Input");
        snprintf(eqLabelText2[2], sizeof(eqLabelText2[2]), "%+d dB", s.inputDb);
        snprintf(eqLabelText[3], sizeof(eqLabelText[3]), "Output");
        snprintf(eqLabelText2[3], sizeof(eqLabelText2[3]), "%+d dB", s.outputDb);
        snprintf(eqLabelText[4], sizeof(eqLabelText[4]), "Line in");
        snprintf(eqLabelText2[4], sizeof(eqLabelText2[4]), "%d", mtProject.values.lineInReverbSend);
        snprintf(eqLabelText[5], sizeof(eqLabelText[5]), "Engine");
        snprintf(eqLabelText2[5], sizeof(eqLabelText2[5]), "%s", s.engineOn ? "224X" : "Stock");
        rvShownLoad = (uint8_t)reverb224x::cpuPercent();
        if (rvWasBusy)
            snprintf(title, sizeof(title), "Master Reverb 224X 1/%d  loading", pages);
        else
            snprintf(title, sizeof(title), "Master Reverb 224X 1/%d  CPU %u%%", pages, (unsigned)rvShownLoad);
    }
    else
    {
        const Page& pg = p.pages[rvPage - 1];
        for (int i = 0; i < 6; i++)
        {
            const Slider& sl = pg.sliders[i];
            if (sl.table < 0)
            {
                v.slider[i] = -1.0f;
                eqLabelText[i][0] = eqLabelText2[i][0] = 0;
                continue;
            }
            const Table& t = kTables[sl.table];
            const uint8_t raw = reverb224x::sliderValue(pg.column, i);
            v.slider[i] = barOf(t, raw);
            snprintf(eqLabelText[i], sizeof(eqLabelText[i]), "%s", sl.name);
            snprintf(eqLabelText2[i], sizeof(eqLabelText2[i]), "%s", t.steps[stepOf(t, raw)].text);
        }
        snprintf(title, sizeof(title), "Master Reverb 224X %d/%d  %s%s", rvPage + 1, pages, p.name,
                 rvWasBusy ? "  loading" : "");
    }
    titleBar->setTitle(title);
    v.meter[0] = s_meter[0];
    v.meter[1] = s_meter[1];

    display.refreshControl(masterEqControl);

    snprintf(eqLabelText[6], sizeof(eqLabelText[6]), "More");
    eqLabelText2[6][0] = 0;
    snprintf(eqLabelText[7], sizeof(eqLabelText[7]), "Back");
    eqLabelText2[7][0] = 0;
    if (rvPage == 0 && !rvWasBusy)
    {
        // Test builds: the reverb's CPU split under More and Back.
        unsigned c8080, dsp, conv;
        reverb224x::cpuParts(c8080, dsp, conv);
        const unsigned rest = rvShownLoad > c8080 + dsp + conv ? rvShownLoad - c8080 - dsp - conv : 0;
        snprintf(eqLabelText2[6], sizeof(eqLabelText2[6]), "8080 %u dsp %u", c8080, dsp);
        snprintf(eqLabelText2[7], sizeof(eqLabelText2[7]), "cv %u io %u", conv, rest);
    }
    masterMoreData.dotIndicator.count = (uint8_t)pages;
    masterMoreData.dotIndicator.current = rvPage;
    for (uint8_t i = 0; i < 8; i++)
    {
        display.setControlText(label[i], eqLabelText[i]);
        display.setControlText2(label[i], eqLabelText2[i]);
        display.refreshControl(label[i]);
    }
    display.setControlValue(frameControl, rvParam);
    display.setControlShow(frameControl);
    display.refreshControl(frameControl);
    display.synchronizeRefresh();
}

// From the module's update loop, about 10 times a second: the input meter, and the values while
// the 224X is still loading a program or moving a pot.
void cMasterParams::rvRefreshLive()
{
    for (unsigned c = 0; c < 2; c++)
    {
        const float peak = reverb224x::takeInputPeak(c);
        s_meter[c] = peak > s_meter[c] ? peak : s_meter[c] * 0.7f;
    }
    const bool busyNow = reverb224x::busy();
    if (busyNow || rvWasBusy)
    {
        rvRefresh();
        return;
    }
    if (rvPage != 0)
        return;
    if (reverb224x::cpuPercent() != rvShownLoad)
    {
        rvRefresh();
        return;
    }
    s_rvView.meter[0] = s_meter[0];
    s_rvView.meter[1] = s_meter[1];
    display.refreshControl(masterEqControl);
    display.synchronizeRefresh();
}

void cMasterParams::rvSelectParam(uint8_t n)
{
    if (n > 5)
        return;
    if (rvPage > 0 && currentProgram().pages[rvPage - 1].sliders[n].table < 0)
        return; // an inactive pot
    rvParam = n;
    rvRefresh();
}

void cMasterParams::rvMore()
{
    const Program& p = currentProgram();
    rvPage = (uint8_t)((rvPage + 1) % (1 + p.pageCount));
    if (rvPage > 0 && p.pages[rvPage - 1].sliders[rvParam].table < 0)
        rvParam = 0;
    rvRefresh();
}

void cMasterParams::rvChangeValue(int16_t value)
{
    if (value == 0)
        return;
    const reverb224x::Settings& s = reverb224x::settings();
    const Program& p = currentProgram();
    if (rvPage == 0)
    {
        switch (rvParam)
        {
            case 0:
            {
                const int idx = stepList(programIndex(), bigStep(value, 4), kProgramCount);
                if (kPrograms[idx].identity == s.program)
                    return;
                reverb224x::setProgram(kPrograms[idx].identity, 1);
                break;
            }
            case 1:
            {
                const int v = stepList(s.variation - 1, value > 0 ? 1 : -1, p.variations);
                if (v + 1 == s.variation)
                    return;
                reverb224x::setVariation((uint8_t)(v + 1));
                break;
            }
            case 2: reverb224x::setInputDb(s.inputDb + bigStep(value, 6)); break;
            case 3: reverb224x::setOutputDb(s.outputDb + bigStep(value, 6)); break;
            case 4:
            {
                int l = (int)mtProject.values.lineInReverbSend + bigStep(value, 10);
                l = l < 0 ? 0 : (l > LINE_IN_SEND_MAX ? LINE_IN_SEND_MAX : l);
                mtProject.values.lineInReverbSend = (uint8_t)l;
                engine.refreshLineInStreamReverbSend();
                break;
            }
            case 5: reverb224x::setEngineOn(value > 0); break;
            default: return;
        }
    }
    else
    {
        const Page& pg = p.pages[rvPage - 1];
        const Slider& sl = pg.sliders[rvParam];
        if (sl.table < 0)
            return;
        const Table& t = kTables[sl.table];
        const uint8_t raw = reverb224x::sliderValue(pg.column, rvParam);
        int k = stepOf(t, raw) + bigStep(value, 4);
        k = k < 0 ? 0 : (k >= t.count ? t.count - 1 : k);
        if (t.steps[k].raw == raw)
            return;
        reverb224x::setSlider(pg.column, rvParam, t.steps[k].raw);
    }
    reverb224xMarkChanged();
    rvRefresh();
}

// Delete: the default level, or the variation's own value of a pot (the variation loads again).
void cMasterParams::rvResetValue()
{
    const reverb224x::Settings& s = reverb224x::settings();
    if (rvPage == 0)
    {
        switch (rvParam)
        {
            case 2: reverb224x::setInputDb(reverb224x::Settings().inputDb); break;
            case 3: reverb224x::setOutputDb(reverb224x::Settings().outputDb); break;
            default: return;
        }
    }
    else
    {
        reverb224x::setVariation(s.variation);
    }
    reverb224xMarkChanged();
    rvRefresh();
}
