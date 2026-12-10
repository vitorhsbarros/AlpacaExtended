#include "masterBusCompControl.h"
#include "masterEqDraw.h"

#include "FT812.h"
#include "display.h"

#include <math.h>
#include <string.h>

using namespace masterEqDraw;

//--------------------------------------------------------------------
cMasterBusCompControl::cMasterBusCompControl(strControlProperties* properties)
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
        setStyle(properties->style);
    }
}

cMasterBusCompControl::~cMasterBusCompControl()
{
}

void cMasterBusCompControl::setStyle(uint32_t style)
{
    this->style = style;
}

void cMasterBusCompControl::setText(const char* text)
{
    (void)text;
}

void cMasterBusCompControl::setValue(int value)
{
    this->value = value;
}

void cMasterBusCompControl::setColors(const uint32_t* colors)
{
    (void)colors;
}

void cMasterBusCompControl::setData(void* data)
{
    view = static_cast<const strMasterBusCompView*>(data);
}

//--------------------------------------------------------------------
template <int N, int L>
static void listOf(int column, const char (&items)[N][L], int count, int selected, bool active, int first = 0)
{
    const char* ptrs[kMasterBusCompListLen];
    int n = 0;
    for (int i = first; i < count && n < kMasterBusCompListLen; i++)
        ptrs[n++] = items[i];
    stockList(column, ptrs, n, selected - first, active);
}

// Stage 0: bars and lists of the current page
void cMasterBusCompControl::update()
{
    if (view == nullptr)
        return;
    const strMasterBusCompView& v = *view;
    const bool on = v.enabled != 0;
    const uint32_t barCol = on ? kStockObject : kStockFaint;

    stageBegin();
    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    if (v.page == 0)
    {
        stockBar(0, v.thresh, -1, barCol);
        listOf(1, v.ratioName, 3, v.ratio, on);
        listOf(2, v.attackName, 6, v.attack, on);
        listOf(3, v.releaseName, 5, v.release, on);
        stockBar(4, v.makeup, -1, barCol);
        stockBar(5, v.color, -1, barCol);
    }
    else
    {
        stockBar(0, v.mix, -1, barCol);
        listOf(1, v.hpfName, 4, v.hpf, on);
        int first = (int)v.key - kMasterBusCompListLen / 2;
        if (first > (int)v.keyCount - kMasterBusCompListLen)
            first = (int)v.keyCount - kMasterBusCompListLen;
        if (first < 0)
            first = 0;
        listOf(2, v.keyName, v.keyCount, v.key, true, first);
        stockBar(3, v.ceiling, -1, kStockObject);
        drawText(450, 200, kFont12, OPT_CENTERX, kStockDim, "Ceiling limiter");
        drawText(450, 218, kFont12, OPT_CENTERX, kStockDim, "attack & release");
        static const char* const kQuality[2] = { "1x eco", "2x" };
        stockList(5, kQuality, 2, v.colorHq ? 1 : 0, on);
        drawText(550, 120, kFont12, OPT_CENTERX, kStockDim, "Color");
        drawText(550, 138, kFont12, OPT_CENTERX, kStockDim, "oversampling");
    }

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: gain reduction (red, from the top) and input level, then the selection frame
void cMasterBusCompControl::update2()
{
    if (view == nullptr)
        return;
    const strMasterBusCompView& v = *view;

    stageBegin();

    stockBar(6, v.enabled ? v.needleDb / 20.0f : 0.0f, 0, kStockRed, true);
    float in = (v.inDb + 48.0f) / 48.0f;
    stockBar(6, v.enabled ? in : 0.0f, 1, kStockGreen);
    drawText(627, 415, kFont12, OPT_CENTERX, kStockDim, "GR");
    drawText(677, 415, kFont12, OPT_CENTERX, kStockDim, "IN");

    const int col = v.selected % 6;
    switch (v.selected)
    {
        case kBusCompSlotThreshold:
        case kBusCompSlotMakeup:
        case kBusCompSlotColor:
        case kBusCompSlotMix:
        case kBusCompSlotCeiling: stockBarFrame(col); break;
        case kBusCompSlotLimiter: break;
        default: stockFrame(col * 100 + 3, 30, col * 100 + 97, 420); break;
    }

    API_RESTORE_CONTEXT();
}

void cMasterBusCompControl::update3()
{
}
