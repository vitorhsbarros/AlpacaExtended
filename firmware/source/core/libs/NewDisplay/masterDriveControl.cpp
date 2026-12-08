#include "masterDriveControl.h"
#include "masterDrive.h"
#include "masterEqDraw.h"

#include <math.h>
#include <stdio.h>

using namespace masterEqDraw;

// Boxes to the right of the transfer curve, in screen pixels.
static constexpr int kHx0 = 320, kHx1 = 788, kHy0 = 40, kHy1 = 160;  // harmonics
static constexpr int kBarTop = 66, kBarBottom = 144;                 // 0 dB .. kBarFloorDb
static constexpr float kBarFloorDb = -72.0f;
static constexpr int kGx0 = 320, kGx1 = 788, kGy0 = 168, kGy1 = 262; // mode grid
static constexpr int kPx0 = 320, kPx1 = 788, kPy0 = 270, kPy1 = 320; // mode panel
static constexpr int kRowH = 23;
static constexpr int kReadY = 352; // readout line

int masterDriveTfX16(float v)
{
    v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
    const float t = (v + 1.0f) * 0.5f;
    return (int)lroundf(16.0f * ((float)kMasterDriveTfX0 + t * (float)(kMasterDriveTfX1 - kMasterDriveTfX0)));
}

int masterDriveTfY16(float v)
{
    v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
    const float t = (1.0f - v) * 0.5f;
    return (int)lroundf(16.0f * ((float)kMasterDriveTfY0 + t * (float)(kMasterDriveTfY1 - kMasterDriveTfY0)));
}

static int barX(int k)
{
    const int span = (kHx1 - kHx0 - 30) / kMasterDriveHarmonics;
    return kHx0 + 15 + span * k + span / 2;
}

