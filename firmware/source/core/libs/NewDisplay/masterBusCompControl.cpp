#include "masterBusCompControl.h"
#include "masterEqDraw.h"

#include <math.h>
#include <stdio.h>

using namespace masterEqDraw;

namespace
{
constexpr uint32_t kColNavy = DISP_RGB(0x2e, 0x3f, 0x62);
constexpr uint32_t kColNavyHi = DISP_RGB(0x46, 0x59, 0x7f);
constexpr uint32_t kColNavyLo = DISP_RGB(0x1f, 0x2b, 0x45);
constexpr uint32_t kColWell = DISP_RGB(0x13, 0x1a, 0x29);
constexpr uint32_t kColInk = DISP_RGB(0xd9, 0xe1, 0xee);
constexpr uint32_t kColInkDim = DISP_RGB(0x9f, 0xb0, 0xc9);
constexpr uint32_t kColAmber = DISP_RGB(0xf2, 0xc1, 0x4e);
constexpr uint32_t kColGrValue = DISP_RGB(0xe8, 0xc6, 0x6a);
constexpr uint32_t kColLit = DISP_RGB(0xf6, 0xe9, 0xbe);
constexpr uint32_t kColUnlit = DISP_RGB(0x8d, 0x8a, 0x80);
constexpr uint32_t kColCapInk = DISP_RGB(0x3a, 0x33, 0x28);
constexpr uint32_t kColLedOff = DISP_RGB(0x1b, 0x23, 0x36);
constexpr uint32_t kColLedG = DISP_RGB(0x78, 0xe0, 0x7a);
constexpr uint32_t kColLedY = DISP_RGB(0xff, 0xc4, 0x57);
constexpr uint32_t kColLedR = DISP_RGB(0xff, 0x6a, 0x55);
constexpr uint32_t kColRedLamp = DISP_RGB(0xe8, 0x3a, 0x2c);
constexpr uint32_t kColRedOff = DISP_RGB(0x4a, 0x24, 0x22);
constexpr uint32_t kColBezel = DISP_RGB(0x0b, 0x0c, 0x0e);
constexpr uint32_t kColFace = DISP_RGB(0x31, 0x32, 0x36);
constexpr uint32_t kColFaceFoot = DISP_RGB(0x1d, 0x1e, 0x22);
constexpr uint32_t kColScale = DISP_RGB(0xe9, 0xe2, 0xcf);
constexpr uint32_t kColScaleDim = DISP_RGB(0xbd, 0xb7, 0xa6);
constexpr uint32_t kColScaleRed = DISP_RGB(0xd0, 0x46, 0x3a);
constexpr uint32_t kColSkirt = DISP_RGB(0x2c, 0x2f, 0x35);
constexpr uint32_t kColSkirtEdge = DISP_RGB(0x12, 0x14, 0x18);
constexpr uint32_t kColCapGreen = DISP_RGB(0x4c, 0x9a, 0x55);
constexpr uint32_t kColCapBlue = DISP_RGB(0x4f, 0x7e, 0xbd);
constexpr uint32_t kColPointer = DISP_RGB(0xf6, 0xf3, 0xea);

// Panel and layout (screen pixels).
constexpr int kPanelX0 = 4, kPanelX1 = 795, kPanelY0 = 34, kPanelY1 = 418;
constexpr int kKnobY = 284, kKnobR = 21, kCapR = 13;
constexpr int kDividerY = 224;

// Meter: face, and the needle's pivot below it (hidden by the foot strip).
constexpr int kMx0 = 568, kMx1 = 776, kMy0 = 50, kMy1 = 206;
constexpr float kMcx = (kMx0 + kMx1) * 0.5f, kMcy = kMy1 + 10.0f;
constexpr float kArcR = 120.0f, kLabelR = 140.0f, kNeedleR = 144.0f;

const char* const kKnobLabel[kMasterBusCompKnobs] = { "threshold", "ratio",  "attack ms", "release s",
                                                      "make-up",   "s/c hpf", "mix" };
const char* const kScale0[] = { "-20", "-10", "0", "+10" };
const char* const kScale1[] = { "2", "4", "10" };
const char* const kScale2[] = { ".1", ".3", "1", "3", "10", "30" };
const char* const kScale3[] = { ".1", ".3", ".6", "1.2", "A" };
const char* const kScale4[] = { "0", "5", "10", "15" };
const char* const kScale5[] = { "off", "60", "90", "150" };
const char* const kScale6[] = { "dry", "50", "wet" };
const char* const* const kScales[kMasterBusCompKnobs] = { kScale0, kScale1, kScale2, kScale3,
                                                          kScale4, kScale5, kScale6 };
const int kScaleCount[kMasterBusCompKnobs] = { 4, 3, 6, 5, 4, 4, 3 };

constexpr float kKnobA0 = -140.0f, kKnobA1 = 140.0f;
constexpr float kDeg = 3.14159265f / 180.0f;

int knobX(int i)
{
    return i * 100 + 50;
}

int ir(float v)
{
    return (int)lroundf(v);
}

// Gain reduction 20 dB (left) .. 0 dB (right) on a 74 degree arc.
float meterAngle(float db)
{
    db = db < 0.0f ? 0.0f : (db > 20.0f ? 20.0f : db);
    return (-37.0f + (20.0f - db) / 20.0f * 74.0f) * kDeg;
}

void meterPoint(float db, float r, int& x, int& y)
{
    const float a = meterAngle(db);
    x = ir(kMcx + r * sinf(a));
    y = ir(kMcy - r * cosf(a));
}

void disc(int x, int y, int r, uint32_t color)
{
    API_COLOR(color);
    API_POINT_SIZE((uint16_t)(16 * r));
    API_BEGIN(FTPOINTS);
    API_VERTEX2F(x, y);
    API_END();
}

// Square lit push-button: dark well, face, two short lines of text.
void litButton(int cx, int cy, bool lit, bool selected, const char* l1, const char* l2, int halfW = 24)
{
    if (selected)
        fillRect(cx - halfW - 3, cy - 23, cx + halfW + 3, cy + 23, kColAmber);
    fillRect(cx - halfW, cy - 20, cx + halfW, cy + 20, kColWell);
    fillRect(cx - halfW + 5, cy - 15, cx + halfW - 5, cy + 15, lit ? kColLit : kColUnlit);
    drawText(cx, l2 ? cy - 6 : cy, kFont12, OPT_CENTERX, kColCapInk, l1);
    if (l2)
        drawText(cx, cy + 7, kFont12, OPT_CENTERX, kColCapInk, l2);
}
} // namespace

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
// Stage 0: panel, buttons, knob scales and captions
void cMasterBusCompControl::update()
{
    if (view == nullptr)
        return;
    const strMasterBusCompView& v = *view;

    stageBegin();

    fillRect(0, 30, 799, 423, DISP_RGB(0x0e, 0x10, 0x14));
    fillRect(kPanelX0, kPanelY0, kPanelX1, kPanelY1, kColNavy);
    fillRect(kPanelX0, kPanelY0, kPanelX1, kPanelY0 + 1, kColNavyHi);
    fillRect(20, kDividerY, 780, kDividerY, kColNavyLo);
    fillRect(20, kDividerY + 1, 780, kDividerY + 1, kColNavyHi);

    drawText(24, 58, kFont14, 0, kColInkDim, "stereo vca bus compressor");

    // Buttons and lamps of the top row.
    litButton(80, 130, v.enabled, false, "comp", "in");
    litButton(222, 130, v.keyOn, v.selected == kBusCompSlotKey, "ext", "key");
    litButton(310, 130, v.hpfOn, false, "s/c", "hpf");
    litButton(520, 180, true, v.selected == kBusCompSlotCeiling, "ceiling", v.ceilingText, 34);
    drawText(151, 194, kFont12, OPT_CENTERX, kColInkDim, "input");
    drawText(372, 120, kFont12, 0, kColInkDim, "gain reduction");
    fillRect(370, 130, 474, 164, kColWell);
    drawText(378, 150, kFont12, 0, DISP_RGB(0x7c, 0x8a, 0xa3), "dB");
    disc(520, 118, 11, kColWell);
    disc(520, 118, 8, v.autoRelease && v.enabled ? kColRedLamp : kColRedOff);
    drawText(520, 142, kFont12, OPT_CENTERX, kColInkDim, "auto rel");

    // Knob scales: ticks, numbers, captions.
    API_COLOR(kColInk);
    API_LINE_WIDTH(16);
    API_BEGIN(LINES);
    for (int k = 0; k < kMasterBusCompKnobs; k++)
    {
        const int n = kScaleCount[k];
        for (int i = 0; i < n; i++)
        {
            const float a = (kKnobA0 + (kKnobA1 - kKnobA0) * (float)i / (float)(n - 1)) * kDeg;
            API_VERTEX2F(ir(knobX(k) + (kKnobR + 5) * sinf(a)), ir(kKnobY - (kKnobR + 5) * cosf(a)));
            API_VERTEX2F(ir(knobX(k) + (kKnobR + 9) * sinf(a)), ir(kKnobY - (kKnobR + 9) * cosf(a)));
        }
    }
    API_END();
    for (int k = 0; k < kMasterBusCompKnobs; k++)
    {
        const int n = kScaleCount[k];
        for (int i = 0; i < n; i++)
        {
            const float a = (kKnobA0 + (kKnobA1 - kKnobA0) * (float)i / (float)(n - 1)) * kDeg;
            drawText(ir(knobX(k) + (kKnobR + 19) * sinf(a)), ir(kKnobY - (kKnobR + 19) * cosf(a)),
                     kFont12, OPT_CENTERX, kColInk, kScales[k][i]);
        }
        const bool sel = v.selected == k || (k == 5 && v.selected == kBusCompSlotKey) ||
                         (k == 6 && v.selected == kBusCompSlotCeiling) ||
                         (k == 6 && v.selected == kBusCompSlotMix);
        const char* label = kKnobLabel[k];
        if (k == 5 && v.selected == kBusCompSlotKey)
            label = "key source";
        if (k == 6 && v.selected == kBusCompSlotCeiling)
            label = "ceiling";
        drawText(knobX(k), kKnobY + 50, kFont14, OPT_CENTERX, sel ? kColAmber : kColInk, label);
    }

    // In/out switch over button 8 (Shift + 7).
    fillRect(722, 256, 778, 312, kColWell);
    fillRect(741, 262, 759, 306, DISP_RGB(0x0c, 0x11, 0x1c));
    if (v.enabled)
        fillRect(743, 264, 757, 284, DISP_RGB(0xd6, 0xdb, 0xe2));
    else
        fillRect(743, 284, 757, 304, DISP_RGB(0x8a, 0x90, 0x99));
    drawText(750, 334, kFont14, OPT_CENTERX, kColInk, v.enabled ? "in" : "out");
    drawText(750, 354, kFont12, OPT_CENTERX, kColInkDim, "Shift + 7");

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 1: needle meter, input LEDs, the GR readout
void cMasterBusCompControl::update2()
{
    if (view == nullptr)
        return;
    const strMasterBusCompView& v = *view;

    stageBegin();

    // Input LEDs: -27 .. 0 dBFS in 3 dB steps.
    for (int i = 0; i < 10; i++)
    {
        const int y = 176 - i * 11;
        const float db = -27.0f + 3.0f * (float)i;
        const uint32_t on = i >= 8 ? kColLedR : (i >= 6 ? kColLedY : kColLedG);
        fillRect(146, y, 156, y + 6, (v.enabled && v.inDb >= db) ? on : kColLedOff);
    }

    drawText(466, 147, kFont17B, OPT_RIGHTX, v.enabled ? kColGrValue : kColInkDim, v.grText);

    // Meter: bezel, face, scale, needle (clipped to the face), foot strip.
    fillRect(kMx0 - 6, kMy0 - 6, kMx1 + 6, kMy1 + 6, kColBezel);
    fillRect(kMx0, kMy0, kMx1, kMy1, kColFace);
    API_COLOR(kColScale);
    API_LINE_WIDTH(20);
    API_BEGIN(LINE_STRIP);
    for (int i = 0; i <= 20; i++)
    {
        int x, y;
        meterPoint((float)i, kArcR, x, y);
        API_VERTEX2F(x, y);
    }
    API_END();
    API_COLOR(kColScaleRed);
    API_LINE_WIDTH(40);
    API_BEGIN(LINE_STRIP);
    for (int i = 12; i <= 20; i++)
    {
        int x, y;
        meterPoint((float)i, kArcR - 3.0f, x, y);
        API_VERTEX2F(x, y);
    }
    API_END();
    API_COLOR(kColScale);
    API_LINE_WIDTH(20);
    API_BEGIN(LINES);
    for (int d = 0; d <= 20; d += 2)
    {
        int x0, y0, x1, y1;
        meterPoint((float)d, kArcR, x0, y0);
        meterPoint((float)d, kArcR + (d % 4 == 0 ? 10.0f : 5.0f), x1, y1);
        API_VERTEX2F(x0, y0);
        API_VERTEX2F(x1, y1);
    }
    API_END();
    for (int d = 0; d <= 20; d += 4)
    {
        int x, y;
        meterPoint((float)d, kLabelR, x, y);
        char s[4];
        snprintf(s, sizeof(s), "%d", d);
        drawText(x, y, kFont12, OPT_CENTERX, kColScale, s);
    }
    drawText(ir(kMcx), kMy1 - 50, kFont12, OPT_CENTERX, kColScaleDim, "GAIN REDUCTION  dB");

    API_SCISSOR_XY(kMx0, kMy0);
    API_SCISSOR_SIZE(kMx1 - kMx0 + 1, kMy1 - kMy0 + 1);
    {
        int x, y;
        meterPoint(v.needleDb, kNeedleR, x, y);
        API_COLOR(kColPointer);
        API_LINE_WIDTH(24);
        API_BEGIN(LINES);
        API_VERTEX2F(ir(kMcx), ir(kMcy));
        API_VERTEX2F(x, y);
        API_END();
    }
    API_SCISSOR_XY(0, 0);
    API_SCISSOR_SIZE(2048, 2048);
    fillRect(kMx0, kMy1 - 19, kMx1, kMy1, kColFaceFoot);
    fillRect(ir(kMcx) - 20, kMy1 - 13, ir(kMcx) + 20, kMy1 - 8, kColBezel);

    API_RESTORE_CONTEXT();
}

//--------------------------------------------------------------------
// Stage 2: knobs, value boxes, hint
void cMasterBusCompControl::update3()
{
    if (view == nullptr)
        return;
    const strMasterBusCompView& v = *view;

    stageBegin();

    for (int k = 0; k < kMasterBusCompKnobs; k++)
    {
        const int x = knobX(k);
        const bool ring = v.selected == k || (k == 6 && v.selected == kBusCompSlotMix);
        if (ring)
            disc(x, kKnobY, kKnobR + 3, kColAmber);
        disc(x, kKnobY, kKnobR + 1, kColSkirtEdge);
        disc(x, kKnobY, kKnobR, kColSkirt);
        disc(x, kKnobY, kCapR, (k % 2 == 0) ? kColCapGreen : kColCapBlue);
        float t = v.knob[k];
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        const float a = (kKnobA0 + (kKnobA1 - kKnobA0) * t) * kDeg;
        API_COLOR(kColPointer);
        API_LINE_WIDTH(28);
        API_BEGIN(LINES);
        API_VERTEX2F(ir(x + 4 * sinf(a)), ir(kKnobY - 4 * cosf(a)));
        API_VERTEX2F(ir(x + (kKnobR - 1) * sinf(a)), ir(kKnobY - (kKnobR - 1) * cosf(a)));
        API_END();

        const bool sel = v.selected == k || (k == 5 && v.selected == kBusCompSlotKey) ||
                         (k == 6 && (v.selected == kBusCompSlotMix || v.selected == kBusCompSlotCeiling));
        if (sel)
            fillRect(x - 36, kKnobY + 57, x + 36, kKnobY + 77, kColAmber);
        fillRect(x - 35, kKnobY + 58, x + 35, kKnobY + 76, DISP_RGB(0x14, 0x1c, 0x2e));
        drawText(x, kKnobY + 67, kFont14, OPT_CENTERX, sel ? kColAmber : DISP_RGB(0xcf, 0xd8, 0xe6),
                 v.knobValue[k]);
    }

    drawText(400, 400, kFont12, OPT_CENTERX, DISP_RGB(0x87, 0x98, 0xb3), v.hint);

    API_RESTORE_CONTEXT();
}
