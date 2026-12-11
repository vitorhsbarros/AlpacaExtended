#include "masterReverb224xControl.h"
#include "masterEqDraw.h"

#include "FT812.h"
#include "display.h"

using namespace masterEqDraw;

namespace
{
constexpr int kListRows = 12; // rows that fit between y 40 and the labels

// A list taller than the screen: a window of kListRows around the selection.
void programList(int column, const char* const* items, int count, int selected, bool active)
{
    int top = selected - kListRows / 2;
    if (top > count - kListRows)
        top = count - kListRows;
    if (top < 0)
        top = 0;
    const int cx = column * 100 + 50;
    for (int i = 0; i < kListRows && top + i < count; i++)
    {
        const int y = 40 + i * 30;
        const bool sel = top + i == selected;
        if (sel)
            frameRect(column * 100 + 5, y, column * 100 + 95, y + 26, active ? kStockObject : kStockFaint);
        drawText(cx, y + 13, kFont12, OPT_CENTERX,
                 sel ? (active ? kStockText : kStockDim) : (active ? kStockDim : kStockFaint), items[top + i]);
    }
    if (top > 0)
        drawText(cx, 34, kFont12, OPT_CENTERX, kStockFaint, "^");
    if (top + kListRows < count)
        drawText(cx, 410, kFont12, OPT_CENTERX, kStockFaint, "v");
}
} // namespace

//--------------------------------------------------------------------
cMasterReverb224xControl::cMasterReverb224xControl(strControlProperties* properties)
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

cMasterReverb224xControl::~cMasterReverb224xControl()
{
}

void cMasterReverb224xControl::setStyle(uint32_t style)
{
    this->style = style;
}

void cMasterReverb224xControl::setText(const char* text)
{
    (void)text;
}

void cMasterReverb224xControl::setValue(int value)
{
    this->value = value;
}

void cMasterReverb224xControl::setColors(const uint32_t* colors)
{
    (void)colors;
}

void cMasterReverb224xControl::setData(void* data)
{
    view = static_cast<const strMaster224xView*>(data);
}

//--------------------------------------------------------------------
void cMasterReverb224xControl::update()
{
    if (view == nullptr)
        return;
    const strMaster224xView& v = *view;

    stageBegin();
    fillRect(0, 30, 799, 423, display.getTheme().backgroundColor);

    if (v.page == 0)
    {
        programList(0, v.programs, v.programCount, v.program, true);
        static const char* const kVariations[7] = { "1", "2", "3", "4", "5", "6", "7" };
        stockList(1, kVariations, v.variations, v.variation, v.variations > 1);
        stockBar(2, v.input);
        stockBar(3, v.output);
        stockBar(4, v.lineIn);
        static const char* const kEngines[2] = { "224X", "Stock" };
        stockList(5, kEngines, 2, v.engineOn ? 0 : 1, true);
    }
    else
    {
        for (int i = 0; i < 6; i++)
        {
            if (v.slider[i] >= 0.0f)
                stockBar(i, v.slider[i]);
        }
    }

    API_RESTORE_CONTEXT();
}

void cMasterReverb224xControl::update2()
{
    if (view == nullptr)
        return;
    const strMaster224xView& v = *view;

    stageBegin();

    if (v.page == 0)
    {
        stockBar(6, v.meter[0], 0, kStockGreen);
        stockBar(6, v.meter[1], 1, kStockGreen);
        drawText(627, 415, kFont12, OPT_CENTERX, kStockDim, "IN L");
        drawText(677, 415, kFont12, OPT_CENTERX, kStockDim, "IN R");
    }

    const int col = v.selected;
    if (v.page != 0 || (col >= 2 && col <= 4))
        stockBarFrame(col);
    else
        stockFrame(col * 100 + 3, 30, col * 100 + 97, 420);

    API_RESTORE_CONTEXT();
}

void cMasterReverb224xControl::update3()
{
}
