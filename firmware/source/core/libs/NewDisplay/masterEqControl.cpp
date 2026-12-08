#include "masterEqControl.h"
#include "masterEqDraw.h"

#include "FT812.h"
#include "display.h"

#include <math.h>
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
// Stage 0: background, grid and scale
void cMasterEqControl::update()
{
    if (view == nullptr)
        return;

    stageBegin();

    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);
    fillRect(kMasterEqGraphX0, kMasterEqGraphY0, kMasterEqGraphX1, kMasterEqGraphY1, kColGraphBg);
    frameRect(kMasterEqGraphX0, kMasterEqGraphY0, kMasterEqGraphX1, kMasterEqGraphY1, kColGraphEdge);

    static const int kGridFreqs[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    static const char* const kGridNames[] = { "50", "100", "200", "500", "1k", "2k", "5k", "10k" };
    static const int kGridDb[] = { -12, -6, 6, 12 };
    static const char* const kGridDbNames[] = { "-12", "-6", "+6", "+12" };

    API_COLOR(kColGrid);
    API_LINE_WIDTH(12);
    API_BEGIN(LINES);
    for (int f : kGridFreqs)
    {
        const int x = masterEqFreqToX((float)f);
        API_VERTEX2F(x, kMasterEqGraphY0 + 1);
        API_VERTEX2F(x, kMasterEqGraphY1 - 1);
    }
    for (int d : kGridDb)
    {
        const int y = masterEqDbToY16((float)d) / 16;
        API_VERTEX2F(kMasterEqGraphX0 + 1, y);
        API_VERTEX2F(kMasterEqGraphX1 - 1, y);
    }
    API_END();

    const int zeroY = masterEqDbToY16(0.0f) / 16;
    API_COLOR(kColZero);
    API_LINE_WIDTH(16);
    API_BEGIN(LINES);
    API_VERTEX2F(kMasterEqGraphX0 + 1, zeroY);
    API_VERTEX2F(kMasterEqGraphX1 - 1, zeroY);
    API_END();

    for (int i = 0; i < 8; i++)
        drawText(masterEqFreqToX((float)kGridFreqs[i]), kMasterEqGraphY1 + 11, kFont12, OPT_CENTERX,
                 kColTextDim, kGridNames[i]);
    drawText(kMasterEqGraphX0 + 2, kMasterEqGraphY1 + 11, kFont12, 0, kColTextDim, "20");
    drawText(kMasterEqGraphX1, kMasterEqGraphY1 + 11, kFont12, OPT_RIGHTX, kColTextDim, "20k");
    for (int i = 0; i < 4; i++)
        drawText(kMasterEqGraphX0 - 6, masterEqDbToY16((float)kGridDb[i]) / 16, kFont12,
                 OPT_RIGHTX, kColTextDim, kGridDbNames[i]);
    drawText(kMasterEqGraphX0 - 6, zeroY, kFont12, OPT_RIGHTX, kColTextDim, "0");
    drawText(kMasterEqGraphX0 - 6, kMasterEqGraphY0 + 8, kFont12, OPT_RIGHTX, kColTextDim, "dB");

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: the selected band's own curve, the summed curve and the band dots
void cMasterEqControl::update2()
{
    if (view == nullptr)
        return;

    stageBegin();
    API_VERTEX_FORMAT(4);

    const int zero16 = masterEqDbToY16(0.0f);
    const uint32_t bandColor = masterEqBandColor(view->selected);

    if (view->bandVisible)
    {
        // Tint between the band's curve and 0 dB: boosts fill down to the zero line, cuts fill up.
        API_COLOR(bandColor);
        API_COLOR_A(56);
        API_SCISSOR_XY(kMasterEqGraphX0 + 1, kMasterEqGraphY0 + 1);
        API_SCISSOR_SIZE(kMasterEqGraphX1 - kMasterEqGraphX0 - 1, zero16 / 16 - kMasterEqGraphY0);
        API_BEGIN(EDGE_STRIP_B);
        for (int i = 0; i < kMasterEqCurvePoints; i++)
            API_VERTEX2F(pointX16(i), view->band[i]);
        API_END();
        API_SCISSOR_XY(kMasterEqGraphX0 + 1, zero16 / 16);
        API_SCISSOR_SIZE(kMasterEqGraphX1 - kMasterEqGraphX0 - 1, kMasterEqGraphY1 - zero16 / 16);
        API_BEGIN(EDGE_STRIP_A);
        for (int i = 0; i < kMasterEqCurvePoints; i++)
            API_VERTEX2F(pointX16(i), view->band[i]);
        API_END();
        API_SCISSOR_XY(0, 0);
        API_SCISSOR_SIZE(800, 480);
        API_COLOR_A(255);

        API_LINE_WIDTH(16);
        API_BEGIN(LINE_STRIP);
        for (int i = 0; i < kMasterEqCurvePoints; i++)
            API_VERTEX2F(pointX16(i), view->band[i]);
        API_END();
    }

    API_COLOR(view->bypass ? kColCurveBypass : kColCurve);
    API_LINE_WIDTH(40);
    API_BEGIN(LINE_STRIP);
    for (int i = 0; i < kMasterEqCurvePoints; i++)
        API_VERTEX2F(pointX16(i), view->total[i]);
    API_END();

    // Dynamic bands: a line from the set gain to where the gain is right now.
    API_VERTEX_FORMAT(0);
    API_COLOR(kColDyn);
    for (int b = 0; b < kMasterEqBands; b++)
    {
        const strMasterEqDot& d = view->dot[b];
        if (view->liveY[b] < 0 || !d.enabled)
            continue;
        API_LINE_WIDTH(32);
        API_BEGIN(LINES);
        API_VERTEX2F(d.x, d.y);
        API_VERTEX2F(d.x, view->liveY[b]);
        API_END();
        API_POINT_SIZE(16 * 5);
        API_BEGIN(FTPOINTS);
        API_VERTEX2F(d.x, view->liveY[b]);
        API_END();
    }

    // Dots: the selected one last so it sits on top.
    for (int pass = 0; pass < 2; pass++)
    {
        for (int b = 0; b < kMasterEqBands; b++)
        {
            const bool sel = b == view->selected;
            if (sel != (pass == 1))
                continue;
            const strMasterEqDot& d = view->dot[b];
            const uint32_t c = masterEqBandColor(b);
            if (sel)
            {
                API_COLOR(kColText);
                API_POINT_SIZE(16 * 16);
                API_BEGIN(FTPOINTS);
                API_VERTEX2F(d.x, d.y);
                API_END();
            }
            API_COLOR(c);
            API_POINT_SIZE(16 * (sel ? 14 : 11));
            API_BEGIN(FTPOINTS);
            API_VERTEX2F(d.x, d.y);
            API_END();
            if (!d.enabled || !sel)
            {
                API_COLOR(kColGraphBg);
                API_POINT_SIZE(16 * (sel ? 12 : 9));
                API_BEGIN(FTPOINTS);
                API_VERTEX2F(d.x, d.y);
                API_END();
            }
            char num[2] = { (char)('1' + b), 0 };
            drawText(d.x, d.y, kFont14B, OPT_CENTERX, (sel && d.enabled) ? kColBlack : c, num);
        }
    }

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 2: readout of the selected band
void cMasterEqControl::update3()
{
    if (view == nullptr)
        return;

    stageBegin();

    const int y1 = 364, y2 = 392;
    fillRect(0, 350, 799, 404, kColPanel);

    const uint32_t c = masterEqBandColor(view->selected);
    API_COLOR(c);
    API_POINT_SIZE(16 * 12);
    API_BEGIN(FTPOINTS);
    API_VERTEX2F(24, y1);
    API_END();
    char num[2] = { (char)('1' + view->selected), 0 };
    drawText(24, y1, kFont14B, OPT_CENTERX, kColBlack, num);

    int x = 48;
    int y = y1;
    for (int i = 0; i < view->fieldCount && i < kMasterEqFields; i++)
    {
        if (i == view->fieldRow2 && i > 0)
        {
            x = 48;
            y = y2;
        }
        const char* label = view->fieldLabel[i];
        const char* value = view->fieldValue[i];
        const int lw = textWidth(kFont12, label);
        const int vw = textWidth(kFont17B, value);
        const int w = lw + 6 + vw;
        const bool dynRow = y == y2;
        if (i == view->fieldSelected)
        {
            fillRect(x - 5, y - 13, x + w + 5, y + 12, kColHiBg);
            frameRect(x - 5, y - 13, x + w + 5, y + 12, kColCurve);
        }
        drawText(x, y + 1, kFont12, 0, dynRow ? kColDyn : kColTextDim, label);
        drawText(x + lw + 6, y, kFont17B, 0, i == view->fieldSelected ? kColCurve : kColText, value);
        x += w + 20;
    }

    if (view->showMeter)
    {
        // NOW meter: how far the dynamic band has moved, against its range.
        const int mx0 = 700, mx1 = 788;
        drawText(mx0 - 8, y2 + 1, kFont12, OPT_RIGHTX, kColTextDim, "NOW");
        frameRect(mx0, y2 - 6, mx1, y2 + 6, kColGrid);
        const float range = fabsf(view->meterRangeDb) > 0.1f ? fabsf(view->meterRangeDb) : 0.1f;
        float t = fabsf(view->meterDb) / range;
        t = t > 1.0f ? 1.0f : t;
        const int w = (int)((float)(mx1 - mx0 - 2) * t);
        if (w > 0)
            fillRect(mx1 - 1 - w, y2 - 5, mx1 - 1, y2 + 5, kColDyn);
    }

    drawText(792, 414, kFont12, OPT_RIGHTX, kColTextDim,
             view->bypass ? "BYPASSED   up/down: value   +/-: change"
                          : "up/down: value   left/right: band   +/-: change   delete: reset");

    API_RESTORE_CONTEXT();
}
