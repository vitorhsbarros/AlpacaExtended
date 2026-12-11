#include "masterEqDraw.h"

#include <string.h>

namespace masterEqDraw
{
// Same glyph handle as the NDLR panel; the screens are never up together and every stage
// loads the font again before its first text.
static constexpr uint8_t kGlyphHandle = 14;

static int s_font = -1;

void stageBegin()
{
    API_SAVE_CONTEXT();
    API_VERTEX_FORMAT(0);
    s_font = -1;
}

void fillRect(int x0, int y0, int x1, int y1, uint32_t color)
{
    API_COLOR(color);
    API_LINE_WIDTH(16);
    API_BEGIN(RECTS);
    API_VERTEX2F(x0, y0);
    API_VERTEX2F(x1, y1);
    API_END();
}

void frameRect(int x0, int y0, int x1, int y1, uint32_t color)
{
    API_COLOR(color);
    API_LINE_WIDTH(16);
    API_BEGIN(LINE_STRIP);
    API_VERTEX2F(x0, y0);
    API_VERTEX2F(x1, y0);
    API_VERTEX2F(x1, y1);
    API_VERTEX2F(x0, y1);
    API_VERTEX2F(x0, y0);
    API_END();
}

// Text as bitmap vertices, so the display-list size is predictable (see ndlrPanelControl.cpp).
int textWidth(int font, const char* text)
{
    const strFont& f = fonts[font];
    return getTextWidth(&f, text, (int)strlen(text));
}

void drawText(int x, int y, int font, uint16_t opt, uint32_t color, const char* text)
{
    const strFont& f = fonts[font];
    const int len = (int)strlen(text);
    if (len == 0)
        return;
    const int width = getTextWidth(&f, text, len);
    x -= opt & OPT_CENTERX ? width / 2 : opt & OPT_RIGHTX ? width : 0;
    y -= f.height / 2;
    if (s_font != font)
    {
        s_font = font;
        API_BITMAP_HANDLE(kGlyphHandle);
        API_BITMAP_SOURCE(f.source);
        API_BITMAP_LAYOUT(f.format, f.linestride, f.height);
        API_BITMAP_SIZE(NEAREST, BORDER, BORDER, f.width, f.height);
    }
    API_COLOR(color);
    API_BEGIN(BITMAPS);
    uint8_t firstGlyph = 0;
    while (firstGlyph < 127 && !f.data[firstGlyph])
        ++firstGlyph;
    const int origin = x >= 512 ? 512 : 0;
    if (origin)
        API_VERTEX_TRANSLATE_X(origin * 16);
    for (int i = 0; i < len && x < 800; i++)
    {
        const uint8_t glyph = text[i];
        const int advance = f.data[glyph];
        if (x >= 0 && advance && glyph != ' ')
        {
            const uint8_t cell = glyph - firstGlyph;
            if (x - origin <= 511)
                API_VERTEX2II(x - origin, y, kGlyphHandle, cell);
            else
            {
                API_CELL(cell);
                API_VERTEX2F(x, y);
            }
        }
        x += advance;
    }
    API_END();
    if (origin)
        API_VERTEX_TRANSLATE_X(0);
}

void stockFrame(int x0, int y0, int x1, int y1)
{
    API_COLOR(kStockRed);
    API_LINE_WIDTH(16);
    API_BEGIN(LINE_STRIP);
    API_VERTEX2F(x0, y0);
    API_VERTEX2F(x1, y0);
    API_VERTEX2F(x1, y1);
    API_VERTEX2F(x0, y1);
    API_VERTEX2F(x0, y0);
    API_END();
}

static void barRect(int column, int half, int& bx0, int& by0, int& bx1, int& by1)
{
    int x = column * 100 + 2;
    int w = 97;
    if (half >= 0)
    {
        w = 47;
        x += half * 50;
    }
    bx0 = x + 10;
    bx1 = x + w - 10;
    by0 = 29 + 10;
    by1 = 29 + 394 - 15;
}

void stockBar(int column, float value, int half, uint32_t color, bool fromTop)
{
    int x0, y0, x1, y1;
    barRect(column, half, x0, y0, x1, y1);
    value = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    const int h = (int)((float)(y1 - y0) * value + 0.5f);
    fillRect(x0, y0, x1, y1, kStockTrack);
    if (h > 0)
    {
        if (fromTop)
            fillRect(x0, y0, x1, y0 + h, color);
        else
            fillRect(x0, y1 - h, x1, y1, color);
    }
}

void stockBarCentred(int column, float value, int half)
{
    int x0, y0, x1, y1;
    barRect(column, half, x0, y0, x1, y1);
    value = value < -1.0f ? -1.0f : (value > 1.0f ? 1.0f : value);
    const int mid = (y0 + y1) / 2;
    const int h = (int)((float)(y1 - y0) * 0.5f * value);
    fillRect(x0, y0, x1, y1, kStockTrack);
    if (h > 0)
        fillRect(x0, mid - h, x1, mid, kStockObject);
    else if (h < 0)
        fillRect(x0, mid, x1, mid - h, kStockObject);
    fillRect(x0, mid, x1, mid, kStockFaint);
}

void stockBarFrame(int column, int half)
{
    int x0, y0, x1, y1;
    barRect(column, half, x0, y0, x1, y1);
    stockFrame(x0 - 9, y0 - 9, x1 + 9, y1 + 12);
}

void stockList(int column, const char* const* items, int count, int selected, bool active, int y0)
{
    const int cx = column * 100 + 50;
    for (int i = 0; i < count; i++)
    {
        const int y = y0 + i * 30;
        const bool sel = i == selected;
        if (sel)
        {
            API_COLOR(active ? kStockObject : kStockFaint);
            API_LINE_WIDTH(16);
            API_BEGIN(LINE_STRIP);
            API_VERTEX2F(column * 100 + 6, y);
            API_VERTEX2F(column * 100 + 94, y);
            API_VERTEX2F(column * 100 + 94, y + 26);
            API_VERTEX2F(column * 100 + 6, y + 26);
            API_VERTEX2F(column * 100 + 6, y);
            API_END();
        }
        drawText(cx, y + 13, sel ? kFont14B : kFont14, OPT_CENTERX,
                 sel ? (active ? kStockText : kStockDim) : (active ? kStockDim : kStockFaint), items[i]);
    }
}
} // namespace masterEqDraw
