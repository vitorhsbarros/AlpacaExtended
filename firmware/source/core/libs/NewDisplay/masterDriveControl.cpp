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
// Stage 0: mode list and the value bars
void cMasterDriveControl::update()
{
    if (view == nullptr)
        return;
    const strMasterDriveView& v = *view;

    stageBegin();
    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    const char* names[kMasterDriveModes];
    for (int i = 0; i < kMasterDriveModes; i++)
        names[i] = v.modeName[i];
    stockList(0, names, kMasterDriveModes, v.mode, v.enabled != 0);
    drawText(50, 300, kFont12, OPT_CENTERX, v.enabled ? kStockDim : kStockRed, v.status);

    stockBar(1, v.bar[0]);
    stockBar(2, v.bar[1]);
    stockBar(3, v.bar[2]);
    stockBarCentred(4, v.bar[3]);
    stockBar(5, v.bar[4]);
    stockBar(6, v.bar[5], 0);
    stockBar(6, v.bar[6], 1);
    drawText(627, 415, kFont12, OPT_CENTERX, kStockDim, v.abName[0]);
    drawText(677, 415, kFont12, OPT_CENTERX, kStockDim, v.abName[1]);

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: live boost meter and the selection frame
void cMasterDriveControl::update2()
{
    if (view == nullptr)
        return;
    const strMasterDriveView& v = *view;

    stageBegin();

    stockBar(7, v.live > 0.0f ? v.live : 0.0f, 0, kStockRed);
    drawText(727, 415, kFont12, OPT_CENTERX, kStockDim, "NOW");
    drawText(777, 415, kFont12, OPT_CENTERX, kStockObject, v.liveText);

    if (v.selected == 0)
        stockFrame(3, 30, 97, 420);
    else if (v.selected <= 5)
        stockBarFrame(v.selected);
    else
        stockBarFrame(6, v.selected - 6);

    API_RESTORE_CONTEXT();
}

void cMasterDriveControl::update3()
{
}