static void box(int x0, int y0, int x1, int y1)
{
    fillRect(x0, y0, x1, y1, kColGraphBg);
    frameRect(x0, y0, x1, y1, kColGraphEdge);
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

    box(kMasterDriveTfX0, kMasterDriveTfY0, kMasterDriveTfX1, kMasterDriveTfY1);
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
    // The straight line: no drive.
    API_COLOR(kColZero);
    API_VERTEX2F(kMasterDriveTfX0 + 1, kMasterDriveTfY1 - 1);
    API_VERTEX2F(kMasterDriveTfX1 - 1, kMasterDriveTfY0 + 1);
    API_END();
    drawText(kMasterDriveTfX0 + 8, kMasterDriveTfY0 + 13, kFont12, 0, kColTextDim, "TRANSFER  out vs in");

    box(kHx0, kHy0, kHx1, kHy1);
    drawText(kHx0 + 8, kHy0 + 13, kFont12, 0, kColTextDim, "HARMONICS  (-12 dB boost)");
    drawText(kHx1 - 56, kHy0 + 13, kFont12, OPT_RIGHTX, kColDriveOdd, "odd");
    drawText(kHx1 - 10, kHy0 + 13, kFont12, OPT_RIGHTX, kColDrive, "even");
    static const char* const kNames[kMasterDriveHarmonics] = { "F", "2", "3", "4", "5", "6", "7", "8" };
    for (int k = 0; k < kMasterDriveHarmonics; k++)
        drawText(barX(k), kHy1 - 8, kFont12, OPT_CENTERX, kColTextDim, kNames[k]);

    box(kGx0, kGy0, kGx1, kGy1);
    box(kPx0, kPy0, kPx1, kPy1);
    fillRect(0, 330, 799, 374, kColPanel);

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: transfer curve, live marker, harmonic bars
void cMasterDriveControl::update2()
{
    if (view == nullptr)
        return;

    stageBegin();

    const uint32_t curveColor = view->enabled ? kColDrive : kColCurveBypass;
    API_VERTEX_FORMAT(4);
    API_COLOR(curveColor);
    API_LINE_WIDTH(36);
    API_BEGIN(LINE_STRIP);
    for (int i = 0; i < kMasterDrivePoints; i++)
        API_VERTEX2F(view->tfX[i], view->tfY[i]);
    API_VERTEX2F(view->tfX[0], view->tfY[0]);
    API_END();
    API_VERTEX_FORMAT(0);

    if (view->liveX >= 0)
    {
        fillRect(view->liveBar0, kMasterDriveTfY1 - 6, view->liveBar1, kMasterDriveTfY1 - 3, kColDyn);
        API_COLOR(kColDyn);
        API_POINT_SIZE(16 * 5);
        API_BEGIN(FTPOINTS);
        API_VERTEX2F(view->liveX, view->liveY);
        API_END();
    }
    drawText(kMasterDriveTfX1 - 8, kMasterDriveTfY1 - 14, kFont12, OPT_RIGHTX, kColDyn, view->liveText);
    drawText(kMasterDriveTfX1 - 8, kMasterDriveTfY0 + 13, kFont12, OPT_RIGHTX, curveColor,
             masterEq::driveModeName((masterEq::DriveMode)view->mode));

    char num[8];
    for (int k = 0; k < kMasterDriveHarmonics; k++)
    {
        float db = view->harmDb[k];
        if (db > 0.0f)
            db = 0.0f;
        const int x = barX(k);
        if (db <= kBarFloorDb)
        {
            drawText(x, kBarBottom - 6, kFont12, OPT_CENTERX, kColTextDim, "-");
            continue;
        }
        const int top = kBarTop + (int)((db / kBarFloorDb) * (float)(kBarBottom - kBarTop));
        uint32_t c = k == 0 ? kColZero : (k % 2 == 1 ? kColDrive : kColDriveOdd);
        if (!view->enabled && k > 0)
            c = kColCurveBypass;
        fillRect(x - 13, top, x + 13, kBarBottom, c);
        if (k > 0)
        {
            snprintf(num, sizeof(num), "%d", (int)lroundf(db));
            drawText(x, top - 8, kFont12, OPT_CENTERX, kColText, num);
        }
    }

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 2: mode grid, mode panel, readout, status
void cMasterDriveControl::update3()
{
    if (view == nullptr)
        return;

    stageBegin();

    // Mode grid: two columns of four.
    for (int m = 0; m < masterEq::kDriveModes; m++)
    {
        const int col = m < 4 ? 0 : 1;
        const int row = m & 3;
        const int x = kGx0 + 5 + col * 232;
        const int y = kGy0 + 5 + row * kRowH;
        const bool on = m == view->mode;
        if (on)
        {
            fillRect(x, y, x + 226, y + 19, kColDriveBg);
            if (view->selected == 0)
                frameRect(x, y, x + 226, y + 19, kColCurve);
            drawText(x + 6, y + 10, kFont14B, 0, kColDrive, ">");
        }
        drawText(x + 20, y + 10, on ? kFont14B : kFont14, 0, on ? kColDrive : kColText,
                 masterEq::driveModeName((masterEq::DriveMode)m));
        drawText(x + 220, y + 10, kFont12, OPT_RIGHTX, kColTextDim,
                 masterEq::driveModeFamily((masterEq::DriveMode)m));
    }

    // Mode panel: description and the two controls as bars.
    drawText(kPx0 + 8, kPy0 + 13, kFont12, 0, kColTextDim, view->note);
    for (int i = 0; i < 2; i++)
    {
        const int x = kPx0 + 10 + i * 232;
        const int y = kPy0 + 35;
        const bool on = view->selected == 6 + i;
        float t = view->abBar[i];
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        drawText(x, y, kFont12, 0, on ? kColCurve : kColDyn, view->abName[i]);
        fillRect(x + 52, y - 3, x + 142, y + 3, kColGrid);
        if (t > 0.0f)
            fillRect(x + 52, y - 3, x + 52 + (int)(90.0f * t), y + 3, on ? kColCurve : kColDrive);
        drawText(x + 150, y, kFont14B, 0, on ? kColCurve : kColText, view->abValue[i]);
    }

    // Readout: every value, the selected one framed.
    int x = 12;
    for (int i = 0; i < kMasterDriveFields; i++)
    {
        const char* label = view->fieldLabel[i];
        const char* value = view->fieldValue[i];
        const int lw = textWidth(kFont12, label);
        const int w = lw + 5 + textWidth(kFont14B, value);
        const bool on = i == view->selected;
        if (on)
        {
            fillRect(x - 4, kReadY - 12, x + w + 4, kReadY + 11, kColHiBg);
            frameRect(x - 4, kReadY - 12, x + w + 4, kReadY + 11, kColCurve);
        }
        drawText(x, kReadY + 1, kFont12, 0, i >= 6 ? kColDyn : kColTextDim, label);
        drawText(x + lw + 5, kReadY, kFont14B, 0, on ? kColCurve : kColText, value);
        x += w + 14;
    }

    drawText(12, 392, kFont14B, 0, view->enabled ? kColDrive : kColTextDim, view->status);
    drawText(12, 412, kFont12, 0, kColTextDim, view->hint);

    API_RESTORE_CONTEXT();
}
