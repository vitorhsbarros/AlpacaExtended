#ifndef LIBS_NEWDISPLAY_MASTEREQDRAW_H_
#define LIBS_NEWDISPLAY_MASTEREQDRAW_H_

// Drawing helpers and colours shared by the Alpaca master EQ and Drive screens.

#include <stdint.h>

#include "FT812.h"
#include "display.h"

namespace masterEqDraw
{
// Font slots (see display.cpp): 0=14 Regular, 1=17 Regular, 2=14 Bold, 3=17 Bold, 4=12 Regular
constexpr int kFont14 = 0;
constexpr int kFont14B = 2;
constexpr int kFont17B = 3;
constexpr int kFont12 = 4;

constexpr uint32_t kColGraphBg = DISP_RGB(0x0d, 0x13, 0x1a);
constexpr uint32_t kColGraphEdge = DISP_RGB(0x1d, 0x26, 0x32);
constexpr uint32_t kColGrid = DISP_RGB(0x24, 0x2f, 0x3c);
constexpr uint32_t kColZero = DISP_RGB(0x3b, 0x4a, 0x5c);
constexpr uint32_t kColText = DISP_RGB(0xd8, 0xde, 0xe6);
constexpr uint32_t kColTextDim = DISP_RGB(0x7d, 0x8a, 0x99);
constexpr uint32_t kColCurve = DISP_RGB(0xf2, 0xc1, 0x4e);
constexpr uint32_t kColCurveBypass = DISP_RGB(0x5c, 0x66, 0x73);
constexpr uint32_t kColPanel = DISP_RGB(0x12, 0x18, 0x21);
constexpr uint32_t kColHiBg = DISP_RGB(0x2b, 0x24, 0x10);
constexpr uint32_t kColBlack = DISP_RGB(0, 0, 0);
constexpr uint32_t kColDyn = DISP_RGB(0x4d, 0xd4, 0xc6);
constexpr uint32_t kColDrive = DISP_RGB(0xff, 0xa9, 0x4d);
constexpr uint32_t kColDriveOdd = DISP_RGB(0xe8, 0x7a, 0x7a);
constexpr uint32_t kColDriveBg = DISP_RGB(0x3a, 0x22, 0x10);
constexpr uint32_t kColRef = DISP_RGB(0x3a, 0x6a, 0x9a);

// Starts a stage: saves the context, pixel vertex format, forgets the loaded font.
void stageBegin();
void fillRect(int x0, int y0, int x1, int y1, uint32_t color);
void frameRect(int x0, int y0, int x1, int y1, uint32_t color);
int textWidth(int font, const char* text);
// Text as bitmap vertices, so the display-list size is predictable (see ndlrPanelControl.cpp).
// opt: OPT_CENTERX or OPT_RIGHTX; y is the text's vertical centre.
void drawText(int x, int y, int font, uint16_t opt, uint32_t color, const char* text);
} // namespace masterEqDraw

#endif /* LIBS_NEWDISPLAY_MASTEREQDRAW_H_ */
