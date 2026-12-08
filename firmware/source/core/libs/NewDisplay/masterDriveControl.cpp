#include "masterDriveControl.h"
#include "masterEqDraw.h"

#include <math.h>
#include <stdio.h>

using namespace masterEqDraw;

// Harmonics box and mode list, to the right of the transfer curve.
static constexpr int kHx0 = 344, kHx1 = 788, kHy0 = 44, kHy1 = 234;
static constexpr int kBarTop = 78, kBarBottom = 206; // 0 dB .. kBarFloorDb
static constexpr float kBarFloorDb = -72.0f;
static constexpr int kLx0 = 344, kLx1 = 788, kLy0 = 244, kLy1 = 344;
static constexpr int kRowH = 24;

static const char* const kModeNames[kMasterDriveModes] = { "DISCRETE CLEAN", "DISCRETE GRIT",
                                                           "TUBE WARM", "TUBE PUSH" };
static const char* const kModeNotes[kMasterDriveModes] = {
    "op-amp style, odd harmonics", "transistor, harder, brighter",
    "triode style, 2nd harmonic, soft", "pushed tube, 2nd + 3rd, squeezes",
};

int masterDriveTfY16(float v)
{
    if (v > 1.0f)
        v = 1.0f;
    if (v < -1.0f)
        v = -1.0f;
    const float t = (1.0f - v) * 0.5f;
    return (int)lroundf(16.0f * ((float)kMasterDriveTfY0 + t * (float)(kMasterDriveTfY1 - kMasterDriveTfY0)));
}

static int tfX16(int i)
{
    return 16 * kMasterDriveTfX0 + (16 * (kMasterDriveTfX1 - kMasterDriveTfX0) * i) / (kMasterDrivePoints - 1);
}

static int barX(int k)
{
    const int span = (kHx1 - kHx0 - 40) / kMasterDriveHarmonics;
    return kHx0 + 20 + span * k + span / 2;
}

//--------------------------------------------------------------------
cMasterDriveControl::cMasterDriveControl(strControlProperties* properties)
  : cDisplayControl(controlIdMasterDrive, 3)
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

cMasterDriveControl::~cMasterDriveControl()
{
}

void cMasterDriveControl::setStyle(uint32_t style)
{
    this->style = style;
}

void cMasterDriveControl::setText(const char* text)
{
    (void)text;
}

void cMasterDriveControl::setValue(int value)
{
    this->value = value;
}

void cMasterDriveControl::setColors(const uint32_t* colors)
{
    (void)colors;
}

void cMasterDriveControl::setData(void* data)
{
    view = static_cast<const strMasterDriveView*>(data);
}

