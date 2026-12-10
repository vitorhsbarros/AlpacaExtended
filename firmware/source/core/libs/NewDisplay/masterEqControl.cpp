#include "masterEqControl.h"
#include "masterEqDraw.h"

#include "FT812.h"
#include "display.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace masterEqDraw;

static const uint32_t kBandColors[kMasterEqBands] = {
    DISP_RGB(0xff, 0x6b, 0x6b), DISP_RGB(0xff, 0xa9, 0x4d), DISP_RGB(0x69, 0xdb, 0x7c),
    DISP_RGB(0x4d, 0xab, 0xf7), DISP_RGB(0xb1, 0x97, 0xfc), DISP_RGB(0xf7, 0x83, 0xac),
};

static constexpr float kLogMin = 1.30103f; // log10(20)
static constexpr float kLogMax = 4.30103f; // log10(20000)

uint32_t masterEqBandColor(int band)
{
    return kBandColors[band < 0 ? 0 : (band >= kMasterEqBands ? kMasterEqBands - 1 : band)];
}

int masterEqFreqToX(float freq)
{
    const float t = (log10f(freq) - kLogMin) / (kLogMax - kLogMin);
    return kMasterEqGraphX0 + (int)lroundf(t * (float)(kMasterEqGraphX1 - kMasterEqGraphX0));
}

float masterEqXToFreq(int x)
{
    const float t = (float)(x - kMasterEqGraphX0) / (float)(kMasterEqGraphX1 - kMasterEqGraphX0);
    return powf(10.0f, kLogMin + t * (kLogMax - kLogMin));
}

int masterEqDbToY16(float db)
{
    if (db > kMasterEqGraphDbRange)
        db = kMasterEqGraphDbRange;
    if (db < -kMasterEqGraphDbRange)
        db = -kMasterEqGraphDbRange;
    const float t = (kMasterEqGraphDbRange - db) / (2.0f * kMasterEqGraphDbRange);
    return (int)lroundf(16.0f * ((float)kMasterEqGraphY0 + t * (float)(kMasterEqGraphY1 - kMasterEqGraphY0)));
}

static int pointX16(int i)
{
    return 16 * kMasterEqGraphX0 +
           (16 * (kMasterEqGraphX1 - kMasterEqGraphX0) * i) / (kMasterEqCurvePoints - 1);
}

//--------------------------------------------------------------------
cMasterEqControl::cMasterEqControl(strControlProperties* properties)
  : cDisplayControl(controlIdMasterEq, 3)
{
    colorsCount = 0;
    colors = nullptr;
    posX = 0;
    posY = 0;
    width = 800;
    height = 424;
    style = 0;

    if (properties != nullptr)
    {
        posX = properties->x;
        posY = properties->y;
        width = properties->w;
        height = properties->h;
        setStyle(properties->style);
    }
}

cMasterEqControl::~cMasterEqControl()
{
}

void cMasterEqControl::setStyle(uint32_t style)
{
    this->style = style;
}

void cMasterEqControl::setText(const char* text)
{
    (void)text;
}

void cMasterEqControl::setValue(int value)
{
    this->value = value;
}

void cMasterEqControl::setColors(const uint32_t* colors)
{
    (void)colors;
}

void cMasterEqControl::setData(void* data)
{
    view = static_cast<const strMasterEqView*>(data);
}

