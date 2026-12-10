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

// Stage 0: bars and lists
void cMasterBusCompControl::update()
{
    if (view == nullptr)
        return;
    const strMasterBusCompView& v = *view;
    const bool on = v.enabled != 0;
    const uint32_t barCol = on ? kStockObject : kStockFaint;

    stageBegin();
    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    stockBar(0, v.thresh, -1, barCol);
    listOf(1, v.ratioName, 3, v.ratio, on);
    listOf(2, v.attackName, 6, v.attack, on);
    listOf(3, v.releaseName, 5, v.release, on);
    stockBar(4, v.makeup, -1, barCol);
    if (v.selected == kBusCompSlotKey)
    {
        int first = (int)v.key - kMasterBusCompListLen / 2;
        if (first > (int)v.keyCount - kMasterBusCompListLen)
            first = (int)v.keyCount - kMasterBusCompListLen;
        if (first < 0)
            first = 0;
        listOf(5, v.keyName, v.keyCount, v.key, true, first);
    }
    else
        listOf(5, v.hpfName, 4, v.hpf, on);
    if (v.selected == kBusCompSlotCeiling)
        stockBar(6, v.ceiling, -1, kStockObject);
    else
        stockBar(6, v.mix, -1, barCol);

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

    stockBar(7, v.enabled ? v.needleDb / 20.0f : 0.0f, 0, kStockRed, true);
    float in = (v.inDb + 48.0f) / 48.0f;
    stockBar(7, v.enabled ? in : 0.0f, 1, kStockGreen);
    drawText(727, 415, kFont12, OPT_CENTERX, kStockDim, "GR");
    drawText(777, 415, kFont12, OPT_CENTERX, kStockDim, "IN");

    switch (v.selected)
    {
        case kBusCompSlotThreshold: stockBarFrame(0); break;
        case kBusCompSlotMakeup: stockBarFrame(4); break;
        case kBusCompSlotMix:
        case kBusCompSlotCeiling: stockBarFrame(6); break;
        default:
        {
            const int col = v.selected == kBusCompSlotKey ? 5 : v.selected;
            stockFrame(col * 100 + 3, 30, col * 100 + 97, 420);
            break;
        }
    }

    API_RESTORE_CONTEXT();
}

void cMasterBusCompControl::update3()
{
}