//--------------------------------------------------------------------
// Stage 0: background, boxes, grid and captions
void cMasterDriveControl::update()
{
    if (view == nullptr)
        return;

    stageBegin();

    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    // Transfer box with a 4x4 grid and the straight line (no drive) for reference.
    fillRect(kMasterDriveTfX0, kMasterDriveTfY0, kMasterDriveTfX1, kMasterDriveTfY1, kColGraphBg);
    frameRect(kMasterDriveTfX0, kMasterDriveTfY0, kMasterDriveTfX1, kMasterDriveTfY1, kColGraphEdge);
    API_COLOR(kColGrid);
    API_LINE_WIDTH(12);
    API_BEGIN(LINES);
    for (int i = 1; i < 4; i++)
    {
        const int x = kMasterDriveTfX0 + (kMasterDriveTfX1 - kMasterDriveTfX0) * i / 4;
        const int y = kMasterDriveTfY0 + (kMasterDriveTfY1 - kMasterDriveTfY0) * i / 4;
        API_VERTEX2F(x, kMasterDriveTfY0 + 1);
        API_VERTEX2F(x, kMasterDriveTfY1 - 1);
        API_VERTEX2F(kMasterDriveTfX0 + 1, y);
        API_VERTEX2F(kMasterDriveTfX1 - 1, y);
    }
    API_END();
    API_COLOR(kColZero);
    API_LINE_WIDTH(12);
    API_BEGIN(LINES);
    API_VERTEX2F(kMasterDriveTfX0 + 1, kMasterDriveTfY1 - 1);
    API_VERTEX2F(kMasterDriveTfX1 - 1, kMasterDriveTfY0 + 1);
    API_END();
    drawText(kMasterDriveTfX0 + 10, kMasterDriveTfY0 + 14, kFont12, 0, kColTextDim, "TRANSFER  out vs in");

    // Harmonics box.
    fillRect(kHx0, kHy0, kHx1, kHy1, kColGraphBg);
    frameRect(kHx0, kHy0, kHx1, kHy1, kColGraphEdge);
    drawText(kHx0 + 10, kHy0 + 14, kFont12, 0, kColTextDim, "HARMONICS  (-12 dB boost at the current drive)");
    drawText(kHx1 - 70, kHy0 + 14, kFont12, OPT_RIGHTX, kColDriveOdd, "odd");
    drawText(kHx1 - 12, kHy0 + 14, kFont12, OPT_RIGHTX, kColDrive, "even");
    static const char* const kNames[kMasterDriveHarmonics] = { "F", "2", "3", "4", "5", "6", "7", "8" };
    for (int k = 0; k < kMasterDriveHarmonics; k++)
        drawText(barX(k), kBarBottom + 14, kFont12, OPT_CENTERX, kColTextDim, kNames[k]);
    API_COLOR(kColGrid);
    API_LINE_WIDTH(12);
    API_BEGIN(LINES);
    API_VERTEX2F(kHx0 + 12, kBarBottom);
    API_VERTEX2F(kHx1 - 12, kBarBottom);
    API_END();

    // Mode list box.
    fillRect(kLx0, kLy0, kLx1, kLy1, kColGraphBg);
    frameRect(kLx0, kLy0, kLx1, kLy1, kColGraphEdge);

    fillRect(0, 356, 799, 404, kColPanel);

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: transfer curve and harmonic bars
void cMasterDriveControl::update2()
{
    if (view == nullptr)
        return;

    stageBegin();

    const uint32_t curveColor = view->enabled ? kColDrive : kColCurveBypass;

    API_VERTEX_FORMAT(4);
    API_COLOR(curveColor);
    API_LINE_WIDTH(40);
    API_BEGIN(LINE_STRIP);
    for (int i = 0; i < kMasterDrivePoints; i++)
        API_VERTEX2F(tfX16(i), view->transfer[i]);
    API_END();
    API_VERTEX_FORMAT(0);

    drawText(kMasterDriveTfX1 - 10, kMasterDriveTfY1 - 14, kFont12, OPT_RIGHTX, curveColor,
             kModeNames[view->mode < kMasterDriveModes ? view->mode : 0]);

    const int half = 15;
    char num[8];
    for (int k = 0; k < kMasterDriveHarmonics; k++)
    {
        float db = view->harmDb[k];
        if (db > 0.0f)
            db = 0.0f;
        const int x = barX(k);
        if (db <= kBarFloorDb)
        {
            drawText(x, kBarBottom - 10, kFont12, OPT_CENTERX, kColTextDim, "-");
            continue;
        }
        const int top = kBarTop + (int)((db / kBarFloorDb) * (float)(kBarBottom - kBarTop));
        uint32_t c = k == 0 ? kColZero : ((k + 1) % 2 == 0 ? kColDrive : kColDriveOdd);
        if (!view->enabled && k > 0)
            c = kColCurveBypass;
        fillRect(x - half, top, x + half, kBarBottom - 1, c);
        if (k > 0)
        {
            snprintf(num, sizeof(num), "%d", (int)lroundf(db));
            drawText(x, top - 10, kFont12, OPT_CENTERX, kColText, num);
        }
    }

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 2: mode list, status line
void cMasterDriveControl::update3()
{
    if (view == nullptr)
        return;

    stageBegin();

    for (int m = 0; m < kMasterDriveModes; m++)
    {
        const int y = kLy0 + 14 + m * kRowH;
        const bool sel = m == view->mode;
        if (sel)
        {
            fillRect(kLx0 + 4, y - 11, kLx1 - 4, y + 11, kColDriveBg);
            if (view->modeSelected)
                frameRect(kLx0 + 4, y - 11, kLx1 - 4, y + 11, kColCurve);
            drawText(kLx0 + 12, y, kFont14B, 0, kColDrive, ">");
        }
        drawText(kLx0 + 28, y, sel ? kFont14B : kFont14, 0, sel ? kColDrive : kColText, kModeNames[m]);
        drawText(kLx0 + 200, y, kFont12, 0, kColTextDim, kModeNotes[m]);
    }

    drawText(16, 370, kFont14B, 0, view->enabled ? kColDrive : kColTextDim, view->status);
    drawText(16, 392, kFont12, 0, kColTextDim, view->hint);

    API_RESTORE_CONTEXT();
}
