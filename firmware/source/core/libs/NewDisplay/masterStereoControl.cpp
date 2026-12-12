#include "masterStereoControl.h"
#include "masterEqDraw.h"

#include "FT812.h"
#include "display.h"

#include <math.h>
#include <string.h>

using namespace masterEqDraw;

//--------------------------------------------------------------------
cMasterStereoControl::cMasterStereoControl(strControlProperties* properties)
  : cDisplayControl(controlIdMasterBusComp, 3)
{
    colorsCount = 0;
    colors = nullptr;
    posX = 0;
    posY = 0;
    width = 800;
    height = 394;
    style = 0;
    if (properties != nullptr)
    {
        posX = properties->x;
        posY = properties->y;
        width = properties->w;
        height = properties->h;
        style = properties->style;
    }
}

cMasterStereoControl::~cMasterStereoControl()
{
}

void cMasterStereoControl::setStyle(uint32_t style)
{
    this->style = style;
}

void cMasterStereoControl::setText(const char* text)
{
    (void)text;
}

void cMasterStereoControl::setValue(int value)
{
    this->value = value;
}

void cMasterStereoControl::setColors(const uint32_t* colors)
{
    (void)colors;
}

void cMasterStereoControl::setData(void* data)
{
    view = static_cast<const strMasterStereoView*>(data);
}

//--------------------------------------------------------------------
// Stage 0: bars and lists
void cMasterStereoControl::update()
{
    if (view == nullptr)
        return;
    const strMasterStereoView& v = *view;

    stageBegin();
    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    stockBarCentred(0, v.width);
    drawText(50, 52, kFont12, OPT_CENTERX, kStockDim, "wide");
    drawText(50, 384, kFont12, OPT_CENTERX, kStockDim, "mono");

    const char* mono[5];
    for (int i = 0; i < 5; i++)
        mono[i] = v.monoName[i];
    stockList(1, mono, 5, v.bassMono, true);
    drawText(150, 224, kFont12, OPT_CENTERX, kStockDim, "Lows below");
    drawText(150, 240, kFont12, OPT_CENTERX, kStockDim, "this go mono");

    stockBarCentred(2, v.filter);
    drawText(250, 52, kFont12, OPT_CENTERX, kStockDim, "High-pass");
    drawText(250, 384, kFont12, OPT_CENTERX, kStockDim, "Low-pass");

    const char* chars[3];
    for (int i = 0; i < 3; i++)
        chars[i] = v.charName[i];
    stockList(3, chars, 3, v.character, fabsf(v.filter) >= 0.01f);

    stockBar(4, v.space);
    drawText(450, 192, kFont12, OPT_CENTERX, kStockDim, "Tracker CE");
    drawText(450, 208, kFont12, OPT_CENTERX, kStockDim, "Space (codec,");
    drawText(450, 224, kFont12, OPT_CENTERX, kStockDim, "analog out only)");

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: correlation meter, then the selection frame
void cMasterStereoControl::update2()
{
    if (view == nullptr)
        return;
    const strMasterStereoView& v = *view;

    stageBegin();

    drawText(600, 52, kFont12, OPT_CENTERX, kStockDim, "STEREO NOW");
    fillRect(512, 72, 688, 86, kStockTrack);
    const float c = v.corr < -1.0f ? -1.0f : (v.corr > 1.0f ? 1.0f : v.corr);
    const int x = 600 + (int)(88.0f * c);
    if (x > 600)
        fillRect(600, 72, x, 86, kStockGreen);
    else if (x < 600)
        fillRect(x, 72, 600, 86, kStockRed);
    fillRect(600, 68, 600, 90, kStockFaint);
    drawText(512, 96, kFont12, 0, kStockDim, "-1");
    drawText(600, 96, kFont12, OPT_CENTERX, kStockDim, "0");
    drawText(688, 96, kFont12, OPT_RIGHTX, kStockDim, "+1");

    switch (v.selected)
    {
        case kStereoSlotWidth: stockBarFrame(0); break;
        case kStereoSlotFilter: stockBarFrame(2); break;
        case kStereoSlotSpace: stockBarFrame(4); break;
        default:
        {
            const int col = v.selected;
            stockFrame(col * 100 + 3, 30, col * 100 + 97, 420);
            break;
        }
    }

    API_RESTORE_CONTEXT();
}

void cMasterStereoControl::update3()
{
}
