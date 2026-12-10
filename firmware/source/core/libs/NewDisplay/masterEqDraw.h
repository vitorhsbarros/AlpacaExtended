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

// Stock (Anniversary theme) palette, see source/Themes.cpp.
constexpr uint32_t kStockObject = DISP_RGB(0xc9, 0xc9, 0xca); // active_object / bars
constexpr uint32_t kStockText = DISP_RGB(0xff, 0xff, 0xff);
constexpr uint32_t kStockDim = DISP_RGB(0x8a, 0x8a, 0x8a);
constexpr uint32_t kStockFaint = DISP_RGB(0x57, 0x57, 0x57);
constexpr uint32_t kStockGrid = DISP_RGB(0x22, 0x22, 0x22);
constexpr uint32_t kStockZero = DISP_RGB(0x44, 0x44, 0x44);
constexpr uint32_t kStockBox = DISP_RGB(0x0e, 0x0e, 0x0e);
constexpr uint32_t kStockTrack = DISP_RGB(0x0a, 0x0a, 0x0a); // empty part of a bar
constexpr uint32_t kStockRed = DISP_RGB(0xdd, 0x20, 0x20);   // two_true_red: selection
constexpr uint32_t kStockGreen = DISP_RGB(0x30, 0xcb, 0x3f);

// Stock-style pieces. Columns are the 100 px button columns (0..7).
// Red selection frame, 2 px.
void stockFrame(int x0, int y0, int x1, int y1);
// A vertical bar in a column like the Master screen's (y 29..423). half: -1 full width, 0 left, 1 right.
void stockBar(int column, float value, int half = -1, uint32_t color = kStockObject, bool fromTop = false);
// Bar for a centred value (-1..1): fills from the middle.
void stockBarCentred(int column, float value, int half = -1);
// Selection box around a bar column, as the frame control draws it.
void stockBarFrame(int column, int half = -1);
// A stock list in a column: items from y0, 30 px apart, the selected one outlined.
void stockList(int column, const char* const* items, int count, int selected, bool active, int y0 = 40);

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
