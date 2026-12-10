#include "masterDriveControl.h"
#include "masterEqDraw.h"

#include "FT812.h"
#include "display.h"

#include <math.h>
#include <string.h>

using namespace masterEqDraw;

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
// Stage 0: lists and bars of the current page
void cMasterDriveControl::update()
{
    if (view == nullptr)
        return;
    const strMasterDriveView& v = *view;
    const bool on = v.enabled != 0;
    const uint32_t barCol = on ? kStockObject : kStockFaint;

    stageBegin();
    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    if (v.page == 0)
    {
        static const char* const kOnOff[2] = { "Off", "On" };
        stockList(0, kOnOff, 2, on ? 1 : 0, true);
        drawText(50, 300, kFont12, OPT_CENTERX, on ? kStockDim : kStockRed, v.status);

        const char* names[kMasterDriveModes];
        for (int i = 0; i < kMasterDriveModes; i++)
            names[i] = v.modeName[i];
        stockList(1, names, kMasterDriveModes, v.mode, on);
        stockBar(2, v.gain, -1, barCol);
        stockBar(3, v.mix, -1, barCol);
        static const char* const kScope[2] = { "EQ-linked", "Whole mix" };
        stockList(4, kScope, 2, v.wholeMix ? 1 : 0, on);
        static const char* const kQuality[2] = { "2x", "1x eco" };
        stockList(5, kQuality, 2, v.eco ? 1 : 0, on);
    }
    else
    {
        stockBar(0, v.depth, -1, barCol);
        stockBar(1, v.asym, -1, barCol);
        stockBarCentred(2, v.tone);
        stockBar(3, v.a, -1, barCol);
        stockBar(4, v.b, -1, barCol);
        const char* clips[kMasterDriveClips];
        for (int i = 0; i < kMasterDriveClips; i++)
            clips[i] = v.clipName[i];
        stockList(5, clips, kMasterDriveClips, v.clip, true);
        drawText(550, 210, kFont12, OPT_CENTERX, kStockDim, "Tracker CE");
        drawText(550, 228, kFont12, OPT_CENTERX, kStockDim, "mix-bus clip");
    }

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: live boost meter (page 1) and the selection frame
void cMasterDriveControl::update2()
{
    if (view == nullptr)
        return;
    const strMasterDriveView& v = *view;

    stageBegin();

    if (v.page == 0)
    {
        stockBar(6, v.live > 0.0f ? v.live : 0.0f, 0, kStockRed);
        drawText(627, 415, kFont12, OPT_CENTERX, kStockDim, "NOW");
        drawText(677, 415, kFont12, OPT_CENTERX, kStockObject, v.liveText);
    }

    const int col = v.selected % 6;
    switch (v.selected)
    {
        case kDriveSlotOn:
        case kDriveSlotMode:
        case kDriveSlotScope:
        case kDriveSlotQuality:
        case kDriveSlotClip: stockFrame(col * 100 + 3, 30, col * 100 + 97, 420); break;
        default: stockBarFrame(col); break;
    }

    API_RESTORE_CONTEXT();
}

void cMasterDriveControl::update3()
{
}
