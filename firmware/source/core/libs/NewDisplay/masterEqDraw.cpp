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
} // namespace masterEqDraw
