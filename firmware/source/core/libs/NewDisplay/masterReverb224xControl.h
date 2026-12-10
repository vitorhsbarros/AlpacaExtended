#ifndef LIBS_NEWDISPLAY_MASTERREVERB224XCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERREVERB224XCONTROL_H_

// Snake Leg "Master Reverb 224X" pages (Master screen button 2, once the 224X runs), in the
// stock look. Page 1: Program list, Variation list, Input, Output and Line in bars, Engine list,
// input meter. Pages 2 and up: the program's slider pages, six bars each. The Master screen
// fills in a strMaster224xView and passes it with setData(); this file only draws.

#include "displayControls.h"
#include <stdint.h>

struct strMaster224xView
{
    uint8_t page;           // 0: program page, 1..: slider pages
    uint8_t selected;       // column 0..5
    // Program page
    const char* programs[17];
    uint8_t programCount;
    uint8_t program;        // index into programs
    uint8_t variations;     // how many the program has
    uint8_t variation;      // 0-based
    float input, output, lineIn; // 0..1
    uint8_t engineOn;
    float meter[2];         // 0..1
    // Slider pages: 0..1, or < 0 for an inactive pot
    float slider[6];
};

class cMasterReverb224xControl : public cDisplayControl
{
  public:
    cMasterReverb224xControl(strControlProperties* properties = nullptr);
    virtual ~cMasterReverb224xControl();

    virtual void update();  // stage 0: lists and bars
    virtual void update2(); // stage 1: meter, selection
    virtual void update3(); // stage 2: unused

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMaster224xView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERREVERB224XCONTROL_H_ */