//--------------------------------------------------------------------
// Stage 0: grid and scale, in the stock theme's greys
void cMasterEqControl::update()
{
    if (view == nullptr)
        return;

    stageBegin();

    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    // Analyzer: a filled spectrum behind the grid and the curves, clipped to the graph.
    if (view->specOn)
    {
        API_SCISSOR_XY(kMasterEqGraphX0, kMasterEqGraphY0);
        API_SCISSOR_SIZE(kMasterEqGraphX1 - kMasterEqGraphX0 + 1, kMasterEqGraphY1 - kMasterEqGraphY0 + 1);
        API_COLOR(DISP_RGB(0x1f, 0x2b, 0x3d));
        API_BEGIN(EDGE_STRIP_B);
        for (int i = 0; i < kMasterEqSpecPoints; i++)
        {
            const int x = kMasterEqGraphX0 + ((kMasterEqGraphX1 - kMasterEqGraphX0) * i) / (kMasterEqSpecPoints - 1);
            API_VERTEX2F(x, view->specY[i]);
        }
        API_END();
        API_SCISSOR_XY(0, 0);
        API_SCISSOR_SIZE(2048, 2048);
    }

    static const int kGridFreqs[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    static const char* const kGridNames[] = { "50", "100", "200", "500", "1k", "2k", "5k", "10k" };
    static const int kGridDb[] = { -12, -6, 6, 12 };
    static const char* const kGridDbNames[] = { "-12", "-6", "+6", "+12" };

    API_COLOR(kStockGrid);
    API_LINE_WIDTH(8);
    API_BEGIN(LINES);
    for (int f : kGridFreqs)
    {
        const int x = masterEqFreqToX((float)f);
        API_VERTEX2F(x, kMasterEqGraphY0);
        API_VERTEX2F(x, kMasterEqGraphY1);
    }
    for (int d : kGridDb)
    {
        const int y = masterEqDbToY16((float)d) / 16;
        API_VERTEX2F(kMasterEqGraphX0, y);
        API_VERTEX2F(kMasterEqGraphX1, y);
    }
    API_END();

    const int zeroY = masterEqDbToY16(0.0f) / 16;
    API_COLOR(kStockZero);
    API_BEGIN(LINES);
    API_VERTEX2F(kMasterEqGraphX0, zeroY);
    API_VERTEX2F(kMasterEqGraphX1, zeroY);
    API_END();

    for (int i = 0; i < 8; i++)
        drawText(masterEqFreqToX((float)kGridFreqs[i]), kMasterEqGraphY1 - 8, kFont12, OPT_CENTERX,
                 kStockFaint, kGridNames[i]);
    for (int i = 0; i < 4; i++)
        drawText(kMasterEqGraphX0 + 4, masterEqDbToY16((float)kGridDb[i]) / 16 - 8, kFont12, 0,
                 kStockFaint, kGridDbNames[i]);

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: the selected band's own curve, the summed curve and the band boxes
void cMasterEqControl::update2()
{
    if (view == nullptr)
        return;

    stageBegin();
    API_VERTEX_FORMAT(4);

    if (view->bandVisible)
    {
        API_COLOR(DISP_RGB(0x77, 0x77, 0x77));
        API_LINE_WIDTH(16);
        API_BEGIN(LINE_STRIP);
        for (int i = 0; i < kMasterEqCurvePoints; i++)
            API_VERTEX2F(pointX16(i), view->band[i]);
        API_END();
    }

    API_COLOR(view->bypass ? kStockFaint : kStockObject);
    API_LINE_WIDTH(20);
    API_BEGIN(LINE_STRIP);
    for (int i = 0; i < kMasterEqCurvePoints; i++)
        API_VERTEX2F(pointX16(i), view->total[i]);
    API_END();

    // Dynamic bands: a red line from the set gain to where the gain is right now.
    API_VERTEX_FORMAT(0);
    for (int b = 0; b < kMasterEqBands; b++)
    {
        const strMasterEqDot& d = view->dot[b];
        if (view->liveY[b] < 0 || !d.enabled)
            continue;
        API_COLOR(kStockRed);
        API_LINE_WIDTH(16);
        API_BEGIN(LINES);
        API_VERTEX2F(d.x, d.y);
        API_VERTEX2F(d.x, view->liveY[b]);
        API_END();
        frameRect(d.x - 6, view->liveY[b] - 6, d.x + 6, view->liveY[b] + 6, kStockObject);
    }

    // Numbered boxes: the selected one last so it sits on top.
    for (int pass = 0; pass < 2; pass++)
    {
        for (int b = 0; b < kMasterEqBands; b++)
        {
            const bool sel = b == view->selected;
            if (sel != (pass == 1))
                continue;
            const strMasterEqDot& d = view->dot[b];
            const uint32_t c = d.enabled ? kStockObject : kStockFaint;
            fillRect(d.x - 9, d.y - 9, d.x + 9, d.y + 9, sel ? c : kColBlack);
            if (sel)
                stockFrame(d.x - 10, d.y - 10, d.x + 10, d.y + 10);
            else
                frameRect(d.x - 9, d.y - 9, d.x + 9, d.y + 9, c);
            char num[2] = { (char)('1' + b), 0 };
            drawText(d.x, d.y, kFont14B, OPT_CENTERX, sel ? kColBlack : c, num);
        }
    }

    if (view->bypass)
        drawText(kMasterEqGraphX1 - 4, kMasterEqGraphY0 + 10, kFont14B, OPT_RIGHTX, kStockRed, "BYPASSED");

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 2: the selected band's values in stock-style boxes, two rows of the 8 columns
void cMasterEqControl::update3()
{
    if (view == nullptr)
        return;

    stageBegin();

    static const int kRowY[2] = { 304, 362 };
    int col = 0, row = 0;
    for (int i = 0; i < view->fieldCount && i < kMasterEqFields; i++)
    {
        if (i == view->fieldRow2 && i > 0)
        {
            col = 0;
            row = 1;
        }
        if (col >= 8)
            continue;
        const int x0 = col * 100 + 4, y0 = kRowY[row];
        fillRect(x0, y0, x0 + 92, y0 + 52, kStockBox);
        drawText(col * 100 + 50, y0 + 15, kFont12, OPT_CENTERX, kStockDim, view->fieldLabel[i]);
        drawText(col * 100 + 50, y0 + 36, kFont17B, OPT_CENTERX, kStockText, view->fieldValue[i]);
        if (i == view->fieldSelected)
            stockFrame(x0, y0, x0 + 92, y0 + 52);
        col++;
    }

    if (view->showMeter && row == 1 && col < 8)
    {
        // NOW: how far the dynamic band has moved, against its range.
        const int x0 = col * 100 + 10, x1 = 690, y0 = kRowY[1];
        drawText(x0, y0 + 15, kFont12, 0, kStockDim, "DYN NOW");
        fillRect(x0, y0 + 30, x1, y0 + 42, kStockBox);
        const float range = fabsf(view->meterRangeDb) > 0.1f ? fabsf(view->meterRangeDb) : 0.1f;
        float t = fabsf(view->meterDb) / range;
        t = t > 1.0f ? 1.0f : t;
        const int w = (int)((float)(x1 - x0) * t);
        if (w > 0)
            fillRect(x1 - w, y0 + 30, x1, y0 + 42, kStockRed);
        char buf[12];
        snprintf(buf, sizeof(buf), "%+.1f", view->meterDb);
        drawText(700, y0 + 36, kFont14, 0, kStockObject, buf);
    }

    API_RESTORE_CONTEXT();
}
