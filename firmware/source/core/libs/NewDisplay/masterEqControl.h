#ifndef LIBS_NEWDISPLAY_MASTEREQCONTROL_H_
#define LIBS_NEWDISPLAY_MASTEREQCONTROL_H_

// Alpaca master EQ screen: the curve over a log frequency grid, a dot per band, and a readout of
// the selected band's values. The Master screen (interface/masterParams) fills in a
// strMasterEqView and passes it with setData(); this file only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterEqBands = 6;
constexpr int kMasterEqCurvePoints = 124;
constexpr int kMasterEqFields = 14;
constexpr int kMasterEqSpecPoints = 96; // analyzer line, 20 Hz .. 20 kHz
constexpr int kMasterEqFieldLabelLen = 10;
constexpr int kMasterEqFieldValueLen = 12;

// Graph area in screen pixels (inclusive). The title bar sits above, the button labels below.
constexpr int kMasterEqGraphX0 = 10;
constexpr int kMasterEqGraphX1 = 790;
constexpr int kMasterEqGraphY0 = 36;
constexpr int kMasterEqGraphY1 = 296;
constexpr float kMasterEqGraphDbRange = 18.0f; // +-dB at the top and bottom edges

struct strMasterEqDot
{
    int16_t x, y; // pixels
    uint8_t enabled;
};

struct strMasterEqView
{
    // Curves, as y positions in 1/16 pixel, at kMasterEqCurvePoints evenly spaced x positions.
    int16_t total[kMasterEqCurvePoints];
    int16_t band[kMasterEqCurvePoints]; // selected band alone (only when it is enabled)
    uint8_t bandVisible;
    uint8_t selected; // 0..5
    uint8_t bypass;
    strMasterEqDot dot[kMasterEqBands];
    int16_t liveY[kMasterEqBands]; // dynamic bands: where the gain is right now (pixels), or -1

    // Readout under the graph: label/value pairs, one of them highlighted.
    uint8_t fieldCount;
    uint8_t fieldSelected;
    uint8_t fieldRow2;    // index of the first field on the second line (dynamic values)
    uint8_t showMeter;    // draw the NOW meter for a dynamic band
    float meterDb;        // current movement
    float meterRangeDb;   // full scale
    char fieldLabel[kMasterEqFields][kMasterEqFieldLabelLen];
    char fieldValue[kMasterEqFields][kMasterEqFieldValueLen];

    // Analyzer behind the curve: y in pixels per point (log-spaced), when specOn.
    uint8_t specOn;
    int16_t specY[kMasterEqSpecPoints];
};

// Colour of each band, shared with the button labels.
uint32_t masterEqBandColor(int band);
// Graph mapping helpers (pixels).
int masterEqFreqToX(float freq);
float masterEqXToFreq(int x);
int masterEqDbToY16(float db); // 1/16 pixel, clamped to the graph

class cMasterEqControl : public cDisplayControl
{
  public:
    cMasterEqControl(strControlProperties* properties = nullptr);
    virtual ~cMasterEqControl();

    virtual void update();  // stage 0: background, grid, scale
    virtual void update2(); // stage 1: curves and band dots
    virtual void update3(); // stage 2: readout

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterEqView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTEREQCONTROL_H_ */
